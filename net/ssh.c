#include <stdint.h>
#include "ssh.h"
#include "net.h"
#include "netif.h"
#include "crypto.h"
#include "users.h"
#include "fs.h"
#include "console.h"
#include "shell.h"
#include "keyboard.h"
#include "kheap.h"
#include "pit.h"
#include "string.h"
#include "kprintf.h"
#include "rsa.h"
#include "commands.h"
#include "ns.h"
#include <stdio.h>

#define SSH_VERSION_STR   "SSH-2.0-BoltOS_1.0"
#define MAXPKT            35000
#define BLOCK             16
#define MACLEN            32
#define IOTIMEOUT         30000

#define MSG_DISCONNECT        1
#define MSG_IGNORE            2
#define MSG_UNIMPLEMENTED     3
#define MSG_DEBUG             4
#define MSG_SERVICE_REQUEST   5
#define MSG_SERVICE_ACCEPT    6
#define MSG_KEXINIT          20
#define MSG_NEWKEYS          21
#define MSG_KEX_ECDH_INIT    30
#define MSG_KEX_ECDH_REPLY   31
#define MSG_USERAUTH_REQUEST 50
#define MSG_USERAUTH_FAILURE 51
#define MSG_USERAUTH_SUCCESS 52
#define MSG_GLOBAL_REQUEST   80
#define MSG_REQUEST_FAILURE  82
#define MSG_CHANNEL_OPEN     90
#define MSG_CHANNEL_OPEN_CONFIRMATION 91
#define MSG_CHANNEL_OPEN_FAILURE      92
#define MSG_CHANNEL_WINDOW_ADJUST     93
#define MSG_CHANNEL_DATA     94
#define MSG_CHANNEL_EOF      96
#define MSG_CHANNEL_CLOSE    97
#define MSG_CHANNEL_REQUEST  98
#define MSG_CHANNEL_SUCCESS  99
#define MSG_CHANNEL_FAILURE 100

typedef struct {
    uint8_t *b;
    uint32_t len, cap;
    int      oom;
} buf;

static void buf_init(buf *o, uint32_t cap) {
    o->b = (uint8_t *)kmalloc(cap);
    o->len = 0; o->cap = o->b ? cap : 0; o->oom = o->b ? 0 : 1;
}
static void buf_free(buf *o) { if (o->b) kfree(o->b); o->b = 0; o->len = o->cap = 0; }

