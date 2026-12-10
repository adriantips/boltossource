// 9P2000 over TCP: mount another machine's files, or export ours.
// The client keeps a copy of what it has read so BoltOS's own tools work on
// a mount unchanged, and passes open/read/write straight through for vfs,
// which is what makes a remote /net or /dev usable.
#include <stdint.h>
#include "io.h"
#include "ns.h"
#include "vfs.h"
#include "net.h"
#include "netif.h"
#include "users.h"
#include "keyboard.h"
#include "kheap.h"
#include "pit.h"
#include "string.h"
#include "stdlib.h"
#include "kprintf.h"
#include "p9.h"
#include <stdio.h>

enum {
    Tversion = 100, Rversion, Tauth, Rauth, Tattach, Rattach, Terror, Rerror,
    Tflush, Rflush, Twalk, Rwalk, Topen, Ropen, Tcreate, Rcreate, Tread, Rread,
    Twrite, Rwrite, Tclunk, Rclunk, Tremove, Rremove, Tstat, Rstat, Twstat, Rwstat
};

#define MSIZE    (8192 + 24)
#define IOHDR    24
#define NOFID    0xFFFFFFFFu
#define NOTAG    0xFFFF
#define DMDIR    0x80000000u
#define OREAD    0
#define OWRITE   1
#define ORDWR    2
#define OTRUNC   0x10
#define QTDIR    0x80
#define MAXLOAD  (32u << 20)

static char g_err[96];
const char *p9_error(void) { return g_err; }

// --- little-endian packing ---------------------------------------------

typedef struct { uint8_t *b; uint32_t n, cap; int bad; } pk;

static void p8(pk *p, uint8_t v) { if (p->n + 1 > p->cap) { p->bad = 1; return; } p->b[p->n++] = v; }
static void p16(pk *p, uint16_t v) { p8(p, (uint8_t)v); p8(p, (uint8_t)(v >> 8)); }
static void p32(pk *p, uint32_t v) { p16(p, (uint16_t)v); p16(p, (uint16_t)(v >> 16)); }
static void p64(pk *p, uint64_t v) { p32(p, (uint32_t)v); p32(p, (uint32_t)(v >> 32)); }
static void pbytes(pk *p, const void *d, uint32_t n) {
    if (p->n + n > p->cap) { p->bad = 1; return; }
    memcpy(p->b + p->n, d, n); p->n += n;
}
static void pstr(pk *p, const char *s) { uint16_t n = (uint16_t)strlen(s); p16(p, n); pbytes(p, s, n); }

typedef struct { const uint8_t *b; uint32_t n, pos; int bad; } up;

static uint8_t  g8(up *u) { if (u->pos + 1 > u->n) { u->bad = 1; return 0; } return u->b[u->pos++]; }
static uint16_t g16(up *u) { uint16_t a = g8(u); return (uint16_t)(a | (g8(u) << 8)); }
static uint32_t g32(up *u) { uint32_t a = g16(u); return a | ((uint32_t)g16(u) << 16); }
static uint64_t g64(up *u) { uint64_t a = g32(u); return a | ((uint64_t)g32(u) << 32); }
static void gstr(up *u, char *out, uint32_t cap) {
    uint16_t n = g16(u);
    if (u->pos + n > u->n) { u->bad = 1; out[0] = 0; return; }
    uint32_t k = n < cap - 1 ? n : cap - 1;
    memcpy(out, u->b + u->pos, k); out[k] = 0;
    u->pos += n;
}

static void begin(pk *p, uint8_t *buf, uint32_t cap, uint8_t type, uint16_t tag) {
    p->b = buf; p->n = 0; p->cap = cap; p->bad = 0;
    p32(p, 0); p8(p, type); p16(p, tag);
}
static void finish(pk *p) { uint32_t n = p->n; p->b[0] = (uint8_t)n; p->b[1] = (uint8_t)(n >> 8); p->b[2] = (uint8_t)(n >> 16); p->b[3] = (uint8_t)(n >> 24); }

static int rx_all(struct tcp_conn *tc, uint8_t *b, uint32_t n, uint32_t timeout) {
    uint32_t got = 0;
    while (got < n) {
        int r = tcp_recv(tc, b + got, n - got, timeout);
        if (r <= 0) return -1;
        got += (uint32_t)r;
    }
    return 0;
}

// reads one whole message into buf; returns its size or -1
static int read_msg(struct tcp_conn *tc, uint8_t *buf, uint32_t cap, uint32_t timeout) {
    if (rx_all(tc, buf, 4, timeout)) return -1;
    uint32_t sz = buf[0] | (buf[1] << 8) | (buf[2] << 16) | ((uint32_t)buf[3] << 24);
    if (sz < 7 || sz > cap) return -1;
    if (rx_all(tc, buf + 4, sz - 4, 30000)) return -1;
    return (int)sz;
}

// --- client ------------------------------------------------------------

typedef struct p9conn {
    int      refs, dead;
    volatile int busy;
    struct tcp_conn *tc;
    uint32_t msize, next_fid;
    uint16_t tag;
    char     addr[64];
    uint8_t  tx[MSIZE], rx[MSIZE];
} p9conn;

typedef struct p9mnt {
    p9conn  *c;
    uint32_t rootfid;
} p9mnt;

typedef struct p9node {
    p9mnt   *m;
    char     path[FS_PATH_MAX];      // from the attach root, "" for the root itself
    uint64_t length;
    uint64_t fetched;
    int      loaded;
} p9node;

