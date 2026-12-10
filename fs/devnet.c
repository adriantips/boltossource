// '#I': the network as files, the way Plan 9 lays out /net.
//   /net/cs              write "tcp!host!port", read "/net/tcp/clone addr!port"
//   /net/tcp/clone       open it to get a new conversation; reads its number
//   /net/tcp/N/ctl       "connect addr!port", "announce port", "hangup"
//   /net/tcp/N/data      the byte stream
//   /net/tcp/N/listen    open blocks until a call comes in on an announced port
//   /net/tcp/N/{local,remote,status}
#include <stdint.h>
#include "ns.h"
#include "vfs.h"
#include "net.h"
#include "netif.h"
#include "kheap.h"
#include "string.h"
#include "stdlib.h"
#include <stdio.h>

#define NCONV 16

typedef struct {
    int       used, refs;
    struct tcp_conn *c;
    uint16_t  announced;
    netaddr   raddr;
    uint16_t  rport;
    char      err[48];
} conv_t;

static conv_t conv[NCONV];
static fs_node *g_root, *g_tcp;
static ns_tree *g_tree;
static char g_cs_answer[96];

enum { F_NONE, F_CS, F_CLONE, F_CTL, F_DATA, F_LISTEN, F_LOCAL, F_REMOTE, F_STATUS };

typedef struct { int kind; int conv; } nodeinfo;

static const fs_srv netsrv;

static void set_text(fs_node *n, const char *t) {
    uint32_t len = (uint32_t)strlen(t);
    if (n->cap < len + 1) {
        uint8_t *d = (uint8_t *)kmalloc(len + 1);
        if (!d) return;
        if (n->data) kfree(n->data);
        n->data = d; n->cap = len + 1;
    }
    memcpy(n->data, t, len);
    n->size = len;
}

static fs_node *leaf(fs_node *dir, const char *name, int is_dir, int kind, int c) {
    fs_node *n = fs_new_child(dir, name, is_dir);
    if (!n) return 0;
    n->srv = &netsrv;
    nodeinfo *ni = (nodeinfo *)kmalloc(sizeof(nodeinfo));
    if (ni) { ni->kind = kind; ni->conv = c; }
    n->aux = ni;
    return n;
}

static int kind_of(fs_node *n, int *c) {
    nodeinfo *ni = (nodeinfo *)n->aux;
    if (!ni) return F_NONE;
    if (c) *c = ni->conv;
    return ni->kind;
}

static int conv_alloc(void) {
    for (int i = 0; i < NCONV; i++)
        if (!conv[i].used) { memset(&conv[i], 0, sizeof conv[i]); conv[i].used = 1; return i; }
    return -1;
}

static void conv_release(int i) {
    conv_t *v = &conv[i];
    if (--v->refs > 0) return;
    if (v->c) tcp_close(v->c);
    if (v->announced) tcp_unlisten(v->announced);
    memset(v, 0, sizeof *v);
}

static const char *conv_status(conv_t *v) {
    if (v->c) return tcp_is_open(v->c) ? "Established" : "Closed";
    if (v->announced) return "Listen";
    return "Idle";
}

// addr!port, where addr may be a name ("tcp!" in front is fine too)
static int parse_addr(const char *s, netaddr *a, uint16_t *port, int resolve) {
    char buf[96];
    strlcpy(buf, s, sizeof buf);
    char *p = buf;
    if (!strncmp(p, "tcp!", 4)) p += 4;
    char *bang = strrchr(p, '!');
    if (!bang) return -1;
    *bang = 0;
    int v = atoi(bang + 1);
    if (v <= 0 || v > 65535) return -1;
    *port = (uint16_t)v;
    if (netaddr_parse(p, a) == 0) return 0;
    if (!resolve) return -1;
    return dns_resolve_addr(p, a, 4000) ? 0 : -1;
}

static int ctl_cmd(int i, const char *cmd) {
    conv_t *v = &conv[i];
    char line[128];
    strlcpy(line, cmd, sizeof line);
    char *nl = strchr(line, '\n'); if (nl) *nl = 0;
    if (!strncmp(line, "connect ", 8)) {
        netaddr a; uint16_t port;
        if (v->c) { strlcpy(v->err, "already connected", sizeof v->err); return -1; }
        if (parse_addr(line + 8, &a, &port, 1)) { strlcpy(v->err, "bad address", sizeof v->err); return -1; }
        v->c = tcp_connect_addr(&a, port, 5000);
        if (!v->c) { strlcpy(v->err, "connection refused", sizeof v->err); return -1; }
        v->raddr = a; v->rport = port;
        return 0;
    }
    if (!strncmp(line, "announce ", 9)) {
        const char *p = line + 9;
        const char *bang = strrchr(p, '!');
        int port = atoi(bang ? bang + 1 : p);
        if (port <= 0 || port > 65535 || tcp_listen((uint16_t)port) != 0) {
            strlcpy(v->err, "can't announce", sizeof v->err); return -1;
        }
        v->announced = (uint16_t)port;
        return 0;
    }
    if (!strcmp(line, "hangup")) {
        if (v->c) { tcp_close(v->c); v->c = 0; }
        return 0;
    }
    strlcpy(v->err, "unknown control message", sizeof v->err);
    return -1;
}