static void buf_need(buf *o, uint32_t extra) {
    if (o->oom || o->len + extra <= o->cap) return;
    uint32_t ncap = o->cap ? o->cap * 2 : 256;
    while (ncap < o->len + extra) ncap *= 2;
    uint8_t *nb = (uint8_t *)kmalloc(ncap);
    if (!nb) { o->oom = 1; return; }
    memcpy(nb, o->b, o->len);
    kfree(o->b);
    o->b = nb; o->cap = ncap;
}
static void put_raw(buf *o, const void *p, uint32_t n) {
    buf_need(o, n); if (o->oom) return;
    memcpy(o->b + o->len, p, n); o->len += n;
}
static void put_u8(buf *o, uint8_t v)  { put_raw(o, &v, 1); }
static void put_u32(buf *o, uint32_t v) {
    uint8_t t[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    put_raw(o, t, 4);
}
static void put_str(buf *o, const void *p, uint32_t n) { put_u32(o, n); put_raw(o, p, n); }
static void put_cstr(buf *o, const char *s) { put_str(o, s, (uint32_t)strlen(s)); }

static void put_mpint(buf *o, const uint8_t *v, uint32_t n) {
    uint32_t i = 0;
    while (i < n && v[i] == 0) i++;
    if (i == n) { put_u32(o, 0); return; }
    int pad = (v[i] & 0x80) ? 1 : 0;
    put_u32(o, (n - i) + (uint32_t)pad);
    if (pad) put_u8(o, 0);
    put_raw(o, v + i, n - i);
}

typedef struct { const uint8_t *b; uint32_t len, pos; int bad; } rdr;

static void rd_init(rdr *r, const uint8_t *b, uint32_t len) {
    r->b = b; r->len = len; r->pos = 0; r->bad = 0;
}
static uint8_t rd_u8(rdr *r) {
    if (r->pos + 1 > r->len) { r->bad = 1; return 0; }
    return r->b[r->pos++];
}
static uint32_t rd_u32(rdr *r) {
    if (r->pos + 4 > r->len) { r->bad = 1; return 0; }
    uint32_t v = ((uint32_t)r->b[r->pos] << 24) | ((uint32_t)r->b[r->pos+1] << 16) |
                 ((uint32_t)r->b[r->pos+2] << 8) | r->b[r->pos+3];
    r->pos += 4;
    return v;
}
static const uint8_t *rd_str(rdr *r, uint32_t *out_len) {
    uint32_t n = rd_u32(r);
    if (r->bad || n > r->len - r->pos) { r->bad = 1; *out_len = 0; return r->b; }
    const uint8_t *p = r->b + r->pos;
    r->pos += n;
    *out_len = n;
    return p;
}
static void rd_cstr(rdr *r, char *out, uint32_t cap) {
    uint32_t n; const uint8_t *p = rd_str(r, &n);
    if (n > cap - 1) n = cap - 1;
    memcpy(out, p, n);
    out[n] = 0;
}

enum { CIPH_NONE, CIPH_CTR, CIPH_GCM };

// One direction of the transport. GCM and EtM leave the length in the clear.
typedef struct {
    int      ciph, keylen, etm;
    union { aes128_ctx a128; aes256_ctx a256; } k;
    uint8_t  ctr[16];
    uint8_t  key[32];
    uint8_t  iv[12];
    uint8_t  mac[32];
} dir_state;

typedef struct {
    char hostkey[24];
    int  ciph[2], keylen[2], etm[2];      // [0] client to server, [1] back
    int  strict;
} ssh_algs;

static void aes_blk(dir_state *d, const uint8_t in[16], uint8_t out[16]) {
    if (d->keylen == 32) aes256_encrypt(&d->k.a256, in, out);
    else                 aes128_encrypt(&d->k.a128, in, out);
}
static void ctr_bump(uint8_t c[16]) {
    for (int i = 15; i >= 0 && ++c[i] == 0; i--) { }
}
static void ctr_xor(dir_state *d, uint8_t *data, uint32_t len) {
    uint8_t ks[16];
    while (len) {
        aes_blk(d, d->ctr, ks);
        ctr_bump(d->ctr);
        uint32_t n = len < 16 ? len : 16;
        for (uint32_t i = 0; i < n; i++) data[i] ^= ks[i];
        data += n; len -= n;
    }
}
static void gcm_bump(uint8_t iv[12]) {
    for (int i = 11; i >= 4 && ++iv[i] == 0; i--) { }
}

typedef struct {
    struct tcp_conn *tcp;
    uint32_t  seq_in, seq_out;
    int       encrypted;
    dir_state tx, rx;
    ssh_algs  algs;
    uint8_t   session_id[32];
    char      peer_version[256];
    int       is_server;
    uint32_t  rx_window;

    uint8_t   pkt[MAXPKT];
    uint32_t  pktlen;
} ssh_conn;

static int rx_exact(ssh_conn *s, uint8_t *out, uint32_t n, uint32_t timeout_ms) {
    uint32_t got = 0;
    while (got < n) {
        int r = tcp_recv(s->tcp, out + got, n - got, timeout_ms);
        if (r <= 0) return -1;
        got += (uint32_t)r;
    }
    return 0;
}
static int tx_all(ssh_conn *s, const uint8_t *p, uint32_t n) {
    return tcp_send(s->tcp, p, n) < 0 ? -1 : 0;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void seq_mac(const uint8_t key[32], uint32_t seq, const uint8_t *d, uint32_t n, uint8_t out[32]) {
    uint8_t *m = (uint8_t *)kmalloc(4 + n);
    if (!m) { memset(out, 0, 32); return; }
    put_be32(m, seq);
    memcpy(m + 4, d, n);
    hmac_sha256(key, 32, m, 4 + n, out);
    kfree(m);
}

static int pkt_send(ssh_conn *s, const uint8_t *payload, uint32_t plen) {
    dir_state *d = &s->tx;
    int clear_len = d->ciph == CIPH_GCM || d->etm;
    uint32_t blk = d->ciph ? BLOCK : 8;
    uint32_t base = (clear_len ? 0 : 4) + 1 + plen;
    uint32_t pad  = blk - (base % blk);
    if (pad < 4) pad += blk;

    uint32_t total = 4 + 1 + plen + pad;
    uint32_t tail  = d->ciph == CIPH_GCM ? 16 : d->ciph ? MACLEN : 0;
    uint8_t *p = (uint8_t *)kmalloc(total + tail);
    if (!p) return -1;
    put_be32(p, 1 + plen + pad);
    p[4] = (uint8_t)pad;
    memcpy(p + 5, payload, plen);
    crypto_rand_bytes(p + 5 + plen, pad);

    if (d->ciph == CIPH_GCM) {
        if (d->keylen == 32) aes256_gcm_seal(d->key, d->iv, p, 4, p + 4, total - 4, p + 4, p + total);
        else                 aes_gcm_seal(d->key, d->iv, p, 4, p + 4, total - 4, p + 4, p + total);
        gcm_bump(d->iv);
    } else if (d->ciph == CIPH_CTR && d->etm) {
        ctr_xor(d, p + 4, total - 4);
        seq_mac(d->mac, s->seq_out, p, total, p + total);
    } else if (d->ciph == CIPH_CTR) {
        seq_mac(d->mac, s->seq_out, p, total, p + total);
        ctr_xor(d, p, total);
    }
    s->seq_out++;
    int rc = tx_all(s, p, total + tail);
    kfree(p);
    return rc;
}

static int pkt_recv(ssh_conn *s, uint32_t timeout_ms) {
    dir_state *d = &s->rx;
    int clear_len = !d->ciph || d->ciph == CIPH_GCM || d->etm;
    uint32_t headlen = clear_len ? 4 : BLOCK;
    uint8_t head[BLOCK], lenb[BLOCK];
    if (rx_exact(s, head, headlen, timeout_ms) != 0) return -1;
    memcpy(lenb, head, headlen);
    if (!clear_len) { dir_state peek = *d; ctr_xor(&peek, lenb, BLOCK); }

    uint32_t plen_field = ((uint32_t)lenb[0] << 24) | ((uint32_t)lenb[1] << 16) |
                          ((uint32_t)lenb[2] << 8) | lenb[3];
    if (plen_field < 8 || plen_field > MAXPKT - 8) return -1;
    if (d->ciph && clear_len && plen_field % BLOCK) return -1;

    uint32_t total = 4 + plen_field;
    uint32_t tail  = d->ciph == CIPH_GCM ? 16 : d->ciph ? MACLEN : 0;
    if (total < headlen) return -1;
    uint8_t *full = (uint8_t *)kmalloc(total + tail);
    if (!full) return -1;
    memcpy(full, head, headlen);
    if (rx_exact(s, full + headlen, total + tail - headlen, timeout_ms) != 0) { kfree(full); return -1; }

    int bad = 0;
    if (d->ciph == CIPH_GCM) {
        uint8_t *pt = (uint8_t *)kmalloc(total);
        if (!pt) { kfree(full); return -1; }
        int r = d->keylen == 32
            ? aes256_gcm_open(d->key, d->iv, full, 4, full + 4, total - 4, full + total, pt + 4)
            : aes_gcm_open(d->key, d->iv, full, 4, full + 4, total - 4, full + total, pt + 4);
        if (r != 0) bad = 1;
        else memcpy(full + 4, pt + 4, total - 4);
        kfree(pt);
        gcm_bump(d->iv);
    } else if (d->ciph == CIPH_CTR) {
        uint8_t want[32];
        if (d->etm) {
            seq_mac(d->mac, s->seq_in, full, total, want);
            ctr_xor(d, full + 4, total - 4);
        } else {
            ctr_xor(d, full, total);
            seq_mac(d->mac, s->seq_in, full, total, want);
        }
        uint8_t diff = 0;
        for (int i = 0; i < MACLEN; i++) diff |= (uint8_t)(want[i] ^ full[total + i]);
        if (diff) bad = 1;
    }
    if (bad) { kfree(full); return -1; }

    uint8_t pad = full[4];
    if ((uint32_t)pad + 1 > plen_field) { kfree(full); return -1; }
    s->pktlen = plen_field - pad - 1;
    if (s->pktlen > MAXPKT) { kfree(full); return -1; }
    memcpy(s->pkt, full + 5, s->pktlen);
    kfree(full);
    s->seq_in++;
    return 0;
}

static void send_disconnect(ssh_conn *s, uint32_t reason, const char *msg) {
    buf o; buf_init(&o, 128);
    put_u8(&o, MSG_DISCONNECT);
    put_u32(&o, reason);
    put_cstr(&o, msg);
    put_cstr(&o, "");
    if (!o.oom) pkt_send(s, o.b, o.len);
    buf_free(&o);
}

static uint8_t hk_priv[32];
static uint8_t hk_pub[65];
static int     hk_loaded;

static void hostkey_blob(buf *o) {
    put_cstr(o, "ecdsa-sha2-nistp256");
    put_cstr(o, "nistp256");
    put_str(o, hk_pub, 65);
}

int ssh_hostkey_load(void) {
    if (hk_loaded) return 0;

    fs_node *f = fs_lookup(SSH_HOSTKEY_PATH);
    if (f && !f->is_dir && f->data && f->size == 32) {
        memcpy(hk_priv, f->data, 32);
        p256_pub_from_priv(hk_priv, hk_pub);
        hk_loaded = 1;
        return 0;
    }

    crypto_rand_stir(0, 0);
    crypto_rand_bytes(hk_priv, 32);
    p256_clamp_priv(hk_priv);
    p256_pub_from_priv(hk_priv, hk_pub);

    if (!fs_lookup("/etc"))     fs_create("/etc", 1);
    if (!fs_lookup("/etc/ssh")) fs_create("/etc/ssh", 1);
    f = fs_lookup(SSH_HOSTKEY_PATH);
    if (!f) f = fs_create(SSH_HOSTKEY_PATH, 0);
    if (!f) { kprintf("ssh: cannot create %s\n", SSH_HOSTKEY_PATH); return -1; }
    if (fs_write(f, hk_priv, 32) != 0) { kprintf("ssh: cannot write the host key\n"); return -1; }
    f->mode = 0600;
    f->uid  = 0;
    hk_loaded = 1;
    kprintf("ssh: generated a host key at %s\n", SSH_HOSTKEY_PATH);
    return 0;
}

static const char b64tab[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static uint32_t b64(const uint8_t *in, uint32_t n, char *out, uint32_t cap) {
    uint32_t o = 0;
    for (uint32_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i+1] << 8;
        if (i + 2 < n) v |= in[i+2];
        char q[4] = { b64tab[(v >> 18) & 63], b64tab[(v >> 12) & 63],
                      b64tab[(v >> 6) & 63],  b64tab[v & 63] };
        if (i + 1 >= n) q[2] = '=';
        if (i + 2 >= n) q[3] = '=';
        for (int k = 0; k < 4 && o < cap - 1; k++) out[o++] = q[k];
    }
    out[o] = 0;
    return o;
}

void ssh_hostkey_fingerprint(char *out, uint32_t cap) {
    if (ssh_hostkey_load() != 0) { out[0] = 0; return; }
    buf o; buf_init(&o, 128);
    hostkey_blob(&o);
    uint8_t h[32];
    sha256(o.b, o.len, h);
    buf_free(&o);

    char b[64];
    uint32_t n = b64(h, 32, b, sizeof b);
    while (n && b[n-1] == '=') b[--n] = 0;
    snprintf(out, cap, "SHA256:%s", b);
}

static int version_exchange(ssh_conn *s) {
    const char *v = SSH_VERSION_STR "\r\n";
    if (tx_all(s, (const uint8_t *)v, (uint32_t)strlen(v)) != 0) return -1;

    for (int line = 0; line < 32; line++) {
        uint32_t n = 0;
        char c;
        for (;;) {
            if (rx_exact(s, (uint8_t *)&c, 1, IOTIMEOUT) != 0) return -1;
            if (c == '\n') break;
            if (n < sizeof s->peer_version - 1) s->peer_version[n++] = c;
        }
        while (n && s->peer_version[n-1] == '\r') n--;
        s->peer_version[n] = 0;
        if (n >= 4 && !strncmp(s->peer_version, "SSH-", 4)) return 0;
    }
    return -1;
}

// What each side offers, best first.
#define KEX_CLIENT  "curve25519-sha256,curve25519-sha256@libssh.org,kex-strict-c-v00@openssh.com"
#define KEX_SERVER  "curve25519-sha256,curve25519-sha256@libssh.org,kex-strict-s-v00@openssh.com"
#define HOSTKEYS_CLIENT "ssh-ed25519,ecdsa-sha2-nistp256,rsa-sha2-512,rsa-sha2-256"
#define HOSTKEYS_SERVER "ecdsa-sha2-nistp256"
#define CIPHERS "aes128-gcm@openssh.com,aes256-gcm@openssh.com,aes128-ctr,aes256-ctr"
#define MACS    "hmac-sha2-256-etm@openssh.com,hmac-sha2-256"

static void build_kexinit(buf *o, int server) {
    uint8_t cookie[16];
    crypto_rand_bytes(cookie, 16);
    put_u8(o, MSG_KEXINIT);
    put_raw(o, cookie, 16);
    put_cstr(o, server ? KEX_SERVER : KEX_CLIENT);
    put_cstr(o, server ? HOSTKEYS_SERVER : HOSTKEYS_CLIENT);
    put_cstr(o, CIPHERS);
    put_cstr(o, CIPHERS);
    put_cstr(o, MACS);
    put_cstr(o, MACS);
    put_cstr(o, "none");
    put_cstr(o, "none");
    put_cstr(o, "");
    put_cstr(o, "");
    put_u8(o, 0);
    put_u32(o, 0);
}

static int name_in_list(const uint8_t *list, uint32_t len, const char *name) {
    uint32_t nl = (uint32_t)strlen(name), i = 0;
    while (i < len) {
        uint32_t j = i;
        while (j < len && list[j] != ',') j++;
        if (j - i == nl && !memcmp(list + i, name, nl)) return 1;
        i = j + 1;
    }
    return 0;
}

// The first name on the client's list that the server also has (RFC 4253 7.1).
static int pick(const char *mine, const uint8_t *peer, uint32_t plen, int server,
                char *out, uint32_t cap) {
    const char *p = mine;
    while (*p) {
        const char *e = p;
        while (*e && *e != ',') e++;
        uint32_t n = (uint32_t)(e - p);
        if (!server && n < cap) {
            memcpy(out, p, n); out[n] = 0;
            if (name_in_list(peer, plen, out)) return 0;
        }
        p = *e ? e + 1 : e;
    }
    if (!server) return -1;
    // as the server, walk the client's list instead
    uint32_t i = 0;
    while (i < plen) {
        uint32_t j = i;
        while (j < plen && peer[j] != ',') j++;
        if (j - i < cap) {
            memcpy(out, peer + i, j - i); out[j - i] = 0;
            if (name_in_list((const uint8_t *)mine, (uint32_t)strlen(mine), out)) return 0;
        }
        i = j + 1;
    }
    return -1;
}

static int negotiate(ssh_conn *s, const uint8_t *p, uint32_t len, const char **why) {
    rdr r; rd_init(&r, p, len);
    if (rd_u8(&r) != MSG_KEXINIT) { *why = "KEXINIT"; return -1; }
    r.pos += 16;
    const uint8_t *l[10]; uint32_t n[10];
    for (int i = 0; i < 10; i++) l[i] = rd_str(&r, &n[i]);
    if (r.bad) { *why = "KEXINIT (truncated)"; return -1; }

    int srv = s->is_server;
    char name[64];
    ssh_algs *a = &s->algs;
    memset(a, 0, sizeof *a);
    if (pick(srv ? KEX_SERVER : KEX_CLIENT, l[0], n[0], srv, name, sizeof name) || strncmp(name, "curve25519", 10)) {
        *why = "key exchange"; return -1;
    }
    a->strict = name_in_list(l[0], n[0], srv ? "kex-strict-c-v00@openssh.com"
                                             : "kex-strict-s-v00@openssh.com");
    if (pick(srv ? HOSTKEYS_SERVER : HOSTKEYS_CLIENT, l[1], n[1], srv, a->hostkey, sizeof a->hostkey)) {
        *why = "host key algorithm"; return -1;
    }
    for (int d = 0; d < 2; d++) {
        if (pick(CIPHERS, l[2 + d], n[2 + d], srv, name, sizeof name)) { *why = "cipher"; return -1; }
        a->ciph[d]   = strstr(name, "gcm") ? CIPH_GCM : CIPH_CTR;
        a->keylen[d] = strstr(name, "256") ? 32 : 16;
        if (a->ciph[d] == CIPH_GCM) continue;          // GCM brings its own MAC
        if (pick(MACS, l[4 + d], n[4 + d], srv, name, sizeof name)) { *why = "MAC"; return -1; }
        a->etm[d] = strstr(name, "-etm@") != 0;
    }
    if (!name_in_list(l[6], n[6], "none") || !name_in_list(l[7], n[7], "none")) {
        *why = "compression"; return -1;
    }
    return 0;
}

static void derive(const buf *kmp, const uint8_t H[32], char letter,
                   const uint8_t sid[32], uint8_t *out, uint32_t outlen) {
    uint8_t block[32];
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, kmp->b, kmp->len);
    sha256_update(&c, H, 32);
    sha256_update(&c, &letter, 1);
    sha256_update(&c, sid, 32);
    sha256_final(&c, block);

    uint32_t have = outlen < 32 ? outlen : 32;
    memcpy(out, block, have);
    while (have < outlen) {
        sha256_init(&c);
        sha256_update(&c, kmp->b, kmp->len);
        sha256_update(&c, H, 32);
        sha256_update(&c, out, have);
        sha256_final(&c, block);
        uint32_t take = (outlen - have) < 32 ? (outlen - have) : 32;
        memcpy(out + have, block, take);
        have += take;
    }
}

// RFC 4253 7.2: A/B are IVs, C/D keys, E/F MAC keys; the first of each pair
// is client to server.
static void keys_setup(ssh_conn *s, const buf *kmp, const uint8_t H[32]) {
    for (int d = 0; d < 2; d++) {
        int out = s->is_server ? d == 1 : d == 0;
        dir_state *ds = out ? &s->tx : &s->rx;
        memset(ds, 0, sizeof *ds);
        ds->ciph = s->algs.ciph[d]; ds->keylen = s->algs.keylen[d]; ds->etm = s->algs.etm[d];
        uint8_t iv[16], key[32];
        derive(kmp, H, (char)('A' + d), s->session_id, iv, ds->ciph == CIPH_GCM ? 12 : 16);
        derive(kmp, H, (char)('C' + d), s->session_id, key, (uint32_t)ds->keylen);
        if (ds->ciph == CIPH_GCM) {
            memcpy(ds->iv, iv, 12);
            memcpy(ds->key, key, (uint32_t)ds->keylen);
        } else {
            memcpy(ds->ctr, iv, 16);
            if (ds->keylen == 32) aes256_init(&ds->k.a256, key);
            else                  aes128_init(&ds->k.a128, key);
            derive(kmp, H, (char)('E' + d), s->session_id, ds->mac, 32);
        }
        memset(key, 0, sizeof key);
    }
    s->encrypted = 1;
}

// Both sides send NEWKEYS; strict KEX (the Terrapin fix) restarts the counters.
static int newkeys(ssh_conn *s) {
    uint8_t nk = MSG_NEWKEYS;
    if (pkt_send(s, &nk, 1) != 0) return -1;
    if (s->algs.strict) s->seq_out = 0;
    if (pkt_recv(s, IOTIMEOUT) != 0 || s->pktlen < 1 || s->pkt[0] != MSG_NEWKEYS) return -1;
    if (s->algs.strict) s->seq_in = 0;
    return 0;
}

static int server_kex(ssh_conn *s, const buf *my_kexinit, const uint8_t *peer_kexinit,
                      uint32_t peer_kexinit_len) {
    if (pkt_recv(s, IOTIMEOUT) != 0) return -1;
    if (s->pktlen < 1 || s->pkt[0] != MSG_KEX_ECDH_INIT) return -1;

    rdr r; rd_init(&r, s->pkt, s->pktlen);
    rd_u8(&r);
    uint32_t qcl; const uint8_t *qc = rd_str(&r, &qcl);
    if (r.bad || qcl != 32) return -1;
    uint8_t Q_C[32]; memcpy(Q_C, qc, 32);

    uint8_t eph_priv[32], Q_S[32], K[32];
    crypto_rand_bytes(eph_priv, 32);
    static const uint8_t basepoint[32] = { 9 };
    x25519(Q_S, eph_priv, basepoint);
    x25519(K, eph_priv, Q_C);

    buf ks; buf_init(&ks, 128); hostkey_blob(&ks);
    buf kmp; buf_init(&kmp, 64); put_mpint(&kmp, K, 32);
    if (ks.oom || kmp.oom) { buf_free(&ks); buf_free(&kmp); return -1; }

    buf h; buf_init(&h, 1024);
    put_cstr(&h, s->peer_version);
    put_cstr(&h, SSH_VERSION_STR);
    put_str(&h, peer_kexinit, peer_kexinit_len);
    put_str(&h, my_kexinit->b, my_kexinit->len);
    put_str(&h, ks.b, ks.len);
    put_str(&h, Q_C, 32);
    put_str(&h, Q_S, 32);
    put_raw(&h, kmp.b, kmp.len);
    if (h.oom) { buf_free(&ks); buf_free(&kmp); buf_free(&h); return -1; }

    uint8_t H[32];
    sha256(h.b, h.len, H);
    buf_free(&h);

    uint8_t Hh[32];
    sha256(H, 32, Hh);
    uint8_t sr[32], ss[32];
    int signed_ok = 0;
    for (int attempt = 0; attempt < 8 && !signed_ok; attempt++) {
        uint8_t nonce[32];
        crypto_rand_bytes(nonce, 32);
        if (p256_ecdsa_sign(Hh, 32, hk_priv, nonce, sr, ss) == 0) signed_ok = 1;
    }
    if (!signed_ok) { buf_free(&ks); buf_free(&kmp); return -1; }

    buf sigblob; buf_init(&sigblob, 128);
    {
        buf rs; buf_init(&rs, 96);
        put_mpint(&rs, sr, 32);
        put_mpint(&rs, ss, 32);
        put_cstr(&sigblob, "ecdsa-sha2-nistp256");
        put_str(&sigblob, rs.b, rs.len);
        buf_free(&rs);
    }

    buf reply; buf_init(&reply, 512);
    put_u8(&reply, MSG_KEX_ECDH_REPLY);
    put_str(&reply, ks.b, ks.len);
    put_str(&reply, Q_S, 32);
    put_str(&reply, sigblob.b, sigblob.len);
    int rc = (reply.oom || sigblob.oom) ? -1 : pkt_send(s, reply.b, reply.len);
    buf_free(&reply); buf_free(&sigblob); buf_free(&ks);
    if (rc != 0) { buf_free(&kmp); return -1; }

    if (newkeys(s) != 0) { buf_free(&kmp); return -1; }
    memcpy(s->session_id, H, 32);
    keys_setup(s, &kmp, H);
    buf_free(&kmp);
    return 0;
}

static int send_auth_failure(ssh_conn *s) {
    buf o; buf_init(&o, 64);
    put_u8(&o, MSG_USERAUTH_FAILURE);
    put_cstr(&o, "publickey,password");
    put_u8(&o, 0);
    int rc = o.oom ? -1 : pkt_send(s, o.b, o.len);
    buf_free(&o);
    return rc;
}

// ~/.ssh/authorized_keys, OpenSSH style: "ssh-ed25519 AAAA... comment" per line.
static int unb64(const char *in, uint32_t n, uint8_t *out, uint32_t cap);
static int key_authorized(const user_t *u, const uint8_t *blob, uint32_t bl) {
    char path[FS_PATH_MAX];
    snprintf(path, sizeof path, "%s/.ssh/authorized_keys", u->home);
    fs_node *f = fs_lookup(path);
    if (!f || f->is_dir || !f->data) return 0;
    uint32_t i = 0;
    while (i < f->size) {
        uint32_t e = i;
        while (e < f->size && f->data[e] != '\n') e++;
        const char *line = (const char *)f->data + i;
        uint32_t len = e - i;
        if (len > 12 && !memcmp(line, "ssh-ed25519 ", 12)) {
            uint32_t k = 12, end = 12;
            while (end < len && line[end] != ' ') end++;
            uint8_t got[64];
            int n = unb64(line + k, end - k, got, sizeof got);
            if (n == (int)bl && !memcmp(got, blob, bl)) return 1;
        }
        i = e + 1;
    }
    return 0;
}

static int server_auth(ssh_conn *s, char *user_out, uint32_t cap, int *uid_out) {
    if (pkt_recv(s, IOTIMEOUT) != 0) return -1;
    if (s->pktlen < 1 || s->pkt[0] != MSG_SERVICE_REQUEST) return -1;
    {
        rdr r; rd_init(&r, s->pkt, s->pktlen); rd_u8(&r);
        char svc[64]; rd_cstr(&r, svc, sizeof svc);
        if (strcmp(svc, "ssh-userauth") != 0) return -1;
        buf o; buf_init(&o, 64);
        put_u8(&o, MSG_SERVICE_ACCEPT);
        put_cstr(&o, "ssh-userauth");
        int rc = o.oom ? -1 : pkt_send(s, o.b, o.len);
        buf_free(&o);
        if (rc != 0) return -1;
    }

    for (int tries = 0; tries < 6; tries++) {
        if (pkt_recv(s, IOTIMEOUT) != 0) return -1;
        if (s->pktlen < 1) return -1;
        if (s->pkt[0] == MSG_IGNORE || s->pkt[0] == MSG_DEBUG) { tries--; continue; }
        if (s->pkt[0] != MSG_USERAUTH_REQUEST) return -1;

        rdr r; rd_init(&r, s->pkt, s->pktlen);
        rd_u8(&r);
        char user[64], service[64], method[64];
        rd_cstr(&r, user, sizeof user);
        rd_cstr(&r, service, sizeof service);
        rd_cstr(&r, method, sizeof method);
        if (r.bad) return -1;

        if (!strcmp(method, "publickey")) {
            uint8_t has_sig = rd_u8(&r);
            char alg[32]; rd_cstr(&r, alg, sizeof alg);
            uint32_t bl; const uint8_t *blob = rd_str(&r, &bl);
            uint32_t signed_len = r.pos;
            const user_t *u = users_find(user);
            if (!r.bad && u && !strcmp(alg, "ssh-ed25519") && bl == 51 && key_authorized(u, blob, bl)) {
                if (!has_sig) {
                    buf ok; buf_init(&ok, 96);
                    put_u8(&ok, 60);                     // USERAUTH_PK_OK
                    put_cstr(&ok, alg);
                    put_str(&ok, blob, bl);
                    if (ok.oom || pkt_send(s, ok.b, ok.len) != 0) { buf_free(&ok); return -1; }
                    buf_free(&ok);
                    tries--;
                    continue;
                }
                uint32_t sl; const uint8_t *sig = rd_str(&r, &sl);
                rdr sr; rd_init(&sr, sig, sl);
                char st[32]; rd_cstr(&sr, st, sizeof st);
                uint32_t sigl; const uint8_t *sv = rd_str(&sr, &sigl);
                buf sd; buf_init(&sd, 256);
                put_str(&sd, s->session_id, 32);
                put_raw(&sd, s->pkt, signed_len);
                int good = !r.bad && !sr.bad && !sd.oom && !strcmp(st, "ssh-ed25519") && sigl == 64 &&
                           ed25519_verify(blob + 19, sd.b, sd.len, sv) == 0;
                buf_free(&sd);
                if (good) {
                    uint8_t ok = MSG_USERAUTH_SUCCESS;
                    if (pkt_send(s, &ok, 1) != 0) return -1;
                    strncpy(user_out, user, cap - 1);
                    user_out[cap - 1] = 0;
                    *uid_out = u->uid;
                    return 0;
                }
                kprintf("sshd: bad key signature for %s\n", user);
            }
        } else if (!strcmp(method, "password")) {
            rd_u8(&r);
            char pw[128];
            rd_cstr(&r, pw, sizeof pw);
            if (r.bad) return -1;

            int uid = users_auth(user, pw);
            memset(pw, 0, sizeof pw);
            if (uid >= 0) {
                uint8_t ok = MSG_USERAUTH_SUCCESS;
                if (pkt_send(s, &ok, 1) != 0) return -1;
                strncpy(user_out, user, cap - 1);
                user_out[cap - 1] = 0;
                *uid_out = uid;
                return 0;
            }
            kprintf("sshd: failed password for %s\n", user);
        }
        if (send_auth_failure(s) != 0) return -1;
    }
    send_disconnect(s, 2, "too many authentication failures");
    return -1;
}

static buf     *sink_target;
static uint32_t sink_dropped;

static void ssh_sink(char c) {
    if (!sink_target) return;
    if (sink_target->len > 1u << 20) { sink_dropped++; return; }
    if (c == '\n') put_u8(sink_target, '\r');
    put_u8(sink_target, (uint8_t)c);
}

static int send_channel_data(ssh_conn *s, uint32_t peer_ch, const uint8_t *d, uint32_t n) {
    while (n) {
        uint32_t chunk = n > 16384 ? 16384 : n;
        buf o; buf_init(&o, chunk + 32);
        put_u8(&o, MSG_CHANNEL_DATA);
        put_u32(&o, peer_ch);
        put_str(&o, d, chunk);
        int rc = o.oom ? -1 : pkt_send(s, o.b, o.len);
        buf_free(&o);
        if (rc != 0) return -1;
        d += chunk; n -= chunk;
    }
    return 0;
}

static int send_str_data(ssh_conn *s, uint32_t peer_ch, const char *t) {
    return send_channel_data(s, peer_ch, (const uint8_t *)t, (uint32_t)strlen(t));
}

static int run_command(ssh_conn *s, uint32_t peer_ch, char *line) {
    buf out; buf_init(&out, 4096);
    if (out.oom) return -1;

    void (*prev)(char) = console_get_sink();
    sink_target = &out;
    sink_dropped = 0;
    console_set_sink(ssh_sink);
    shell_exec_line(line);
    console_set_sink(prev);
    sink_target = 0;

    int rc = 0;
    if (out.len) rc = send_channel_data(s, peer_ch, out.b, out.len);
    if (sink_dropped) rc |= send_str_data(s, peer_ch, "[output truncated]\r\n");
    buf_free(&out);
    return rc;
}

static void close_channel(ssh_conn *s, uint32_t peer_ch, uint32_t status) {
    buf o; buf_init(&o, 64);
    put_u8(&o, MSG_CHANNEL_REQUEST);
    put_u32(&o, peer_ch);
    put_cstr(&o, "exit-status");
    put_u8(&o, 0);
    put_u32(&o, status);
    if (!o.oom) pkt_send(s, o.b, o.len);
    buf_free(&o);

    buf e; buf_init(&e, 32);
    put_u8(&e, MSG_CHANNEL_EOF);   put_u32(&e, peer_ch);
    if (!e.oom) pkt_send(s, e.b, e.len);
    buf_free(&e);

    buf c; buf_init(&c, 32);
    put_u8(&c, MSG_CHANNEL_CLOSE); put_u32(&c, peer_ch);
    if (!c.oom) pkt_send(s, c.b, c.len);
    buf_free(&c);
}

static void send_prompt(ssh_conn *s, uint32_t peer_ch) {
    char path[FS_PATH_MAX], p[FS_PATH_MAX + 16];
    fs_abspath(fs_cwd(), path, sizeof path);
    snprintf(p, sizeof p, "bolt:%s> ", path);
    send_str_data(s, peer_ch, p);
}

static int server_session(ssh_conn *s, const char *user) {
    uint32_t peer_ch = 0, my_ch = 0;
    int have_channel = 0, shell_started = 0, running = 1;
    char line[512];
    uint32_t linelen = 0;

    while (running) {
        if (pkt_recv(s, IOTIMEOUT) != 0) return -1;
        if (s->pktlen < 1) return -1;
        uint8_t t = s->pkt[0];
        rdr r; rd_init(&r, s->pkt, s->pktlen); rd_u8(&r);

        switch (t) {
        case MSG_IGNORE:
        case MSG_DEBUG:
        case MSG_CHANNEL_WINDOW_ADJUST:
            break;

        case MSG_DISCONNECT:
            return 0;

        case MSG_GLOBAL_REQUEST: {
            uint32_t n; rd_str(&r, &n);
            uint8_t want_reply = rd_u8(&r);
            if (want_reply) { uint8_t f = MSG_REQUEST_FAILURE; pkt_send(s, &f, 1); }
            break;
        }

        case MSG_CHANNEL_OPEN: {
            char kind[32]; rd_cstr(&r, kind, sizeof kind);
            uint32_t sender = rd_u32(&r);
            uint32_t iwin   = rd_u32(&r);
            uint32_t ipkt   = rd_u32(&r);
            (void)iwin; (void)ipkt;
            if (r.bad) return -1;
            if (strcmp(kind, "session") != 0 || have_channel) {
                buf o; buf_init(&o, 96);
                put_u8(&o, MSG_CHANNEL_OPEN_FAILURE);
                put_u32(&o, sender);
                put_u32(&o, 3);
                put_cstr(&o, "only one session channel is supported");
                put_cstr(&o, "");
                if (!o.oom) pkt_send(s, o.b, o.len);
                buf_free(&o);
                break;
            }
            peer_ch = sender; my_ch = 0; have_channel = 1;
            buf o; buf_init(&o, 64);
            put_u8(&o, MSG_CHANNEL_OPEN_CONFIRMATION);
            put_u32(&o, peer_ch);
            put_u32(&o, my_ch);
            put_u32(&o, 1u << 20);
            put_u32(&o, 16384);
            int rc = o.oom ? -1 : pkt_send(s, o.b, o.len);
            buf_free(&o);
            if (rc != 0) return -1;
            break;
        }

        case MSG_CHANNEL_REQUEST: {
            rd_u32(&r);
            char req[64]; rd_cstr(&r, req, sizeof req);
            uint8_t want_reply = rd_u8(&r);
            if (r.bad) return -1;

            int ok = 0;
            if (!strcmp(req, "pty-req") || !strcmp(req, "env") ||
                !strcmp(req, "window-change")) {
                ok = 1;
            } else if (!strcmp(req, "shell")) {
                ok = 1; shell_started = 1;
            } else if (!strcmp(req, "exec")) {
                char cmd[512]; rd_cstr(&r, cmd, sizeof cmd);
                ok = 1;
                if (want_reply) { uint8_t y = MSG_CHANNEL_SUCCESS;
                                  buf o; buf_init(&o, 16); put_u8(&o, y);
                                  put_u32(&o, peer_ch); pkt_send(s, o.b, o.len); buf_free(&o); }
                run_command(s, peer_ch, cmd);
                close_channel(s, peer_ch, 0);
                return 0;
            }

            if (want_reply) {
                buf o; buf_init(&o, 16);
                put_u8(&o, ok ? MSG_CHANNEL_SUCCESS : MSG_CHANNEL_FAILURE);
                put_u32(&o, peer_ch);
                if (!o.oom) pkt_send(s, o.b, o.len);
                buf_free(&o);
            }
            if (shell_started) {
                char hello[160];
                snprintf(hello, sizeof hello,
                         "BoltOS -- signed in as %s over SSH.\r\n"
                         "Type 'help' for commands, 'exit' to disconnect.\r\n", user);
                send_str_data(s, peer_ch, hello);
                send_prompt(s, peer_ch);
            }
            break;
        }

        case MSG_CHANNEL_DATA: {
            rd_u32(&r);
            uint32_t n; const uint8_t *d = rd_str(&r, &n);
            if (r.bad) return -1;
            for (uint32_t i = 0; i < n; i++) {
                char c = (char)d[i];
                if (c == '\r' || c == '\n') {
                    send_str_data(s, peer_ch, "\r\n");
                    line[linelen] = 0;
                    if (!strcmp(line, "exit") || !strcmp(line, "logout")) {
                        send_str_data(s, peer_ch, "bye\r\n");
                        running = 0;
                        break;
                    }
                    if (linelen) run_command(s, peer_ch, line);
                    linelen = 0;
                    send_prompt(s, peer_ch);
                } else if (c == 0x7F || c == '\b') {
                    if (linelen) { linelen--; send_str_data(s, peer_ch, "\b \b"); }
                } else if (c == 0x03) {
                    linelen = 0;
                    send_str_data(s, peer_ch, "^C\r\n");
                    send_prompt(s, peer_ch);
                } else if (c == 0x04) {
                    if (!linelen) { send_str_data(s, peer_ch, "\r\n"); running = 0; break; }
                } else if ((unsigned char)c >= 32 && linelen < sizeof line - 1) {
                    line[linelen++] = c;
                    send_channel_data(s, peer_ch, (const uint8_t *)&c, 1);
                }
            }
            break;
        }

        case MSG_CHANNEL_EOF:
            break;
        case MSG_CHANNEL_CLOSE:
            running = 0;
            break;

        default: {
            buf o; buf_init(&o, 16);
            put_u8(&o, MSG_UNIMPLEMENTED);
            put_u32(&o, s->seq_in - 1);
            if (!o.oom) pkt_send(s, o.b, o.len);
            buf_free(&o);
            break;
        }
        }
    }

    if (have_channel) close_channel(s, peer_ch, 0);
    return 0;
}

static int serve_one(struct tcp_conn *tc, const netaddr *peer) {
    ssh_conn *s = (ssh_conn *)kmalloc(sizeof(ssh_conn));
    if (!s) return -1;
    memset(s, 0, sizeof(*s));
    s->tcp = tc;
    s->is_server = 1;

    char who[NETADDR_STRLEN];
    netaddr_format(peer, who);
    kprintf("sshd: connection from %s\n", who);

    int rc = -1;
    do {
        if (version_exchange(s) != 0) { kprintf("sshd: version exchange failed\n"); break; }

        buf my_kex; buf_init(&my_kex, 512);
        build_kexinit(&my_kex, 1);
        if (my_kex.oom || pkt_send(s, my_kex.b, my_kex.len) != 0) { buf_free(&my_kex); break; }

        if (pkt_recv(s, IOTIMEOUT) != 0) { buf_free(&my_kex); break; }
        uint8_t *peer_kex = (uint8_t *)kmalloc(s->pktlen);
        if (!peer_kex) { buf_free(&my_kex); break; }
        uint32_t peer_kex_len = s->pktlen;
        memcpy(peer_kex, s->pkt, peer_kex_len);

        const char *why = "";
        if (negotiate(s, peer_kex, peer_kex_len, &why) != 0) {
            kprintf("sshd: no common %s\n", why);
            send_disconnect(s, 3, "no matching algorithm");
            kfree(peer_kex); buf_free(&my_kex); break;
        }
        int kexrc = server_kex(s, &my_kex, peer_kex, peer_kex_len);
        kfree(peer_kex); buf_free(&my_kex);
        if (kexrc != 0) { kprintf("sshd: key exchange failed\n"); break; }

        char user[64] = {0};
        int  uid = -1;
        if (server_auth(s, user, sizeof user, &uid) != 0) break;
        kprintf("sshd: %s authenticated\n", user);

        int caller_uid = users_current_uid();
        fs_node *caller_cwd = fs_cwd();
        users_login(uid);
        fs_node *home = fs_lookup(users_home());
        if (home && home->is_dir) fs_set_cwd(home);
        // each login gets its own copy of the namespace, so binds stay put
        ns_t *caller_ns = ns_session(), *mine = ns_copy(ns_root());
        if (mine) ns_set_session(mine);
        rc = server_session(s, user);
        ns_t *left = ns_session();
        ns_set_session(caller_ns);
        if (mine && left != caller_ns) ns_put(left);
        users_login(caller_uid);
        if (caller_cwd) fs_set_cwd(caller_cwd);
        kprintf("sshd: session for %s ended\n", user);
    } while (0);

    kfree(s);
    return rc;
}

int ssh_server_run(uint16_t port) {
    if (ssh_hostkey_load() != 0) return -1;
    if (!netif_default()) { kprintf("sshd: no network interface is up\n"); return -1; }
    if (tcp_listen(port) != 0) { kprintf("sshd: cannot listen on port %u\n", port); return -1; }

    char fp[80];
    ssh_hostkey_fingerprint(fp, sizeof fp);
    kprintf("sshd: listening on %u.%u.%u.%u:%u  (any key stops)\n",
            (net_ip >> 24) & 0xFF, (net_ip >> 16) & 0xFF,
            (net_ip >> 8) & 0xFF, net_ip & 0xFF, port);
    kprintf("sshd: host key %s\n", fp);

    int served = 0;
    for (;;) {
        if (kbd_trygetc() >= 0) break;
        struct tcp_conn *c = tcp_accept(port, 250);
        if (!c) continue;
        netaddr peer; tcp_peer_addr(c, &peer);
        serve_one(c, &peer);
        tcp_close(c);
        served++;
    }
    tcp_unlisten(port);
    kprintf("sshd: stopped after %d connection%s\n", served, served == 1 ? "" : "s");
    return 0;
}


#define MSG_USERAUTH_BANNER   53
#define MSG_CHANNEL_EXTENDED_DATA 95
#define SSH_KNOWN_HOSTS "/etc/ssh/known_hosts"

static void blob_fingerprint(const uint8_t *blob, uint32_t len, char *out, uint32_t cap) {
    uint8_t h[32];
    sha256(blob, len, h);
    char b[64];
    uint32_t n = b64(h, 32, b, sizeof b);
    while (n && b[n-1] == '=') b[--n] = 0;
    snprintf(out, cap, "SHA256:%s", b);
}

static int mpint_to_32(const uint8_t *p, uint32_t n, uint8_t out[32]) {
    while (n && p[0] == 0) { p++; n--; }
    if (n > 32) return -1;
    memset(out, 0, 32);
    memcpy(out + (32 - n), p, n);
    return 0;
}

static int known_hosts_find(const char *host, char *fp_out, uint32_t cap) {
    fs_node *f = fs_lookup(SSH_KNOWN_HOSTS);
    if (!f || !f->data) return 0;
    uint32_t i = 0, hl = (uint32_t)strlen(host);
    while (i < f->size) {
        uint32_t e = i;
        while (e < f->size && f->data[e] != '\n') e++;
        if (e - i > hl + 1 && !memcmp(f->data + i, host, hl) && f->data[i + hl] == ' ') {
            uint32_t o = 0, p = i + hl + 1;
            while (p < e && o < cap - 1) fp_out[o++] = (char)f->data[p++];
            fp_out[o] = 0;
            return 1;
        }
        i = e + 1;
    }
    return 0;
}

static void known_hosts_add(const char *host, const char *fp) {
    if (!fs_lookup("/etc/ssh")) {
        if (!fs_lookup("/etc")) fs_create("/etc", 1);
        fs_create("/etc/ssh", 1);
    }
    fs_node *f = fs_lookup(SSH_KNOWN_HOSTS);
    if (!f) f = fs_create(SSH_KNOWN_HOSTS, 0);
    if (!f) return;
    char line[160];
    snprintf(line, sizeof line, "%s %s\n", host, fp);
    fs_append(f, line, (uint32_t)strlen(line));
    f->mode = 0644;
}

int ssh_known_hosts_list(int idx, char *host, uint32_t hcap, char *fp, uint32_t fcap) {
    fs_node *f = fs_lookup(SSH_KNOWN_HOSTS);
    if (!f || !f->data) return 0;
    uint32_t i = 0;
    int n = 0;
    while (i < f->size) {
        uint32_t e = i;
        while (e < f->size && f->data[e] != '\n') e++;
        if (e > i) {
            if (n++ == idx) {
                uint32_t sp = i;
                while (sp < e && f->data[sp] != ' ') sp++;
                uint32_t o = 0;
                for (uint32_t p = i; p < sp && o < hcap - 1; p++) host[o++] = (char)f->data[p];
                host[o] = 0;
                o = 0;
                for (uint32_t p = sp + 1; p < e && o < fcap - 1; p++) fp[o++] = (char)f->data[p];
                fp[o] = 0;
                return 1;
            }
        }
        i = e + 1;
    }
    return 0;
}

int ssh_known_hosts_forget(const char *host) {
    fs_node *f = fs_lookup(SSH_KNOWN_HOSTS);
    if (!f || !f->data) return -1;
    uint32_t hl = (uint32_t)strlen(host);
    char *out = (char *)kmalloc(f->size + 1);
    if (!out) return -1;
    uint32_t i = 0, n = 0;
    int dropped = 0;
    while (i < f->size) {
        uint32_t e = i;
        while (e < f->size && f->data[e] != '\n') e++;
        uint32_t len = e - i;
        int match = len > hl && !memcmp(f->data + i, host, hl) && f->data[i + hl] == ' ';
        if (match) dropped = 1;
        else if (len) { memcpy(out + n, f->data + i, len); n += len; out[n++] = '\n'; }
        i = e + 1;
    }
    int rc = dropped ? fs_write(f, out, n) : -1;
    kfree(out);
    return rc;
}

// Checks the server's signature on the exchange hash H with the key in blob.
static int hostkey_verify(const char *alg, const uint8_t *blob, uint32_t blen,
                          const uint8_t *sig, uint32_t siglen, const uint8_t H[32]) {
    rdr hb; rd_init(&hb, blob, blen);
    char kt[32]; rd_cstr(&hb, kt, sizeof kt);
    rdr sb; rd_init(&sb, sig, siglen);
    char st[32]; rd_cstr(&sb, st, sizeof st);
    uint32_t sl; const uint8_t *sv = rd_str(&sb, &sl);
    if (hb.bad || sb.bad || strcmp(st, alg)) return -1;

    if (!strcmp(alg, "ssh-ed25519")) {
        uint32_t pl; const uint8_t *pub = rd_str(&hb, &pl);
        if (hb.bad || strcmp(kt, "ssh-ed25519") || pl != 32 || sl != 64) return -1;
        return ed25519_verify(pub, H, 32, sv);
    }
    if (!strcmp(alg, "ecdsa-sha2-nistp256")) {
        char curve[16]; rd_cstr(&hb, curve, sizeof curve);
        uint32_t pl; const uint8_t *pub = rd_str(&hb, &pl);
        if (hb.bad || strcmp(kt, alg) || pl != 65 || pub[0] != 0x04) return -1;
        rdr rsb; rd_init(&rsb, sv, sl);
        uint32_t rl; const uint8_t *rv = rd_str(&rsb, &rl);
        uint32_t ql; const uint8_t *qv = rd_str(&rsb, &ql);
        uint8_t r[32], q[32], Hh[32];
        if (rsb.bad || mpint_to_32(rv, rl, r) || mpint_to_32(qv, ql, q)) return -1;
        sha256(H, 32, Hh);
        return p256_ecdsa_verify(Hh, 32, pub, r, q);
    }
    if (!strncmp(alg, "rsa-sha2-", 9)) {
        uint32_t el; const uint8_t *e = rd_str(&hb, &el);
        uint32_t nl; const uint8_t *n = rd_str(&hb, &nl);
        if (hb.bad || strcmp(kt, "ssh-rsa")) return -1;
        while (nl && !n[0]) { n++; nl--; }
        if (nl < 256 || sl != nl) return -1;          // 2048 bits at least
        uint8_t h[64];
        int is512 = !strcmp(alg, "rsa-sha2-512");
        if (is512) sha512(H, 32, h); else sha256(H, 32, h);
        return rsa_verify_pkcs1(n, nl, e, el, sv, sl, h, is512 ? 64 : 32, is512 ? 2 : 0);
    }
    return -1;
}

static int client_kex(ssh_conn *s, const buf *my_kexinit,
                      const uint8_t *peer_kexinit, uint32_t peer_kexinit_len,
                      const char *host) {
    uint8_t eph_priv[32], Q_C[32], Q_S[32], K[32];
    crypto_rand_bytes(eph_priv, 32);
    static const uint8_t basepoint[32] = { 9 };
    x25519(Q_C, eph_priv, basepoint);

    buf init; buf_init(&init, 64);
    put_u8(&init, MSG_KEX_ECDH_INIT);
    put_str(&init, Q_C, 32);
    int rc = init.oom ? -1 : pkt_send(s, init.b, init.len);
    buf_free(&init);
    if (rc != 0) return -1;

    if (pkt_recv(s, IOTIMEOUT) != 0) return -1;
    if (s->pktlen < 1 || s->pkt[0] != MSG_KEX_ECDH_REPLY) return -1;

    rdr r; rd_init(&r, s->pkt, s->pktlen);
    rd_u8(&r);
    uint32_t kslen;  const uint8_t *ks  = rd_str(&r, &kslen);
    uint32_t qslen;  const uint8_t *qs  = rd_str(&r, &qslen);
    uint32_t siglen; const uint8_t *sig = rd_str(&r, &siglen);
    if (r.bad || qslen != 32) return -1;

    static uint8_t hostblob[1100], sigcopy[1100];
    if (kslen > sizeof hostblob || siglen > sizeof sigcopy) return -1;
    memcpy(hostblob, ks, kslen);
    memcpy(Q_S, qs, 32);
    memcpy(sigcopy, sig, siglen);

    x25519(K, eph_priv, Q_S);

    buf kmp; buf_init(&kmp, 64); put_mpint(&kmp, K, 32);
    buf h; buf_init(&h, 2048);
    put_cstr(&h, SSH_VERSION_STR);
    put_cstr(&h, s->peer_version);
    put_str(&h, my_kexinit->b, my_kexinit->len);
    put_str(&h, peer_kexinit, peer_kexinit_len);
    put_str(&h, hostblob, kslen);
    put_str(&h, Q_C, 32);
    put_str(&h, Q_S, 32);
    put_raw(&h, kmp.b, kmp.len);
    if (h.oom || kmp.oom) { buf_free(&h); buf_free(&kmp); return -1; }

    uint8_t H[32];
    sha256(h.b, h.len, H);
    buf_free(&h);

    if (hostkey_verify(s->algs.hostkey, hostblob, kslen, sigcopy, siglen, H) != 0) {
        kprintf("ssh: the server's %s signature does not verify, not continuing\n", s->algs.hostkey);
        buf_free(&kmp);
        return -1;
    }

    char fp[80], known[80];
    blob_fingerprint(hostblob, kslen, fp, sizeof fp);
    if (known_hosts_find(host, known, sizeof known)) {
        if (strcmp(known, fp) != 0) {
            kprintf("ssh: the host key for %s has CHANGED.\n", host);
            kprintf("     known    %s\n", known);
            kprintf("     offered  %s\n", fp);
            kprintf("     Refusing to continue. Either the machine was rebuilt, in\n"
                    "     which case run `sshkey forget %s`, or somebody is\n"
                    "     between you and it.\n", host);
            buf_free(&kmp);
            return -1;
        }
    } else {
        kprintf("ssh: %s is new. Its %s key fingerprint is\n     %s\n", host, s->algs.hostkey, fp);
        kprintf("     Remembering it in %s.\n", SSH_KNOWN_HOSTS);
        known_hosts_add(host, fp);
    }

    if (newkeys(s) != 0) { buf_free(&kmp); return -1; }
    memcpy(s->session_id, H, 32);
    keys_setup(s, &kmp, H);
    buf_free(&kmp);
    return 0;
}

#define MSG_USERAUTH_PK_OK        60
#define MSG_USERAUTH_INFO_REQUEST 60
#define MSG_USERAUTH_INFO_RESPONSE 61
#define MSG_REQUEST_SUCCESS       81

static int unb64(const char *in, uint32_t n, uint8_t *out, uint32_t cap) {
    uint32_t o = 0, v = 0; int bits = 0;
    for (uint32_t i = 0; i < n; i++) {
        char c = in[i];
        const char *p = c ? strchr(b64tab, c) : 0;
        if (c == '=') break;
        if (!p) { if (c == '\n' || c == '\r' || c == ' ') continue; return -1; }
        v = (v << 6) | (uint32_t)(p - b64tab);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o >= cap) return -1;
            out[o++] = (uint8_t)(v >> bits);
        }
    }
    return (int)o;
}