static const fs_srv p9srv;

static void lock(p9conn *c) { while (__sync_lock_test_and_set(&c->busy, 1)) hlt(); }
static void unlock(p9conn *c) { __sync_lock_release(&c->busy); }

static void conn_put(p9conn *c) {
    if (!c || --c->refs > 0) return;
    if (c->tc) tcp_close(c->tc);
    kfree(c);
}

// Sends c->tx, waits for the reply. Returns the reply as an unpacker.
static int rpc(p9conn *c, pk *t, uint8_t want, up *r) {
    if (c->dead) { strlcpy(g_err, "connection is gone", sizeof g_err); return -1; }
    if (t->bad) { strlcpy(g_err, "message too big", sizeof g_err); return -1; }
    finish(t);
    if (tcp_send(c->tc, t->b, t->n) < 0) { c->dead = 1; strlcpy(g_err, "send failed", sizeof g_err); return -1; }
    int n = read_msg(c->tc, c->rx, sizeof c->rx, 30000);
    if (n < 0) { c->dead = 1; strlcpy(g_err, "the server stopped answering", sizeof g_err); return -1; }
    r->b = c->rx; r->n = (uint32_t)n; r->pos = 4; r->bad = 0;
    uint8_t type = g8(r);
    g16(r);
    if (type == Rerror) { gstr(r, g_err, sizeof g_err); return -1; }
    if (type != want) { strlcpy(g_err, "unexpected reply", sizeof g_err); return -1; }
    return 0;
}

static uint16_t next_tag(p9conn *c) { if (++c->tag == NOTAG) c->tag = 1; return c->tag; }
static uint32_t new_fid(p9conn *c) { if (++c->next_fid >= NOFID - 1) c->next_fid = 16; return c->next_fid; }

static int clunk(p9conn *c, uint32_t fid) {
    pk t; up r;
    begin(&t, c->tx, c->msize, Tclunk, next_tag(c)); p32(&t, fid);
    return rpc(c, &t, Rclunk, &r);
}

// Walks from the mount's root to path; returns a fresh fid or NOFID.
static uint32_t walk_to(p9mnt *m, const char *path) {
    p9conn *c = m->c;
    char comp[16][FS_NAME_MAX];
    const char *p = path;
    uint32_t from = m->rootfid, fid = new_fid(c);
    int first = 1;
    for (;;) {
        int k = 0;
        while (*p && k < 16) {
            while (*p == '/') p++;
            if (!*p) break;
            const char *s = p;
            while (*p && *p != '/') p++;
            uint32_t len = (uint32_t)(p - s);
            if (len >= FS_NAME_MAX) return NOFID;
            memcpy(comp[k], s, len); comp[k][len] = 0;
            k++;
        }
        while (*p == '/') p++;
        if (!first && !k) break;
        pk t; up r;
        begin(&t, c->tx, c->msize, Twalk, next_tag(c));
        p32(&t, from); p32(&t, fid); p16(&t, (uint16_t)k);
        for (int i = 0; i < k; i++) pstr(&t, comp[i]);
        if (rpc(c, &t, Rwalk, &r) != 0) { if (!first) clunk(c, fid); return NOFID; }
        if (g16(&r) != k) {
            strlcpy(g_err, "file does not exist", sizeof g_err);
            if (!first) clunk(c, fid);
            return NOFID;
        }
        first = 0;
        from = fid;
        if (!*p) break;
    }
    return fid;
}

static int do_open(p9conn *c, uint32_t fid, uint8_t mode) {
    pk t; up r;
    begin(&t, c->tx, c->msize, Topen, next_tag(c)); p32(&t, fid); p8(&t, mode);
    return rpc(c, &t, Ropen, &r);
}

// -1 on error, else bytes read (0 at the end)
static int do_read(p9conn *c, uint32_t fid, uint64_t off, uint8_t *out, uint32_t want) {
    if (want > c->msize - IOHDR) want = c->msize - IOHDR;
    pk t; up r;
    begin(&t, c->tx, c->msize, Tread, next_tag(c)); p32(&t, fid); p64(&t, off); p32(&t, want);
    if (rpc(c, &t, Rread, &r) != 0) return -1;
    uint32_t n = g32(&r);
    if (r.bad || n > want || r.pos + n > r.n) return -1;
    memcpy(out, r.b + r.pos, n);
    return (int)n;
}

static int do_write(p9conn *c, uint32_t fid, uint64_t off, const uint8_t *d, uint32_t n) {
    if (n > c->msize - IOHDR) n = c->msize - IOHDR;
    pk t; up r;
    begin(&t, c->tx, c->msize, Twrite, next_tag(c)); p32(&t, fid); p64(&t, off); p32(&t, n);
    pbytes(&t, d, n);
    if (rpc(c, &t, Rwrite, &r) != 0) return -1;
    return (int)g32(&r);
}

static fs_node *raw_child(fs_node *dir, const char *name) {
    for (fs_node *c = dir->child; c; c = c->next) if (!strcmp(c->name, name)) return c;
    return 0;
}

static fs_node *add_node(fs_node *dir, const char *name, int is_dir, p9mnt *m, const char *path) {
    fs_node *n = fs_new_child(dir, name, is_dir);
    if (!n) return 0;
    n->srv = &p9srv;
    p9node *a = (p9node *)kmalloc(sizeof(p9node));
    if (!a) { fs_drop_node(n); return 0; }
    memset(a, 0, sizeof *a);
    a->m = m;
    strlcpy(a->path, path, sizeof a->path);
    n->aux = a;
    return n;
}

