#include <stdint.h>
#include "mini.h"
#include "hget.h"
#include "web.h"
#include "tls.h"
#include "kheap.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"

int bt_dns_resolve_addr(const char *host, netaddr *out, uint32_t timeout_ms);

#define UA "Mozilla/5.0 (X11; Linux aarch64) BoltOS-Mini/1.0"

enum { P_HEAD = 1, P_BODY };

struct hget {
    uint32_t max;
    int      state, status, phase;
    char     host[160], conn_host[160];
    char    *path;
    struct tls_conn *tc;
    int      reused, retried, redirects, close_after;
    char     hdr[8192]; int hdr_len;
    uint8_t *body; uint32_t len, cap;
    int64_t  want;
    int      chunked, chunk_st; uint32_t chunk_left; char cl[20]; int cll;
    uint64_t last_ms;
    char     err[96];
};

hget_t *hget_new(uint32_t max_body) {
    hget_t *h = kmalloc(sizeof *h);
    if (!h) return 0;
    memset(h, 0, sizeof *h);
    h->max = max_body;
    h->path = kmalloc(4096);
    if (!h->path) { kfree(h); return 0; }
    return h;
}

static void drop(hget_t *h) {
    if (h->tc) tls_close(h->tc);
    h->tc = 0;
    h->conn_host[0] = 0;
}

static void fail(hget_t *h, const char *why) {
    drop(h);
    h->state = HG_FAILED;
    h->phase = 0;
    snprintf(h->err, sizeof h->err, "%s", why);
    kprintf("[hget] %s: %s\n", h->host, why);
}

static int set_url(hget_t *h, const char *url) {
    if (strncmp(url, "https://", 8)) return -1;
    const char *p = url + 8, *sl = strchr(p, '/');
    int hl = sl ? (int)(sl - p) : (int)strlen(p);
    if (hl <= 0 || hl >= (int)sizeof h->host) return -1;
    memcpy(h->host, p, (size_t)hl);
    h->host[hl] = 0;
    snprintf(h->path, 4096, "%s", sl ? sl : "/");
    return 0;
}