static void ed25519_blob(buf *o, const uint8_t pub[32]) {
    put_cstr(o, "ssh-ed25519");
    put_str(o, pub, 32);
}

static void key_path(char *out, uint32_t cap, const char *home, const char *leaf) {
    snprintf(out, cap, "%s/.ssh/%s", (home && home[0]) ? home : "", leaf);
}

// ~/.ssh/id_ed25519 is kept in OpenSSH's own format, so keys move both ways.
int ssh_userkey_load(const char *home, uint8_t seed[32], uint8_t pub[32]) {
    char path[FS_PATH_MAX];
    key_path(path, sizeof path, home, "id_ed25519");
    fs_node *f = fs_lookup(path);
    if (!f || f->is_dir || !f->data) return -1;
    const char *begin = "-----BEGIN OPENSSH PRIVATE KEY-----";
    char *txt = (char *)kmalloc(f->size + 1);
    if (!txt) return -1;
    memcpy(txt, f->data, f->size); txt[f->size] = 0;
    char *a = strstr(txt, begin), *e = a ? strstr(a, "-----END") : 0;
    uint8_t *bin = (uint8_t *)kmalloc(f->size);
    int n = (a && e && bin) ? unb64(a + strlen(begin), (uint32_t)(e - a - strlen(begin)), bin, f->size) : -1;
    kfree(txt);
    int rc = -1;
    if (n > 15 && !memcmp(bin, "openssh-key-v1", 15)) {
        rdr r; rd_init(&r, bin + 15, (uint32_t)n - 15);
        char ciph[16], kdf[16];
        rd_cstr(&r, ciph, sizeof ciph); rd_cstr(&r, kdf, sizeof kdf);
        uint32_t l; rd_str(&r, &l);
        uint32_t nkeys = rd_u32(&r);
        rd_str(&r, &l);
        uint32_t pl; const uint8_t *priv = rd_str(&r, &pl);
        if (!r.bad && nkeys == 1 && !strcmp(ciph, "none")) {
            rdr q; rd_init(&q, priv, pl);
            uint32_t c1 = rd_u32(&q), c2 = rd_u32(&q);
            char kt[16]; rd_cstr(&q, kt, sizeof kt);
            uint32_t pkl; const uint8_t *pk = rd_str(&q, &pkl);
            uint32_t skl; const uint8_t *sk = rd_str(&q, &skl);
            if (!q.bad && c1 == c2 && !strcmp(kt, "ssh-ed25519") && pkl == 32 && skl == 64) {
                memcpy(seed, sk, 32);
                memcpy(pub, pk, 32);
                rc = 0;
            }
        } else if (!r.bad && strcmp(ciph, "none")) {
            kprintf("ssh: %s has a passphrase, which BoltOS can't open yet\n", path);
        }
    }
    if (bin) { memset(bin, 0, f->size); kfree(bin); }
    return rc;
}