static void child_path(p9node *d, const char *name, char *out, uint32_t cap) {
    snprintf(out, cap, "%s/%s", d->path, name);
}

// Brings a directory's children in line with the server, at most once a second.
static int p9_fill(fs_node *dir) {
    p9node *a = (p9node *)dir->aux;
    if (!a || (a->fetched && pit_ticks() - a->fetched < 1000)) return 0;
    p9conn *c = a->m->c;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    if (fid == NOFID) { unlock(c); return -1; }
    if (do_open(c, fid, OREAD) != 0) { clunk(c, fid); unlock(c); return -1; }

    uint8_t *buf = (uint8_t *)kmalloc(MSIZE);
    if (!buf) { clunk(c, fid); unlock(c); return -1; }
    for (fs_node *k = dir->child; k; k = k->next) k->mtime |= 1ull << 63;     // unseen
    uint64_t off = 0;
    for (;;) {
        int n = do_read(c, fid, off, buf, MSIZE);
        if (n <= 0) break;
        off += (uint64_t)n;
        up u = { buf, (uint32_t)n, 0, 0 };
        while (u.pos + 2 <= u.n) {
            uint16_t sz = g16(&u);
            uint32_t end = u.pos + sz;
            if (end > u.n) break;
            g16(&u); g32(&u);
            uint8_t qt = g8(&u); g32(&u); g64(&u);
            uint32_t mode = g32(&u); g32(&u); g32(&u);
            uint64_t len = g64(&u);
            char name[FS_NAME_MAX * 2];
            gstr(&u, name, sizeof name);
            u.pos = end;
            if (u.bad || strlen(name) >= FS_NAME_MAX || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) continue;
            int isdir = (qt & QTDIR) || (mode & DMDIR);
            fs_node *k = raw_child(dir, name);
            if (k && k->is_dir != isdir) { fs_drop_node(k); k = 0; }
            if (!k) {
                char p[FS_PATH_MAX];
                child_path(a, name, p, sizeof p);
                k = add_node(dir, name, isdir, a->m, p);
                if (!k) continue;
            }
            k->mtime &= ~(1ull << 63);
            p9node *ka = (p9node *)k->aux;
            if (ka && ka->length != len) { ka->length = len; ka->loaded = 0; }
            if (!isdir && !ka->loaded) k->size = 0;
        }
    }
    kfree(buf);
    clunk(c, fid);
    unlock(c);
    for (fs_node *k = dir->child, *nx; k; k = nx) {
        nx = k->next;
        if (k->mtime >> 63) fs_drop_node(k);
    }
    a->fetched = pit_ticks();
    return 0;
}

static void set_data(fs_node *n, uint8_t *d, uint32_t len) {
    if (n->data) kfree(n->data);
    n->data = d; n->size = len; n->cap = len;
}

// Copies a file's contents in. Length 0 means a device or an empty file:
// either way there's nothing to read, and reading a device could block.
static int p9_load(fs_node *n) {
    p9node *a = (p9node *)n->aux;
    if (!a) return -1;
    if (a->loaded && pit_ticks() - a->fetched < 500) return 0;
    if (!a->length) { set_data(n, 0, 0); a->loaded = 1; a->fetched = pit_ticks(); return 0; }
    if (a->length > MAXLOAD) { strlcpy(g_err, "file too big to copy in", sizeof g_err); return -1; }
    p9conn *c = a->m->c;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    if (fid == NOFID) { unlock(c); return -1; }
    if (do_open(c, fid, OREAD) != 0) { clunk(c, fid); unlock(c); return -1; }
    uint32_t cap = (uint32_t)a->length + 1, len = 0;
    uint8_t *d = (uint8_t *)kmalloc(cap);
    int ok = d != 0;
    while (ok) {
        if (len == cap) {
            if (cap >= MAXLOAD) break;
            uint8_t *nd = (uint8_t *)kmalloc(cap * 2);
            if (!nd) { ok = 0; break; }
            memcpy(nd, d, len); kfree(d); d = nd; cap *= 2;
        }
        int r = do_read(c, fid, len, d + len, cap - len);
        if (r < 0) ok = 0;
        if (r <= 0) break;
        len += (uint32_t)r;
    }
    clunk(c, fid);
    unlock(c);
    if (!ok) { kfree(d); return -1; }
    set_data(n, d, len);
    a->loaded = 1;
    a->length = len;
    a->fetched = pit_ticks();
    return 0;
}

static int p9_store(fs_node *n) {
    p9node *a = (p9node *)n->aux;
    if (!a) return -1;
    p9conn *c = a->m->c;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    int rc = -1;
    if (fid != NOFID) {
        if (do_open(c, fid, OWRITE | OTRUNC) == 0) {
            uint32_t off = 0;
            rc = 0;
            while (off < n->size) {
                int w = do_write(c, fid, off, n->data + off, n->size - off);
                if (w <= 0) { rc = -1; break; }
                off += (uint32_t)w;
            }
        }
        clunk(c, fid);
    }
    unlock(c);
    if (rc == 0) { a->length = n->size; a->loaded = 1; a->fetched = pit_ticks(); }
    return rc;
}