static int send_req(hget_t *h) {
    if (h->tc && strcmp(h->conn_host, h->host)) drop(h);
    h->reused = h->tc != 0;
    if (!h->tc) {
        netaddr a;
        if (!bt_dns_resolve_addr(h->host, &a, 4000)) { fail(h, "The name didn't resolve"); return -1; }
        h->tc = tls_connect_addr(&a, 443, h->host, 10000);
        if (!h->tc) { fail(h, "The server didn't answer"); return -1; }
        snprintf(h->conn_host, sizeof h->conn_host, "%s", h->host);
    }
    char *req = kmalloc(4600);
    if (!req) { fail(h, "Out of memory"); return -1; }
    int n = snprintf(req, 4600, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " UA "\r\nAccept: */*\r\n"
                     "Accept-Encoding: identity\r\nConnection: keep-alive\r\n\r\n", h->path, h->host);
    int r = tls_send(h->tc, req, (uint32_t)n);
    kfree(req);
    if (r < 0) {
        drop(h);
        if (h->reused && !h->retried) { h->retried = 1; return send_req(h); }
        fail(h, "The request didn't go out");
        return -1;
    }
    h->phase = P_HEAD;
    h->hdr_len = 0;
    h->len = 0;
    h->want = -1;
    h->chunked = 0; h->chunk_st = 0; h->cll = 0;
    h->close_after = 0;
    h->last_ms = now_ms();
    return 0;
}

int hget_start(hget_t *h, const char *url) {
    if (!h) return -1;
    if (h->phase) { drop(h); h->phase = 0; }
    h->state = HG_RUNNING;
    h->status = 0;
    h->retried = 0;
    h->redirects = 0;
    h->err[0] = 0;
    if (set_url(h, url)) { fail(h, "Not an https:// address"); return -1; }
    return send_req(h) < 0 ? -1 : 0;
}

static const char *header(const char *hd, const char *name) {
    size_t n = strlen(name);
    for (const char *p = hd; (p = strstr(p, "\r\n")); p += 2)
        if (!strncasecmp(p + 2, name, n) && p[2 + n] == ':') {
            p += 3 + n;
            while (*p == ' ') p++;
            return p;
        }
    return 0;
}

static int grow(hget_t *h, uint32_t need) {
    if (need <= h->cap) return 0;
    if (need > h->max) return -1;
    uint32_t c = h->cap ? h->cap : 65536;
    while (c < need) c *= 2;
    if (c > h->max) c = h->max;
    uint8_t *b = kmalloc(c);
    if (!b) return -1;
    if (h->body) { memcpy(b, h->body, h->len); kfree(h->body); }
    h->body = b; h->cap = c;
    return 0;
}

static int take(hget_t *h, const uint8_t *p, uint32_t n) {
    if (grow(h, h->len + n + 1) < 0) { fail(h, "The answer is too big"); return -1; }
    memcpy(h->body + h->len, p, n);
    h->len += n;
    h->body[h->len] = 0;
    return 0;
}

static void finish(hget_t *h) {
    h->phase = 0;
    h->state = HG_DONE;
    if (h->close_after) drop(h);
}

static int got_head(hget_t *h) {
    h->hdr[h->hdr_len] = 0;
    const char *sp = strchr(h->hdr, ' ');
    h->status = sp ? atoi(sp + 1) : 0;
    const char *cn = header(h->hdr, "Connection");
    h->close_after = cn && !strncasecmp(cn, "close", 5);
    if (h->status >= 301 && h->status <= 308 && h->status != 304) {
        const char *loc = header(h->hdr, "Location");
        char *u = kmalloc(4096);
        if (!u) { fail(h, "Out of memory"); return -1; }
        int k = 0;
        while (loc && loc[k] && loc[k] != '\r' && k < 4000) { u[k] = loc[k]; k++; }
        u[k] = 0;
        drop(h);
        int bad = !k || ++h->redirects > 6;
        if (!bad && u[0] == '/') {
            char *path = kmalloc(4096);
            if (path) { snprintf(path, 4096, "%s", u); snprintf(u, 4096, "https://%s%s", h->host, path); kfree(path); }
        }
        if (bad || set_url(h, u)) { kfree(u); fail(h, "It was sent somewhere that can't be followed"); return -1; }
        kfree(u);
        return send_req(h) < 0 ? -1 : 1;
    }
    const char *te = header(h->hdr, "Transfer-Encoding"), *cl = header(h->hdr, "Content-Length");
    h->chunked = te && !strncasecmp(te, "chunked", 7);
    if (cl && !h->chunked) h->want = strtoll(cl, 0, 10);
    if (h->want > (int64_t)h->max) { fail(h, "The answer is too big"); return -1; }
    if (h->want >= 0 && grow(h, (uint32_t)h->want + 1) < 0) { fail(h, "Out of memory"); return -1; }
    h->phase = P_BODY;
    if (h->want == 0) finish(h);
    return 0;
}

static int body(hget_t *h, const uint8_t *p, uint32_t n) {
    if (!h->chunked) {
        if (h->want >= 0 && (int64_t)(h->len + n) > h->want) n = (uint32_t)(h->want - h->len);
        if (take(h, p, n) < 0) return -1;
        if (h->want >= 0 && (int64_t)h->len >= h->want) finish(h);
        return 0;
    }
    while (n && h->phase == P_BODY) {
        if (h->chunk_st == 0) {
            char c = (char)*p++; n--;
            if (c == '\n') {
                h->cl[h->cll] = 0;
                h->chunk_left = (uint32_t)strtoul(h->cl, 0, 16);
                h->cll = 0;
                h->chunk_st = h->chunk_left ? 1 : 3;
            } else if (c != '\r' && h->cll < (int)sizeof h->cl - 1) h->cl[h->cll++] = c;
        } else if (h->chunk_st == 1) {
            uint32_t k = n < h->chunk_left ? n : h->chunk_left;
            if (take(h, p, k) < 0) return -1;
            p += k; n -= k; h->chunk_left -= k;
            if (!h->chunk_left) h->chunk_st = 2;
        } else {
            char c = (char)*p++; n--;
            if (c == '\n') { if (h->chunk_st == 3) finish(h); else h->chunk_st = 0; }
        }
    }
    return 0;
}

int hget_poll(hget_t *h, int ms) {
    if (!h) return HG_FAILED;
    uint64_t end = now_ms() + (uint64_t)ms;
    static uint8_t buf[16384];
    while (h->phase && now_ms() <= end) {
        int n = tls_recv(h->tc, buf, sizeof buf, 1);
        if (n == 0) {
            if (h->phase == P_BODY && h->want < 0 && !h->chunked) { drop(h); finish(h); break; }
            if (h->phase == P_HEAD && !h->hdr_len && h->reused && !h->retried) {
                h->retried = 1; drop(h);
                if (send_req(h) < 0) break;
                continue;
            }
            fail(h, "The connection closed early");
            break;
        }
        if (n < 0) {
            if (now_ms() - h->last_ms > 15000) fail(h, "It stopped arriving");
            break;
        }
        h->last_ms = now_ms();
        int i = 0;
        if (h->phase == P_HEAD) {
            while (i < n && h->hdr_len < (int)sizeof h->hdr - 1) {
                h->hdr[h->hdr_len++] = (char)buf[i++];
                if (h->hdr_len >= 4 && !memcmp(h->hdr + h->hdr_len - 4, "\r\n\r\n", 4)) break;
            }
            if (h->hdr_len < 4 || memcmp(h->hdr + h->hdr_len - 4, "\r\n\r\n", 4)) {
                if (h->hdr_len >= (int)sizeof h->hdr - 1) fail(h, "The answer's header was too long");
                continue;
            }
            int r = got_head(h);
            if (r) continue;
        }
        if (h->phase == P_BODY && i < n && body(h, buf + i, (uint32_t)(n - i)) < 0) break;
    }
    return h->state;
}

int hget_state(const hget_t *h) { return h ? h->state : HG_FAILED; }
int hget_status(const hget_t *h) { return h ? h->status : 0; }
uint32_t hget_got(const hget_t *h) { return h ? h->len : 0; }
const char *hget_error(const hget_t *h) { return h && h->err[0] ? h->err : "Nothing yet"; }

uint8_t *hget_body(hget_t *h, uint32_t *len) {
    if (len) *len = h->len;
    return h->body;
}

uint8_t *hget_take(hget_t *h, uint32_t *len) {
    uint8_t *b = h->body;
    if (len) *len = h->len;
    h->body = 0; h->len = h->cap = 0;
    return b;
}

void hget_cancel(hget_t *h) {
    if (!h) return;
    if (h->phase) drop(h);
    h->phase = 0;
    h->state = HG_IDLE;
}

void hget_free(hget_t *h) {
    if (!h) return;
    drop(h);
    if (h->body) kfree(h->body);
    kfree(h->path);
    kfree(h);
}