static int write_file(const char *path, const void *d, uint32_t n, int mode) {
    fs_node *f = fs_lookup(path);
    if (!f) f = fs_create(path, 0);
    if (!f || fs_write(f, d, n) != 0) return -1;
    f->mode = (uint16_t)mode;
    return 0;
}

int ssh_userkey_publine(const uint8_t pub[32], const char *comment, char *out, uint32_t cap) {
    buf b; buf_init(&b, 64);
    ed25519_blob(&b, pub);
    char enc[128];
    b64(b.b, b.len, enc, sizeof enc);
    buf_free(&b);
    return snprintf(out, cap, "ssh-ed25519 %s %s", enc, comment ? comment : "");
}

int ssh_userkey_generate(const char *home, const char *comment) {
    uint8_t seed[32], pub[32];
    crypto_rand_stir(0, 0);
    crypto_rand_bytes(seed, 32);
    ed25519_pub_from_seed(seed, pub);

    buf k; buf_init(&k, 256);
    put_raw(&k, "openssh-key-v1", 15);
    put_cstr(&k, "none"); put_cstr(&k, "none"); put_cstr(&k, "");
    put_u32(&k, 1);
    buf pb; buf_init(&pb, 64); ed25519_blob(&pb, pub);
    put_str(&k, pb.b, pb.len);
    buf_free(&pb);
    buf pv; buf_init(&pv, 160);
    uint32_t check; crypto_rand_bytes(&check, 4);
    put_u32(&pv, check); put_u32(&pv, check);
    put_cstr(&pv, "ssh-ed25519");
    put_str(&pv, pub, 32);
    uint8_t sk[64]; memcpy(sk, seed, 32); memcpy(sk + 32, pub, 32);
    put_str(&pv, sk, 64);
    put_cstr(&pv, comment ? comment : "");
    for (uint8_t i = 1; pv.len % 8; i++) put_u8(&pv, i);
    put_str(&k, pv.b, pv.len);
    memset(pv.b, 0, pv.len); buf_free(&pv);
    memset(sk, 0, sizeof sk); memset(seed, 0, sizeof seed);
    if (k.oom) { buf_free(&k); return -1; }

    uint32_t cap = k.len * 2 + 200;
    char *txt = (char *)kmalloc(cap), *enc = (char *)kmalloc(cap);
    if (!txt || !enc) { kfree(txt); kfree(enc); buf_free(&k); return -1; }
    uint32_t en = b64(k.b, k.len, enc, cap);
    memset(k.b, 0, k.len); buf_free(&k);
    uint32_t o = (uint32_t)snprintf(txt, cap, "-----BEGIN OPENSSH PRIVATE KEY-----\n");
    for (uint32_t i = 0; i < en; i += 70) {
        uint32_t take = en - i < 70 ? en - i : 70;
        memcpy(txt + o, enc + i, take); o += take; txt[o++] = '\n';
    }
    o += (uint32_t)snprintf(txt + o, cap - o, "-----END OPENSSH PRIVATE KEY-----\n");
    memset(enc, 0, cap); kfree(enc);

    char dir[FS_PATH_MAX], path[FS_PATH_MAX];
    snprintf(dir, sizeof dir, "%s/.ssh", (home && home[0]) ? home : "");
    if (!fs_lookup(dir) && !fs_create(dir, 1)) { kfree(txt); return -1; }
    fs_node *dn = fs_lookup(dir);
    if (dn) dn->mode = 0700;
    key_path(path, sizeof path, home, "id_ed25519");
    int rc = write_file(path, txt, o, 0600);
    memset(txt, 0, cap); kfree(txt);
    if (rc) return -1;

    char line[200];
    ssh_userkey_publine(pub, comment, line, sizeof line - 1);
    strlcat(line, "\n", sizeof line);
    key_path(path, sizeof path, home, "id_ed25519.pub");
    return write_file(path, line, (uint32_t)strlen(line), 0644);
}