static fs_node *p9_create(fs_node *dir, const char *name, int is_dir) {
    p9node *a = (p9node *)dir->aux;
    if (!a) return 0;
    p9conn *c = a->m->c;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    int ok = 0;
    if (fid != NOFID) {
        pk t; up r;
        begin(&t, c->tx, c->msize, Tcreate, next_tag(c));
        p32(&t, fid); pstr(&t, name); p32(&t, is_dir ? (DMDIR | 0775) : 0664); p8(&t, is_dir ? OREAD : OWRITE);
        ok = rpc(c, &t, Rcreate, &r) == 0;
        clunk(c, fid);
    }
    unlock(c);
    if (!ok) return 0;
    char p[FS_PATH_MAX];
    child_path(a, name, p, sizeof p);
    fs_node *n = add_node(dir, name, is_dir, a->m, p);
    if (n && !is_dir) ((p9node *)n->aux)->loaded = 1;
    return n;
}

static int p9_remove(fs_node *n) {
    p9node *a = (p9node *)n->aux;
    if (!a || !a->path[0]) return -1;
    p9conn *c = a->m->c;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    int rc = -1;
    if (fid != NOFID) {
        pk t; up r;
        begin(&t, c->tx, c->msize, Tremove, next_tag(c)); p32(&t, fid);
        rc = rpc(c, &t, Rremove, &r);
    }
    unlock(c);
    return rc;
}

// open/read/write go straight to the server: devices on the far side work
typedef struct { p9mnt *m; uint32_t fid; } p9file;

static int64_t pf_read(file *f, void *buf, uint64_t len) {
    p9file *pf = (p9file *)f->priv;
    p9conn *c = pf->m->c;
    lock(c);
    int r = do_read(c, pf->fid, f->pos, (uint8_t *)buf, len > 0x7fffffff ? 0x7fffffff : (uint32_t)len);
    unlock(c);
    if (r > 0) f->pos += (uint64_t)r;
    return r;
}

static int64_t pf_write(file *f, const void *buf, uint64_t len) {
    p9file *pf = (p9file *)f->priv;
    p9conn *c = pf->m->c;
    uint64_t done = 0;
    lock(c);
    while (done < len) {
        int w = do_write(c, pf->fid, f->pos, (const uint8_t *)buf + done, (uint32_t)(len - done));
        if (w <= 0) break;
        done += (uint64_t)w; f->pos += (uint64_t)w;
    }
    unlock(c);
    return done ? (int64_t)done : -1;
}

static int64_t pf_seek(file *f, int64_t off, int whence) {
    if (whence == SEEK_END || off < 0) return -1;
    f->pos = whence == SEEK_CUR ? f->pos + (uint64_t)off : (uint64_t)off;
    return (int64_t)f->pos;
}

static void pf_close(file *f) {
    p9file *pf = (p9file *)f->priv;
    lock(pf->m->c);
    clunk(pf->m->c, pf->fid);
    unlock(pf->m->c);
    kfree(pf);
}

static const file_ops pf_ops = { pf_read, pf_write, pf_seek, pf_close };

static file *p9_open(fs_node *n, int flags) {
    p9node *a = (p9node *)n->aux;
    if (!a || n->is_dir) return 0;
    p9conn *c = a->m->c;
    uint8_t mode = (flags & O_RDWR) ? ORDWR : (flags & O_WRONLY) ? OWRITE : OREAD;
    if (flags & O_TRUNC) mode |= OTRUNC;
    lock(c);
    uint32_t fid = walk_to(a->m, a->path);
    if (fid == NOFID) { unlock(c); return 0; }
    if (do_open(c, fid, mode) != 0) { clunk(c, fid); unlock(c); return 0; }
    unlock(c);
    p9file *pf = (p9file *)kmalloc(sizeof(p9file));
    file *f = (file *)kmalloc(sizeof(file));
    if (!pf || !f) { kfree(pf); kfree(f); return 0; }
    pf->m = a->m; pf->fid = fid;
    f->ops = &pf_ops; f->priv = pf; f->pos = 0; f->flags = flags;
    if (flags & O_APPEND) f->pos = a->length;
    a->loaded = 0;
    return f;
}

static void p9_forget(fs_node *n) { kfree(n->aux); n->aux = 0; }

static const fs_srv p9srv = { "9p", p9_fill, p9_load, p9_store, p9_create, p9_remove, p9_open, p9_forget };

static p9conn *dial(const char *addr) {
    char host[64], buf[96];
    strlcpy(buf, addr, sizeof buf);
    char *p = buf;
    if (!strncmp(p, "tcp!", 4)) p += 4;
    uint16_t port = 564;
    char *bang = strchr(p, '!');
    if (bang) { *bang = 0; int v = atoi(bang + 1); if (v > 0 && v < 65536) port = (uint16_t)v; }
    strlcpy(host, p, sizeof host);
    netaddr a;
    if (!dns_resolve_addr(host, &a, 4000)) { snprintf(g_err, sizeof g_err, "can't find %s", host); return 0; }
    struct tcp_conn *tc = tcp_connect_addr(&a, port, 5000);
    if (!tc) { snprintf(g_err, sizeof g_err, "%s port %u refused", host, port); return 0; }
    p9conn *c = (p9conn *)kmalloc(sizeof(p9conn));
    if (!c) { tcp_close(tc); strlcpy(g_err, "out of memory", sizeof g_err); return 0; }
    memset(c, 0, sizeof *c);
    c->refs = 1; c->tc = tc; c->msize = MSIZE; c->next_fid = 16;
    snprintf(c->addr, sizeof c->addr, "tcp!%s!%u", host, port);

    pk t; up r;
    begin(&t, c->tx, sizeof c->tx, Tversion, NOTAG);
    p32(&t, MSIZE); pstr(&t, "9P2000");
    if (rpc(c, &t, Rversion, &r) != 0) { conn_put(c); return 0; }
    uint32_t ms = g32(&r);
    char ver[16]; gstr(&r, ver, sizeof ver);
    if (strncmp(ver, "9P2000", 6)) { strlcpy(g_err, "server doesn't speak 9P2000", sizeof g_err); conn_put(c); return 0; }
    if (ms < c->msize) c->msize = ms;
    if (c->msize < 256) { strlcpy(g_err, "msize too small", sizeof g_err); conn_put(c); return 0; }
    return c;
}