static void conv_text(int i, int kind, char *out, uint32_t cap) {
    conv_t *v = &conv[i];
    char a[NETADDR_STRLEN];
    switch (kind) {
    case F_CLONE: case F_CTL: case F_LISTEN:
        snprintf(out, cap, "%d", i); break;
    case F_STATUS:
        snprintf(out, cap, "tcp/%d %d %s\n", i, v->refs, conv_status(v)); break;
    case F_REMOTE:
        if (v->c) { netaddr_format(&v->raddr, a); snprintf(out, cap, "%s!%u\n", a, v->rport); }
        else snprintf(out, cap, "::!0\n");
        break;
    case F_LOCAL: {
        netaddr me = netaddr_v4(net_ip);
        netaddr_format(&me, a);
        snprintf(out, cap, "%s!%u\n", a, v->announced);
        break;
    }
    default: out[0] = 0;
    }
}

static int cs_lookup(const char *q, char *out, uint32_t cap) {
    netaddr a; uint16_t port;
    char req[96];
    strlcpy(req, q, sizeof req);
    char *nl = strchr(req, '\n'); if (nl) *nl = 0;
    if (strncmp(req, "tcp!", 4) && strncmp(req, "net!", 4)) return -1;
    if (parse_addr(req + 4, &a, &port, 1)) return -1;
    char s[NETADDR_STRLEN];
    netaddr_format(&a, s);
    snprintf(out, cap, "/net/tcp/clone %s!%u", s, port);
    return 0;
}

// --- tree upkeep -------------------------------------------------------

static fs_node *raw_child(fs_node *dir, const char *name) {
    for (fs_node *c = dir->child; c; c = c->next) if (!strcmp(c->name, name)) return c;
    return 0;
}

static void conv_dir(int i) {
    char name[8];
    snprintf(name, sizeof name, "%d", i);
    if (raw_child(g_tcp, name)) return;
    fs_node *d = leaf(g_tcp, name, 1, F_NONE, i);
    if (!d) return;
    leaf(d, "ctl", 0, F_CTL, i);
    leaf(d, "data", 0, F_DATA, i);
    leaf(d, "listen", 0, F_LISTEN, i);
    leaf(d, "local", 0, F_LOCAL, i);
    leaf(d, "remote", 0, F_REMOTE, i);
    leaf(d, "status", 0, F_STATUS, i);
}

static int net_fill(fs_node *dir) {
    if (dir != g_tcp) return 0;
    for (int i = 0; i < NCONV; i++) if (conv[i].used) conv_dir(i);
    for (fs_node *c = g_tcp->child, *nx; c; c = nx) {
        nx = c->next;
        if (!c->is_dir) continue;
        int i = atoi(c->name);
        if (i >= 0 && i < NCONV && !conv[i].used) fs_drop_node(c);
    }
    return 0;
}

static int net_load(fs_node *n) {
    int c = 0, k = kind_of(n, &c);
    char t[96];
    if (k == F_CS) { set_text(n, g_cs_answer); return 0; }
    if (k == F_CLONE || k == F_DATA) { set_text(n, ""); return 0; }
    if (k == F_NONE) return 0;
    conv_text(c, k, t, sizeof t);
    set_text(n, t);
    return 0;
}

static int net_store(fs_node *n) {
    int c = 0, k = kind_of(n, &c);
    char t[128];
    uint32_t len = n->size < sizeof t - 1 ? n->size : sizeof t - 1;
    memcpy(t, n->data, len); t[len] = 0;
    if (k == F_CS) return cs_lookup(t, g_cs_answer, sizeof g_cs_answer);
    if (k == F_CTL && conv[c].used) return ctl_cmd(c, t);
    if (k == F_DATA && conv[c].c) return tcp_send(conv[c].c, n->data, n->size) < 0 ? -1 : 0;
    return -1;
}

// --- open files --------------------------------------------------------

typedef struct { int kind, conv; char text[96]; } netfile;