// Reads replies during user auth. Returns the message type the caller acts on.
static int auth_reply(ssh_conn *s, char *methods, uint32_t cap) {
    for (;;) {
        if (pkt_recv(s, IOTIMEOUT) != 0 || s->pktlen < 1) return -1;
        rdr r; rd_init(&r, s->pkt, s->pktlen);
        uint8_t t = rd_u8(&r);
        if (t == MSG_IGNORE || t == MSG_DEBUG) continue;
        if (t == MSG_USERAUTH_BANNER) {
            uint32_t n; const uint8_t *m = rd_str(&r, &n);
            if (!r.bad) for (uint32_t i = 0; i < n; i++) kputc((char)m[i]);
            continue;
        }
        if (t == MSG_USERAUTH_FAILURE && methods) rd_cstr(&r, methods, cap);
        if (t == MSG_DISCONNECT) {
            rd_u32(&r);
            char why[120]; rd_cstr(&r, why, sizeof why);
            kprintf("ssh: the server hung up: %s\n", why);
            return -1;
        }
        return t;
    }
}

static void auth_head(buf *a, const char *user, const char *method) {
    put_u8(a, MSG_USERAUTH_REQUEST);
    put_cstr(a, user);
    put_cstr(a, "ssh-connection");
    put_cstr(a, method);
}