static void tree_release(ns_tree *t) {
    p9mnt *m = (p9mnt *)t->priv;
    fs_drop_node(t->root);
    if (m) {
        lock(m->c); clunk(m->c, m->rootfid); unlock(m->c);
        conn_put(m->c);
        kfree(m);
    }
}

static ns_tree *attach(p9conn *c, const char *aname, const char *src) {
    p9mnt *m = (p9mnt *)kmalloc(sizeof(p9mnt));
    if (!m) return 0;
    m->c = c; m->rootfid = new_fid(c);
    const char *me = users_current();
    pk t; up r;
    lock(c);
    begin(&t, c->tx, c->msize, Tattach, next_tag(c));
    p32(&t, m->rootfid); p32(&t, NOFID); pstr(&t, me && me[0] ? me : "none"); pstr(&t, aname ? aname : "");
    int rc = rpc(c, &t, Rattach, &r);
    unlock(c);
    if (rc != 0) { kfree(m); return 0; }
    c->refs++;
    fs_node *root = fs_new_child(0, "9p", 1);
    if (!root) { conn_put(c); kfree(m); return 0; }
    root->srv = &p9srv;
    p9node *a = (p9node *)kmalloc(sizeof(p9node));
    if (a) { memset(a, 0, sizeof *a); a->m = m; }
    root->aux = a;
    ns_tree *tr = ns_tree_new(root, src);
    if (!tr) { fs_drop_node(root); conn_put(c); kfree(m); return 0; }
    tr->priv = m;
    tr->release = tree_release;
    return tr;
}

// --- /srv: connections posted by name -----------------------------------

static ns_tree *g_srvtree;
static const fs_srv srvsrv;

static int srv_load(fs_node *n) {
    p9conn *c = (p9conn *)n->aux;
    char t[80];
    snprintf(t, sizeof t, "%s%s\n", c ? c->addr : "?", c && c->dead ? " (gone)" : "");
    uint8_t *d = (uint8_t *)kmalloc(strlen(t));
    if (!d) return -1;
    memcpy(d, t, strlen(t));
    set_data(n, d, (uint32_t)strlen(t));
    return 0;
}
static int srv_remove(fs_node *n) { conn_put((p9conn *)n->aux); n->aux = 0; return 0; }
static const fs_srv srvsrv = { "#s", 0, srv_load, 0, 0, srv_remove, 0, 0 };

ns_tree *devsrv_tree(void) {
    if (g_srvtree) return g_srvtree;
    fs_node *r = fs_new_child(0, "srv", 1);
    if (!r) return 0;
    r->srv = &srvsrv;
    g_srvtree = ns_tree_new(r, "#s");
    return g_srvtree;
}

int p9_post(const char *addr, const char *name) {
    if (!devsrv_tree()) return -1;
    fs_node *root = g_srvtree->root;
    if (!name[0] || strchr(name, '/') || strlen(name) >= FS_NAME_MAX) { strlcpy(g_err, "bad name", sizeof g_err); return -1; }
    if (raw_child(root, name)) { strlcpy(g_err, "that name is taken", sizeof g_err); return -1; }
    p9conn *c = dial(addr);
    if (!c) return -1;
    fs_node *n = fs_new_child(root, name, 0);
    if (!n) { conn_put(c); return -1; }
    n->aux = c;
    return 0;
}

ns_tree *p9_mount(const char *src, const char *aname) {
    p9conn *c = 0;
    if (!strncmp(src, "/srv/", 5) || !strncmp(src, "#s/", 3)) {
        const char *name = strrchr(src, '/') + 1;
        fs_node *n = devsrv_tree() ? raw_child(g_srvtree->root, name) : 0;
        if (!n || !n->aux) { strlcpy(g_err, "nothing posted by that name", sizeof g_err); return 0; }
        c = (p9conn *)n->aux;
        c->refs++;
    } else {
        c = dial(src);
        if (!c) return 0;
    }
    ns_tree *t = attach(c, aname, c->addr);
    conn_put(c);
    return t;
}

// --- server ------------------------------------------------------------

#define SFIDS 64

typedef struct {
    int      used, is_dir;
    uint32_t fid;
    char     path[FS_PATH_MAX];
    file    *f;
    uint8_t *dir; uint32_t dirlen;
} sfid;

typedef struct {
    struct tcp_conn *tc;
    uint32_t msize;
    char     root[FS_PATH_MAX];
    int      readonly;
    sfid     fids[SFIDS];
    uint8_t  in[MSIZE], out[MSIZE];
} p9srvconn;