static int64_t nf_read(file *f, void *buf, uint64_t len) {
    netfile *nf = (netfile *)f->priv;
    if (nf->kind == F_DATA) {
        conv_t *v = &conv[nf->conv];
        if (!v->c) return -1;
        for (;;) {
            int r = tcp_recv(v->c, buf, len > 65536 ? 65536 : (uint32_t)len, 1000);
            if (r > 0) { f->pos += (uint64_t)r; return r; }
            if (r == 0 || !tcp_is_open(v->c)) return 0;
        }
    }
    const char *t = nf->text;
    if (nf->kind != F_CS) { conv_text(nf->conv, nf->kind, nf->text, sizeof nf->text); }
    uint64_t L = strlen(t);
    if (f->pos >= L) return 0;
    uint64_t n = L - f->pos < len ? L - f->pos : len;
    memcpy(buf, t + f->pos, n);
    f->pos += n;
    return (int64_t)n;
}

static int64_t nf_write(file *f, const void *buf, uint64_t len) {
    netfile *nf = (netfile *)f->priv;
    char t[128];
    uint32_t n = len < sizeof t - 1 ? (uint32_t)len : sizeof t - 1;
    if (nf->kind == F_DATA) {
        conv_t *v = &conv[nf->conv];
        if (!v->c || tcp_send(v->c, buf, (uint32_t)len) < 0) return -1;
        return (int64_t)len;
    }
    memcpy(t, buf, n); t[n] = 0;
    if (nf->kind == F_CS) {
        if (cs_lookup(t, nf->text, sizeof nf->text)) return -1;
        f->pos = 0;
        return (int64_t)len;
    }
    if (nf->kind == F_CTL || nf->kind == F_CLONE || nf->kind == F_LISTEN)
        return ctl_cmd(nf->conv, t) == 0 ? (int64_t)len : -1;
    return -1;
}

static int64_t nf_seek(file *f, int64_t off, int whence) {
    if (whence != SEEK_SET || off < 0) return -1;
    f->pos = (uint64_t)off;
    return off;
}

static void nf_close(file *f) {
    netfile *nf = (netfile *)f->priv;
    if (nf->kind != F_CS && nf->conv >= 0) conv_release(nf->conv);
    kfree(nf);
}

static const file_ops nf_ops = { nf_read, nf_write, nf_seek, nf_close };

static file *net_open(fs_node *n, int flags) {
    int c = -1, k = kind_of(n, &c);
    if (k == F_NONE) return 0;
    netfile *nf = (netfile *)kmalloc(sizeof(netfile));
    file *f = (file *)kmalloc(sizeof(file));
    if (!nf || !f) { kfree(nf); kfree(f); return 0; }
    memset(nf, 0, sizeof *nf);
    nf->kind = k; nf->conv = -1;
    if (k == F_CLONE) {
        c = conv_alloc();
        if (c < 0) { kfree(nf); kfree(f); return 0; }
        conv_dir(c);
    } else if (k == F_LISTEN) {
        conv_t *v = &conv[c];
        if (!v->used || !v->announced) { kfree(nf); kfree(f); return 0; }
        struct tcp_conn *tc = 0;
        while (!tc && v->announced) tc = tcp_accept(v->announced, 1000);
        int nc = tc ? conv_alloc() : -1;
        if (nc < 0) { if (tc) tcp_close(tc); kfree(nf); kfree(f); return 0; }
        conv[nc].c = tc;
        tcp_peer_addr(tc, &conv[nc].raddr);
        conv[nc].rport = tcp_peer_port(tc);
        conv_dir(nc);
        c = nc;
        nf->kind = F_CTL;
    }
    if (k != F_CS) {
        if (c < 0 || !conv[c].used) { kfree(nf); kfree(f); return 0; }
        conv[c].refs++;
        nf->conv = c;
    }
    f->ops = &nf_ops; f->priv = nf; f->pos = 0; f->flags = flags;
    return f;
}

static void net_forget(fs_node *n) { kfree(n->aux); n->aux = 0; }

static const fs_srv netsrv = {
    "#I", net_fill, net_load, net_store, 0, 0, net_open, net_forget
};

ns_tree *devnet_tree(void) {
    if (g_tree) return g_tree;
    g_root = fs_new_child(0, "net", 1);
    if (!g_root) return 0;
    g_root->srv = &netsrv;
    leaf(g_root, "cs", 0, F_CS, 0);
    g_tcp = leaf(g_root, "tcp", 1, F_NONE, 0);
    leaf(g_tcp, "clone", 0, F_CLONE, 0);
    g_tree = ns_tree_new(g_root, "#I");
    return g_tree;
}