static int send_buf(ssh_conn *s, buf *b) {
    int rc = b->oom ? -1 : pkt_send(s, b->b, b->len);
    buf_free(b);
    return rc;
}

// 1 logged in, 0 refused (methods filled in), -1 broken
static int auth_publickey(ssh_conn *s, const char *user, const uint8_t seed[32],
                          const uint8_t pub[32], char *methods, uint32_t cap) {
    buf blob; buf_init(&blob, 64); ed25519_blob(&blob, pub);
    buf sd; buf_init(&sd, 256);
    put_str(&sd, s->session_id, 32);
    auth_head(&sd, user, "publickey");
    put_u8(&sd, 1);
    put_cstr(&sd, "ssh-ed25519");
    put_str(&sd, blob.b, blob.len);
    uint8_t sig[64];
    ed25519_sign(seed, pub, sd.b, sd.len, sig);

    buf a; buf_init(&a, 256);
    put_raw(&a, sd.b + 4 + 32, sd.len - 4 - 32);
    buf sb; buf_init(&sb, 96);
    put_cstr(&sb, "ssh-ed25519");
    put_str(&sb, sig, 64);
    put_str(&a, sb.b, sb.len);
    buf_free(&sb); buf_free(&sd); buf_free(&blob);
    if (send_buf(s, &a) != 0) return -1;
    int t = auth_reply(s, methods, cap);
    if (t == MSG_USERAUTH_SUCCESS) return 1;
    return t == MSG_USERAUTH_FAILURE ? 0 : -1;
}