static sfid *fid_get(p9srvconn *s, uint32_t fid) {
    for (int i = 0; i < SFIDS; i++) if (s->fids[i].used && s->fids[i].fid == fid) return &s->fids[i];
    return 0;
}
static sfid *fid_new(p9srvconn *s, uint32_t fid) {
    if (fid_get(s, fid)) return 0;
    for (int i = 0; i < SFIDS; i++)
        if (!s->fids[i].used) { memset(&s->fids[i], 0, sizeof(sfid)); s->fids[i].used = 1; s->fids[i].fid = fid; return &s->fids[i]; }
    return 0;
}
static void fid_free(sfid *f) {
    if (f->f) vfs_close(f->f);
    kfree(f->dir);
    memset(f, 0, sizeof *f);
}

static void qid_of(pk *p, fs_node *n) {
    p8(p, n->is_dir ? QTDIR : 0);
    p32(p, 0);
    p64(p, (uint64_t)(uintptr_t)n);
}

static void stat_of(pk *p, fs_node *n, const char *name) {
    uint32_t at = p->n;
    p16(p, 0);
    p16(p, 0); p32(p, 0);
    qid_of(p, n);
    uint32_t perm = n->mode ? n->mode : (n->is_dir ? 0775 : 0664);
    p32(p, (n->is_dir ? DMDIR : 0) | perm);
    uint32_t t = (uint32_t)(n->mtime / 1000);
    p32(p, t); p32(p, t);
    p64(p, n->is_dir ? 0 : n->size);
    pstr(p, name);
    const user_t *u = users_find_uid(n->uid);
    pstr(p, u ? u->name : "bolt"); pstr(p, u ? u->name : "bolt"); pstr(p, u ? u->name : "bolt");
    if (p->bad) return;
    uint16_t sz = (uint16_t)(p->n - at - 2);
    p->b[at] = (uint8_t)sz; p->b[at + 1] = (uint8_t)(sz >> 8);
}

static fs_node *node_at(const char *path) {
    fs_node *n = fs_lookup(path);
    return n;
}

static void reply_err(p9srvconn *s, uint16_t tag, const char *msg) {
    pk p; begin(&p, s->out, s->msize, Rerror, tag); pstr(&p, msg); finish(&p);
    tcp_send(s->tc, p.b, p.n);
}

static int inside(p9srvconn *s, const char *path) {
    uint32_t L = (uint32_t)strlen(s->root);
    if (!strcmp(s->root, "/")) return 1;
    return !strncmp(path, s->root, L) && (path[L] == 0 || path[L] == '/');
}

static int build_dir(sfid *f) {
    fs_node *mem[NS_UNION];
    int nm = ns_members(f->path, mem, NS_UNION);
    uint32_t cap = 4096;
    uint8_t *b = (uint8_t *)kmalloc(cap);
    if (!b) return -1;
    pk p = { b, 0, cap, 0 };
    for (int i = 0; i < nm; i++) {
        if (mem[i]->srv && mem[i]->srv->fill) mem[i]->srv->fill(mem[i]);
        for (fs_node *c = mem[i]->child; c; c = c->next) {
            int dup = 0;
            for (int j = 0; j < i && !dup; j++) dup = raw_child(mem[j], c->name) != 0;
            if (dup) continue;
            if (p.cap - p.n < 512) {
                uint8_t *nb = (uint8_t *)kmalloc(p.cap * 2);
                if (!nb) break;
                memcpy(nb, p.b, p.n); kfree(p.b); p.b = nb; p.cap *= 2;
            }
            stat_of(&p, c, c->name);
        }
    }
    f->dir = p.b; f->dirlen = p.n;
    return 0;
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s && s[1] ? s + 1 : "/";
}

// One message in, one reply out.
static void serve_msg(p9srvconn *s, uint32_t len) {
    up u = { s->in, len, 4, 0 };
    uint8_t type = g8(&u);
    uint16_t tag = g16(&u);
    pk p;
    switch (type) {
    case Tversion: {
        uint32_t ms = g32(&u);
        char ver[32]; gstr(&u, ver, sizeof ver);
        for (int i = 0; i < SFIDS; i++) if (s->fids[i].used) fid_free(&s->fids[i]);
        s->msize = ms < MSIZE ? ms : MSIZE;
        begin(&p, s->out, sizeof s->out, Rversion, tag);
        p32(&p, s->msize); pstr(&p, strncmp(ver, "9P2000", 6) ? "unknown" : "9P2000");
        break;
    }
    case Tauth: reply_err(s, tag, "no authentication required"); return;
    case Tattach: {
        uint32_t fid = g32(&u); g32(&u);
        char uname[32], aname[FS_PATH_MAX];
        gstr(&u, uname, sizeof uname); gstr(&u, aname, sizeof aname);
        char path[FS_PATH_MAX];
        if (aname[0]) snprintf(path, sizeof path, "%s/%s", s->root, aname); else strlcpy(path, s->root, sizeof path);
        char clean[FS_PATH_MAX];
        if (fs_cleanpath(path, clean, sizeof clean) || !inside(s, clean)) { reply_err(s, tag, "bad attach name"); return; }
        fs_node *n = node_at(clean);
        sfid *f = n ? fid_new(s, fid) : 0;
        if (!f) { reply_err(s, tag, n ? "fid in use" : "no such directory"); return; }
        strlcpy(f->path, clean, sizeof f->path);
        f->is_dir = n->is_dir;
        begin(&p, s->out, s->msize, Rattach, tag); qid_of(&p, n);
        break;
    }
    case Twalk: {
        uint32_t fid = g32(&u), nfid = g32(&u);
        uint16_t nw = g16(&u);
        sfid *f = fid_get(s, fid);
        if (!f || f->f || nw > 16) { reply_err(s, tag, f ? "can't walk an open fid" : "unknown fid"); return; }
        char path[FS_PATH_MAX];
        strlcpy(path, f->path, sizeof path);
        begin(&p, s->out, s->msize, Rwalk, tag);
        uint32_t cnt_at = p.n; p16(&p, 0);
        int k = 0;
        fs_node *n = node_at(path);
        for (; k < nw; k++) {
            char name[FS_NAME_MAX * 2], np[FS_PATH_MAX * 2], clean[FS_PATH_MAX];
            gstr(&u, name, sizeof name);
            snprintf(np, sizeof np, "%s/%s", path, name);
            if (fs_cleanpath(np, clean, sizeof clean)) break;
            if (!inside(s, clean)) strlcpy(clean, s->root, sizeof clean);   // .. stops at the root
            fs_node *m = node_at(clean);
            if (!m) break;
            qid_of(&p, m);
            strlcpy(path, clean, sizeof path);
            n = m;
        }
        if (k < nw && k == 0) { reply_err(s, tag, "file does not exist"); return; }
        if (k == nw) {
            sfid *nf = nfid == fid ? f : fid_new(s, nfid);
            if (!nf) { reply_err(s, tag, "fid in use"); return; }
            strlcpy(nf->path, path, sizeof nf->path);
            nf->is_dir = n ? n->is_dir : 0;
        }
        p.b[cnt_at] = (uint8_t)k; p.b[cnt_at + 1] = 0;
        break;
    }
    case Topen: case Tcreate: {
        uint32_t fid = g32(&u);
        sfid *f = fid_get(s, fid);
        if (!f || f->f || f->dir) { reply_err(s, tag, "bad fid"); return; }
        uint8_t mode;
        if (type == Tcreate) {
            char name[FS_NAME_MAX * 2]; gstr(&u, name, sizeof name);
            uint32_t perm = g32(&u); mode = g8(&u);
            if (s->readonly) { reply_err(s, tag, "read-only export"); return; }
            char np[FS_PATH_MAX * 2];
            snprintf(np, sizeof np, "%s/%s", f->path, name);
            if (strlen(np) >= FS_PATH_MAX || strchr(name, '/') || !fs_create(np, (perm & DMDIR) != 0)) {
                reply_err(s, tag, "create failed"); return;
            }
            strlcpy(f->path, np, sizeof f->path);
            f->is_dir = (perm & DMDIR) != 0;
        } else mode = g8(&u);
        fs_node *n = node_at(f->path);
        if (!n) { reply_err(s, tag, "file does not exist"); return; }
        int acc = mode & 3;
        if (s->readonly && (acc != OREAD || (mode & OTRUNC))) { reply_err(s, tag, "read-only export"); return; }
        if (n->is_dir) {
            if (acc != OREAD || build_dir(f)) { reply_err(s, tag, "can't open a directory that way"); return; }
        } else {
            int fl = acc == OWRITE ? O_WRONLY : acc == ORDWR ? O_RDWR : O_RDONLY;
            if (mode & OTRUNC) fl |= O_TRUNC;
            f->f = vfs_open(f->path, fl);
            if (!f->f) { reply_err(s, tag, "permission denied"); return; }
        }
        begin(&p, s->out, s->msize, type == Topen ? Ropen : Rcreate, tag);
        qid_of(&p, n); p32(&p, 0);
        break;
    }
    case Tread: {
        uint32_t fid = g32(&u); uint64_t off = g64(&u); uint32_t cnt = g32(&u);
        sfid *f = fid_get(s, fid);
        if (!f || (!f->f && !f->dir)) { reply_err(s, tag, "fid not open"); return; }
        if (cnt > s->msize - IOHDR) cnt = s->msize - IOHDR;
        begin(&p, s->out, s->msize, Rread, tag);
        uint32_t cnt_at = p.n; p32(&p, 0);
        uint32_t got = 0;
        if (f->dir) {
            // whole entries only, starting where the last read stopped
            uint32_t o = (uint32_t)off;
            while (o + 2 <= f->dirlen) {
                uint32_t e = 2 + (f->dir[o] | (f->dir[o + 1] << 8));
                if (got + e > cnt) break;
                pbytes(&p, f->dir + o, e);
                o += e; got += e;
            }
        } else {
            vfs_lseek(f->f, (int64_t)off, SEEK_SET);
            int64_t r = vfs_read(f->f, p.b + p.n, cnt);
            if (r < 0) { reply_err(s, tag, "read error"); return; }
            got = (uint32_t)r; p.n += got;
        }
        p.b[cnt_at] = (uint8_t)got; p.b[cnt_at + 1] = (uint8_t)(got >> 8);
        p.b[cnt_at + 2] = (uint8_t)(got >> 16); p.b[cnt_at + 3] = (uint8_t)(got >> 24);
        break;
    }
    case Twrite: {
        uint32_t fid = g32(&u); uint64_t off = g64(&u); uint32_t cnt = g32(&u);
        sfid *f = fid_get(s, fid);
        if (!f || !f->f || u.pos + cnt > u.n) { reply_err(s, tag, "fid not open for writing"); return; }
        vfs_lseek(f->f, (int64_t)off, SEEK_SET);
        int64_t w = vfs_write(f->f, u.b + u.pos, cnt);
        if (w < 0) { reply_err(s, tag, "write error"); return; }
        begin(&p, s->out, s->msize, Rwrite, tag); p32(&p, (uint32_t)w);
        break;
    }
    case Tclunk: case Tremove: {
        uint32_t fid = g32(&u);
        sfid *f = fid_get(s, fid);
        if (!f) { reply_err(s, tag, "unknown fid"); return; }
        int bad = 0;
        if (type == Tremove) {
            if (f->f) { vfs_close(f->f); f->f = 0; }
            bad = s->readonly || !strcmp(f->path, s->root) || fs_remove(f->path) != 0;
        }
        fid_free(f);
        if (bad) { reply_err(s, tag, "remove failed"); return; }
        begin(&p, s->out, s->msize, type == Tclunk ? Rclunk : Rremove, tag);
        break;
    }
    case Tstat: {
        uint32_t fid = g32(&u);
        sfid *f = fid_get(s, fid);
        fs_node *n = f ? node_at(f->path) : 0;
        if (!n) { reply_err(s, tag, "file does not exist"); return; }
        begin(&p, s->out, s->msize, Rstat, tag);
        uint32_t at = p.n; p16(&p, 0);
        stat_of(&p, n, base_name(f->path));
        uint16_t sz = (uint16_t)(p.n - at - 2);
        p.b[at] = (uint8_t)sz; p.b[at + 1] = (uint8_t)(sz >> 8);
        break;
    }
    case Twstat: {
        uint32_t fid = g32(&u);
        sfid *f = fid_get(s, fid);
        fs_node *n = f ? node_at(f->path) : 0;
        if (!n || s->readonly) { reply_err(s, tag, n ? "read-only export" : "unknown fid"); return; }
        g16(&u); g16(&u); g16(&u); g32(&u); g8(&u); g32(&u); g64(&u);
        g32(&u); g32(&u); g32(&u);
        uint64_t length = g64(&u);
        char name[FS_NAME_MAX * 2]; gstr(&u, name, sizeof name);
        if (length == 0 && !n->is_dir) fs_write(n, "", 0);
        if (name[0] && strcmp(name, n->name) && n->parent) {
            if (fs_move(n, n->parent, name) != 0) { reply_err(s, tag, "rename failed"); return; }
            char *sl = strrchr(f->path, '/');
            if (sl) { *sl = 0; char np[FS_PATH_MAX * 2]; snprintf(np, sizeof np, "%s/%s", f->path, name); strlcpy(f->path, np, sizeof f->path); }
        }
        begin(&p, s->out, s->msize, Rwstat, tag);
        break;
    }
    case Tflush: begin(&p, s->out, s->msize, Rflush, tag); break;
    default: reply_err(s, tag, "not supported"); return;
    }
    if (p.bad) { reply_err(s, tag, "reply too big"); return; }
    finish(&p);
    tcp_send(s->tc, p.b, p.n);
}