static int auth_password(ssh_conn *s, const char *user, const char *pw, char *methods, uint32_t cap) {
    buf a; buf_init(&a, 128);
    auth_head(&a, user, "password");
    put_u8(&a, 0);
    put_cstr(&a, pw);
    if (send_buf(s, &a) != 0) return -1;
    int t = auth_reply(s, methods, cap);
    if (t == MSG_USERAUTH_SUCCESS) return 1;
    return t == MSG_USERAUTH_FAILURE ? 0 : -1;
}

// keyboard-interactive (RFC 4256): what macOS and PAM setups ask for.
static int auth_kbdint(ssh_conn *s, const char *user, const char *pw, char *methods, uint32_t cap) {
    buf a; buf_init(&a, 128);
    auth_head(&a, user, "keyboard-interactive");
    put_cstr(&a, "");
    put_cstr(&a, "");
    if (send_buf(s, &a) != 0) return -1;
    int used_pw = 0;
    for (int round = 0; round < 8; round++) {
        int t = auth_reply(s, methods, cap);
        if (t == MSG_USERAUTH_SUCCESS) return 1;
        if (t == MSG_USERAUTH_FAILURE) return 0;
        if (t != MSG_USERAUTH_INFO_REQUEST) return -1;
        rdr r; rd_init(&r, s->pkt, s->pktlen);
        rd_u8(&r);
        char name[80], instr[200], lang[16];
        rd_cstr(&r, name, sizeof name); rd_cstr(&r, instr, sizeof instr); rd_cstr(&r, lang, sizeof lang);
        uint32_t np = rd_u32(&r);
        if (r.bad || np > 8) return -1;
        if (name[0]) kprintf("%s\n", name);
        if (instr[0]) kprintf("%s\n", instr);
        buf o; buf_init(&o, 128);
        put_u8(&o, MSG_USERAUTH_INFO_RESPONSE);
        put_u32(&o, np);
        for (uint32_t i = 0; i < np; i++) {
            char prompt[120]; rd_cstr(&r, prompt, sizeof prompt);
            uint8_t echo = rd_u8(&r);
            char ans[128];
            if (!echo && pw && !used_pw) { strlcpy(ans, pw, sizeof ans); used_pw = 1; }
            else {
                kprintf("%s", prompt);
                if (echo) sh_readline(ans, sizeof ans); else sh_readpass(ans, sizeof ans);
            }
            put_cstr(&o, ans);
            memset(ans, 0, sizeof ans);
        }
        if (r.bad) { buf_free(&o); return -1; }
        if (send_buf(s, &o) != 0) return -1;
    }
    return -1;
}

static int client_auth(ssh_conn *s, const char *user, const char *host, const char *password) {
    buf o; buf_init(&o, 64);
    put_u8(&o, MSG_SERVICE_REQUEST);
    put_cstr(&o, "ssh-userauth");
    if (send_buf(s, &o) != 0) return -1;
    if (auth_reply(s, 0, 0) != MSG_SERVICE_ACCEPT) return -1;

    char methods[160] = "";
    uint8_t seed[32], pub[32];
    if (ssh_userkey_load(users_home(), seed, pub) == 0) {
        int r = auth_publickey(s, user, seed, pub, methods, sizeof methods);
        memset(seed, 0, sizeof seed);
        if (r != 0) return r == 1 ? 0 : -1;
    } else {
        buf a; buf_init(&a, 64);
        auth_head(&a, user, "none");
        if (send_buf(s, &a) != 0) return -1;
        int t = auth_reply(s, methods, sizeof methods);
        if (t == MSG_USERAUTH_SUCCESS) return 0;
        if (t != MSG_USERAUTH_FAILURE) return -1;
    }

    for (int tries = 0; tries < 3; tries++) {
        const uint8_t *m = (const uint8_t *)methods;
        uint32_t ml = (uint32_t)strlen(methods);
        int pw_ok = name_in_list(m, ml, "password");
        int ki_ok = name_in_list(m, ml, "keyboard-interactive");
        if (!pw_ok && !ki_ok) {
            kprintf("ssh: %s only takes %s", host, methods[0] ? methods : "nothing we have");
            kprintf(name_in_list(m, ml, "publickey") ? "; run ssh-keygen and add the key to its authorized_keys\n" : "\n");
            return -1;
        }
        char pwbuf[128];
        const char *pw = password;
        if (!pw && pw_ok) {
            kprintf("%s@%s's password: ", user, host);
            sh_readpass(pwbuf, sizeof pwbuf);
            pw = pwbuf;
        }
        int r = pw_ok ? auth_password(s, user, pw, methods, sizeof methods)
                      : auth_kbdint(s, user, pw, methods, sizeof methods);
        memset(pwbuf, 0, sizeof pwbuf);
        if (r == 1) return 0;
        if (r < 0) return -1;
        kprintf("ssh: permission denied\n");
        if (password) break;
    }
    kprintf("ssh: authentication failed for '%s'\n", user);
    return -1;
}

static void chan_simple(ssh_conn *s, uint8_t type, uint32_t ch) {
    buf c; buf_init(&c, 16);
    put_u8(&c, type);
    put_u32(&c, ch);
    send_buf(s, &c);
}

static int client_session(ssh_conn *s, const char *command) {
    const uint32_t local_ch = 0, window = 1u << 20, maxpkt = 32768;
    int pty = !command && !strstr(s->peer_version, "BoltOS");

    buf o; buf_init(&o, 64);
    put_u8(&o, MSG_CHANNEL_OPEN);
    put_cstr(&o, "session");
    put_u32(&o, local_ch);
    put_u32(&o, window);
    put_u32(&o, maxpkt);
    if (send_buf(s, &o) != 0) return -1;

    uint32_t peer_ch = 0;
    for (;;) {
        if (pkt_recv(s, IOTIMEOUT) != 0 || s->pktlen < 1) return -1;
        uint8_t t = s->pkt[0];
        if (t == MSG_CHANNEL_OPEN_CONFIRMATION) {
            rdr r; rd_init(&r, s->pkt, s->pktlen);
            rd_u8(&r); rd_u32(&r);
            peer_ch = rd_u32(&r);
            if (r.bad) return -1;
            break;
        }
        if (t == MSG_CHANNEL_OPEN_FAILURE) {
            kprintf("ssh: the server refused to open a session\n");
            return -1;
        }
        if (t == MSG_GLOBAL_REQUEST) {
            rdr r; rd_init(&r, s->pkt, s->pktlen); rd_u8(&r);
            char what[64]; rd_cstr(&r, what, sizeof what);
            if (rd_u8(&r)) { uint8_t f = MSG_REQUEST_FAILURE; pkt_send(s, &f, 1); }
            continue;
        }
        if (t == MSG_IGNORE || t == MSG_DEBUG) continue;
        return -1;
    }

    if (pty) {
        // a dumb terminal: the console here only follows a few escapes
        buf p; buf_init(&p, 64);
        put_u8(&p, MSG_CHANNEL_REQUEST);
        put_u32(&p, peer_ch);
        put_cstr(&p, "pty-req");
        put_u8(&p, 0);
        put_cstr(&p, "dumb");
        put_u32(&p, 80); put_u32(&p, 24); put_u32(&p, 0); put_u32(&p, 0);
        put_str(&p, "\0", 1);
        if (send_buf(s, &p) != 0) return -1;
    }

    buf req; buf_init(&req, 128);
    put_u8(&req, MSG_CHANNEL_REQUEST);
    put_u32(&req, peer_ch);
    if (command) {
        put_cstr(&req, "exec");
        put_u8(&req, 1);
        put_cstr(&req, command);
    } else {
        put_cstr(&req, "shell");
        put_u8(&req, 1);
    }
    if (send_buf(s, &req) != 0) return -1;

    uint32_t local_window = window;
    int exit_status = 0, open = 1, sent_eof = 0;
    while (open) {
        if (!command) {
            int c;
            while ((c = kbd_trygetc()) >= 0) {
                if (c == 4 && !pty) {
                    if (!sent_eof) { chan_simple(s, MSG_CHANNEL_EOF, peer_ch); sent_eof = 1; }
                    continue;
                }
                uint8_t ch = (uint8_t)c;
                if (pty && ch == '\b') ch = 0x7f;        // what a Unix tty calls erase
                if (!pty) kputc((char)c);
                send_channel_data(s, peer_ch, &ch, 1);
            }
        }

        if (pkt_recv(s, 200) != 0) {
            if (!tcp_is_open(s->tcp)) break;
            continue;
        }
        if (s->pktlen < 1) continue;
        rdr r; rd_init(&r, s->pkt, s->pktlen);
        uint8_t t = rd_u8(&r);

        uint32_t got = 0;
        switch (t) {
        case MSG_CHANNEL_DATA: {
            rd_u32(&r);
            uint32_t n; const uint8_t *d = rd_str(&r, &n);
            if (!r.bad) { for (uint32_t i = 0; i < n; i++) kputc((char)d[i]); got = n; }
            break;
        }
        case MSG_CHANNEL_EXTENDED_DATA: {
            rd_u32(&r); rd_u32(&r);
            uint32_t n; const uint8_t *d = rd_str(&r, &n);
            if (!r.bad) { for (uint32_t i = 0; i < n; i++) kputc((char)d[i]); got = n; }
            break;
        }
        case MSG_CHANNEL_REQUEST: {
            rd_u32(&r);
            char what[40]; rd_cstr(&r, what, sizeof what);
            uint8_t want = rd_u8(&r);
            if (!r.bad && !strcmp(what, "exit-status")) exit_status = (int)rd_u32(&r);
            else if (!r.bad && !strcmp(what, "exit-signal")) {
                char sig[24]; rd_cstr(&r, sig, sizeof sig);
                kprintf("ssh: remote command killed by SIG%s\n", sig);
                exit_status = 128;
            }
            if (want) chan_simple(s, MSG_CHANNEL_FAILURE, peer_ch);
            break;
        }
        case MSG_GLOBAL_REQUEST: {
            char what[64]; rd_cstr(&r, what, sizeof what);
            if (rd_u8(&r)) { uint8_t f = MSG_REQUEST_FAILURE; pkt_send(s, &f, 1); }
            break;
        }
        case MSG_CHANNEL_EOF:
            break;
        case MSG_CHANNEL_CLOSE:
            chan_simple(s, MSG_CHANNEL_CLOSE, peer_ch);
            open = 0;
            break;
        case MSG_DISCONNECT:
            open = 0;
            break;
        default:
            break;
        }

        // keep the far end talking: top the window back up past halfway
        local_window = got > local_window ? 0 : local_window - got;
        if (local_window < window / 2) {
            buf w; buf_init(&w, 16);
            put_u8(&w, MSG_CHANNEL_WINDOW_ADJUST);
            put_u32(&w, peer_ch);
            put_u32(&w, window - local_window);
            send_buf(s, &w);
            local_window = window;
        }
    }
    return exit_status;
}

int ssh_client_connect(const char *host, uint16_t port, const char *user,
                       const char *password, const char *command, int *status_out) {
    netaddr addr;
    if (!dns_resolve_addr(host, &addr, 4000)) {
        kprintf("ssh: cannot resolve '%s'\n", host);
        return -1;
    }

    struct tcp_conn *tc = tcp_connect_addr(&addr, port, 5000);
    if (!tc) {
        kprintf("ssh: cannot connect to %s port %u\n", host, (unsigned)port);
        return -1;
    }

    ssh_conn *s = (ssh_conn *)kmalloc(sizeof *s);
    if (!s) { tcp_close(tc); return -1; }
    memset(s, 0, sizeof *s);
    s->tcp = tc;
    s->is_server = 0;

    int rc = -1;
    buf mine; buf_init(&mine, 256);
    do {
        if (version_exchange(s) != 0) { kprintf("ssh: no SSH version from the server\n"); break; }

        build_kexinit(&mine, 0);
        if (mine.oom || pkt_send(s, mine.b, mine.len) != 0) break;
        if (pkt_recv(s, IOTIMEOUT) != 0) break;

        const char *why = 0;
        if (negotiate(s, s->pkt, s->pktlen, &why) != 0) {
            kprintf("ssh: no shared %s with the server\n", why ? why : "algorithm");
            break;
        }
        static uint8_t peer_kexinit[4096];
        if (s->pktlen > sizeof peer_kexinit) break;
        uint32_t peer_len = s->pktlen;
        memcpy(peer_kexinit, s->pkt, peer_len);

        char hostid[100];
        if (port == SSH_PORT) strlcpy(hostid, host, sizeof hostid);
        else snprintf(hostid, sizeof hostid, "[%s]:%u", host, (unsigned)port);
        if (client_kex(s, &mine, peer_kexinit, peer_len, hostid) != 0) break;
        if (client_auth(s, user, host, password) != 0) break;
        int st = client_session(s, command);
        if (status_out) *status_out = st;
        rc = 0;
    } while (0);

    buf_free(&mine);
    if (rc != 0) send_disconnect(s, 2, "bye");
    tcp_close(tc);
    kfree(s);
    return rc;
}