int p9_serve(uint16_t port, const char *root, int readonly) {
    if (!netif_default()) { kprintf("exportfs: no network interface is up\n"); return -1; }
    char clean[FS_PATH_MAX];
    if (fs_cleanpath(root, clean, sizeof clean) || !fs_lookup(clean) || !fs_lookup(clean)->is_dir) {
        kprintf("exportfs: %s is not a directory\n", root); return -1;
    }
    if (tcp_listen(port) != 0) { kprintf("exportfs: can't listen on port %u\n", port); return -1; }
    kprintf("exportfs: serving %s%s on 9P port %u, no authentication (any key stops)\n",
            clean, readonly ? " read-only" : "", port);
    p9srvconn *s = (p9srvconn *)kmalloc(sizeof(p9srvconn));
    if (!s) { tcp_unlisten(port); return -1; }
    int served = 0;
    for (;;) {
        if (kbd_trygetc() >= 0) break;
        struct tcp_conn *tc = tcp_accept(port, 250);
        if (!tc) continue;
        memset(s, 0, sizeof *s);
        s->tc = tc; s->msize = MSIZE; s->readonly = readonly;
        strlcpy(s->root, clean, sizeof s->root);
        netaddr peer; char who[NETADDR_STRLEN];
        tcp_peer_addr(tc, &peer); netaddr_format(&peer, who);
        kprintf("exportfs: %s attached\n", who);
        for (;;) {
            int n = read_msg(tc, s->in, sizeof s->in, 250);
            if (n < 0) {
                if (!tcp_is_open(tc)) break;
                if (kbd_trygetc() >= 0) goto done;
                continue;
            }
            serve_msg(s, (uint32_t)n);
        }
        for (int i = 0; i < SFIDS; i++) if (s->fids[i].used) fid_free(&s->fids[i]);
        tcp_close(tc);
        kprintf("exportfs: %s left\n", who);
        served++;
    }
done:
    for (int i = 0; i < SFIDS; i++) if (s->fids[i].used) fid_free(&s->fids[i]);
    if (s->tc && tcp_is_open(s->tc)) tcp_close(s->tc);
    kfree(s);
    tcp_unlisten(port);
    kprintf("exportfs: stopped after %d client%s\n", served, served == 1 ? "" : "s");
    return 0;
}
