// The socket calls, and AF_UNIX underneath half of the desktop.
#include "sock.h"

struct skb { struct skb *next; u32 len, off; struct file **fd; int nfd, pid; u32 uid, gid; struct usock *from; char fname[110]; int fnl; u8 d[]; };
struct usock {
    struct sock s; int ref; struct usock *peer, *next; struct skb *h, *t; u64 qlen; struct waitq rq, wq;
    int listening, backlog, connected, shut, reset, bound_abs; char addr[110]; int alen; struct inode *node;
    struct usock *pend, *pnext; int npend; int pid, net; u32 uid, gid, ppid; struct usock *dst;
};
static struct usock *abslist;
#define SNDMAX (256u << 10)

static struct usock *US(struct file *f) { return f->priv; }
static struct usock *u_new(int type) { struct usock *u = kzalloc(sizeof *u); extern const struct sockops unix_ops; u->s.op = &unix_ops; u->s.dom = 1; u->s.type = type; u->ref = 1; u->pid = cur->p->pid; u->net = cur->p->net; u->uid = cur->p->euid; u->gid = cur->p->egid; return u; }
static void skb_free(struct skb *k) { for (int i = 0; i < k->nfd; i++) if (k->fd[i]) file_put(k->fd[i]); kfree(k->fd); kfree(k); }
static void u_put(struct usock *u) { if (--u->ref) return; while (u->h) { struct skb *k = u->h; u->h = k->next; skb_free(k); } kfree(u); }
struct file *sock_file(struct sock *s) { struct file *f = anon_file("socket:", &sock_fops, s, O_RDWR); f->i->mode = S_IFSOCK | 0777; return f; }

static long u_find(u8 *a, int n, int type, struct usock **out) {
    if (n < 3 || *(u16 *)a != 1) return -EINVAL;
    if (!a[2]) {
        for (struct usock *u = abslist; u; u = u->next) if (u->net == cur->p->net && u->alen == n && !memcmp(u->addr, a, (u64)n)) { if (u->s.type != type) return -EPROTOTYPE; *out = u; return 0; }
        return -ECONNREFUSED;
    }
    char p[109]; int l = MIN(n - 2, 108); memcpy(p, a + 2, (u64)l); p[l] = 0;
    struct dentry *d = path_walk(0, p, 0, 0); if (IS_ERR(d)) return PTR_ERR(d);
    long r = -ECONNREFUSED; if (d->i->sock) { *out = d->i->sock; r = (*out)->s.type == type ? 0 : -EPROTOTYPE; if (may(d->i, 2)) r = -EACCES; }
    d_put(d); return r;
}
static long u_bind(struct file *f, u8 *a, int n) {
    struct usock *u = US(f); static u32 autob = 1;
    if (u->alen) return -EINVAL;
    if (n == 2) { u->addr[0] = 1; u->addr[1] = 0; u->addr[2] = 0; snprintf(u->addr + 3, 8, "%05x", autob++); u->alen = 8; u->bound_abs = 1; u->next = abslist; abslist = u; return 0; }
    if (n < 3 || n > 110) return -EINVAL;
    if (!a[2]) { struct usock *x; if (!u_find(a, n, u->s.type, &x)) return -EADDRINUSE; u->bound_abs = 1; u->next = abslist; abslist = u; }
    else {
        char p[109]; int l = MIN(n - 2, 108); memcpy(p, a + 2, (u64)l); p[l] = 0;
        long r = vfs_mknod(0, p, S_IFSOCK | (0777 & ~cur->p->umask), 0, 0); if (r) return r == -EEXIST ? -EADDRINUSE : r;
        struct dentry *d = path_walk(0, p, LK_NOFOLLOW, 0); if (IS_ERR(d)) return PTR_ERR(d);
        d->i->sock = u; u->node = d->i; inode_get(d->i); d_put(d);
    }
    memcpy(u->addr, a, (u64)n); u->alen = n; return 0;
}
static void join(struct usock *a, struct usock *b) { a->peer = b; b->peer = a; a->connected = b->connected = 1; }
static long u_connect(struct file *f, u8 *a, int n) {
    struct usock *u = US(f), *l; long r;
    if (u->s.type == 2) { if (*(u16 *)a == 0) { if (u->dst) { u_put(u->dst); u->dst = 0; } return 0; } if ((r = u_find(a, n, 2, &l))) return r; if (u->dst) u_put(u->dst); u->dst = l; l->ref++; return 0; }
    if (u->connected) return -EISCONN;
    if ((r = u_find(a, n, u->s.type, &l))) return r;
    if (!l->listening) return -ECONNREFUSED;
    while (l->npend > l->backlog) { if (f->flags & O_NONBLOCK) return -EAGAIN; l->ref++; int q = sleep_on(&l->wq, FOREVER); int gone = !l->listening; u_put(l); if (q) return q; if (gone) return -ECONNREFUSED; }
    struct usock *s = u_new(u->s.type);
    memcpy(s->addr, l->addr, 110); s->alen = l->alen; s->pid = l->pid; s->uid = l->uid; s->gid = l->gid;
    u->pid = cur->p->pid; u->uid = cur->p->euid; u->gid = cur->p->egid;
    s->s.passcred = l->s.passcred;
    join(u, s);
    struct usock **q = &l->pend; while (*q) q = &(*q)->pnext;
    *q = s; l->npend++;
    wq_wake(&l->rq, POLLIN); return 0;
}
static long u_listen(struct file *f, int n) { struct usock *u = US(f); if (u->s.type == 2) return -EOPNOTSUPP; if (!u->alen) return -EINVAL; u->listening = 1; u->backlog = n < 1 ? 1 : n > 4096 ? 4096 : n; u->pid = cur->p->pid; u->uid = cur->p->euid; u->gid = cur->p->egid; return 0; }
static long u_accept(struct file *f, struct file **out) {
    struct usock *u = US(f); if (!u->listening) return -EINVAL;
    while (!u->pend) { if (u->shut & 1) return -EINVAL; if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&u->rq, FOREVER); if (r) return r; }
    struct usock *s = u->pend; u->pend = s->pnext; u->npend--; s->pnext = 0; wq_wake(&u->wq, POLLOUT);
    *out = sock_file(&s->s); return 0;
}
static long u_send(struct file *f, struct msg *m) {
    struct usock *u = US(f), *to = u->peer; long done = 0, r;
    int dg = u->s.type == 2;
    if (dg) { to = u->dst ? u->dst : u->peer; if (m->nlen) { if ((r = u_find(m->name, m->nlen, 2, &to))) return r; } if (!to) return u->reset ? -ECONNREFUSED : -ENOTCONN; if (to->reset) return -ECONNREFUSED; }
    else if (!u->connected) return -ENOTCONN;
    if (dg && m->u.left > SNDMAX) return -EMSGSIZE;
    int first = 1;
    while (first || m->u.left) {
        if (!dg) to = u->peer;
        if (!to || (u->shut & 2) || (to->shut & 1)) { if (done) return done; if (!(m->flags & 0x4000)) sig_send_task(cur, SIGPIPE, 0); return -EPIPE; }
        if (!first && !m->u.left) break;
        if (to->qlen >= SNDMAX || (u->s.type != 1 && to->qlen && to->qlen + m->u.left > SNDMAX * 2)) {
            if ((f->flags & O_NONBLOCK) || (m->flags & 0x40)) return done ? done : -EAGAIN;
            to->ref++; int q = sleep_on(&to->wq, FOREVER); u_put(to); if (q) return done ? done : q; continue;
        }
        u32 n = u->s.type == 1 ? (u32)MIN(m->u.left, 65536ull - sizeof(struct skb)) : (u32)m->u.left;
        struct skb *k = kmalloc(sizeof *k + n); if (!k) return done ? done : -ENOBUFS;
        memset(k, 0, sizeof *k); k->len = n;
        r = uio_get(&m->u, k->d, n); if (r != (long)n) { kfree(k); return done ? done : -EFAULT; }
        k->pid = m->hascred ? m->pid : cur->p->pid; k->uid = m->hascred ? m->uid : cur->p->euid; k->gid = m->hascred ? m->gid : cur->p->egid;
        if (first && m->nfds) { k->fd = kmalloc((u64)m->nfds * 8); memcpy(k->fd, m->fds, (u64)m->nfds * 8); k->nfd = m->nfds; m->nfds = 0; }
        if (dg && u->alen) { memcpy(k->fname, u->addr, (u64)u->alen); k->fnl = u->alen; }
        if (to->t) to->t->next = k; else to->h = k;
        to->t = k; to->qlen += n + 1; done += n; first = 0;
        wq_wake(&to->rq, POLLIN);
        if (u->s.type != 1) break;
    }
    return done;
}
static long u_recv(struct file *f, struct msg *m) {
    struct usock *u = US(f); long done = 0; int st = u->s.type == 1;
    if (u->s.type != 2 && !u->connected) return u->listening ? -EINVAL : -ENOTCONN;
    if (!m->u.left && st && !u->h) return 0;
    for (;;) {
        while (!u->h) {
            if (done) goto out;
            if (u->reset && u->s.type != 2) { u->reset = 0; return -ECONNRESET; }
            if ((u->shut & 1) || (u->s.type != 2 && (!u->peer || (u->peer->shut & 2)))) return 0;
            if ((f->flags & O_NONBLOCK) || (m->flags & 0x40)) return -EAGAIN;
            int r = sleep_on(&u->rq, FOREVER); if (r) return r;
        }
        struct skb *k = u->h;
        if (done && (k->nfd || k->pid != m->pid || !st)) break;
        if (k->fnl && m->name) { m->nlen = k->fnl; memcpy(m->name, k->fname, (u64)MIN(k->fnl, m->ncap)); }
        m->pid = k->pid; m->uid = k->uid; m->gid = k->gid; m->hascred = 1;
        u32 n = (u32)MIN((u64)(k->len - k->off), m->u.left);
        long r = uio_put(&m->u, k->d + k->off, n); if (r != (long)n) return done ? done : -EFAULT;
        done += n;
        if (k->nfd && !(m->flags & 2)) { memcpy(m->fds, k->fd, (u64)k->nfd * 8); m->nfds = k->nfd; k->nfd = 0; }
        else if (k->nfd) { for (int i = 0; i < k->nfd; i++) { file_get(k->fd[i]); m->fds[i] = k->fd[i]; } m->nfds = k->nfd; }
        if (m->flags & 2) { if (!st && k->len > n) { m->oflags |= 0x20; if (m->flags & 0x20) done = k->len; } break; }
        if (st) k->off += n; else { if (k->len > n) { m->oflags |= 0x20; if (m->flags & 0x20) done = k->len; } k->off = k->len; }
        if (k->off == k->len) { u->h = k->next; if (!u->h) u->t = 0; u->qlen -= k->len + 1; skb_free(k); wq_wake(&u->wq, POLLOUT); if (u->peer) wq_wake(&u->peer->wq, POLLOUT); }
        if (!st || m->nfds || !m->u.left) break;
        if (!u->h && !(m->flags & 0x100)) break;
    }
out: return done;
}
static u32 u_poll(struct file *f, struct waitq **q) {
    struct usock *u = US(f); q[0] = &u->rq; q[1] = &u->wq; u32 m = 0;
    if (u->listening) return u->pend ? POLLIN : 0;
    if (u->h) m |= POLLIN;
    if (u->s.type == 2) { struct usock *t = u->dst ? u->dst : u->peer; if (!t || t->qlen < SNDMAX) m |= POLLOUT; return m; }
    if (!u->connected) return POLLOUT | POLLHUP;
    if (!u->peer) return m | POLLIN | POLLOUT | POLLHUP | POLLRDHUP;
    if ((u->shut & 1) || (u->peer->shut & 2)) m |= POLLIN | POLLRDHUP;
    if (u->peer->qlen < SNDMAX) m |= POLLOUT;
    return m;
}
static void u_close(struct usock *u) {
    if (u->bound_abs) { struct usock **q = &abslist; while (*q && *q != u) q = &(*q)->next; if (*q) *q = u->next; }
    if (u->node) { u->node->sock = 0; inode_put(u->node); u->node = 0; }
    u->listening = 0; wq_wake(&u->wq, 1);
    while (u->pend) { struct usock *p = u->pend; u->pend = p->pnext; p->pnext = 0; u_close(p); }
    struct usock *p = u->peer; if (p) { p->peer = 0; if (u->h && p->s.type != 2) p->reset = 1; wq_wake(&p->rq, POLLIN | POLLHUP); wq_wake(&p->wq, POLLOUT | POLLHUP); u->peer = 0; }
    if (u->dst) { u_put(u->dst); u->dst = 0; }
    if (u->s.type == 2) u->reset = 1;
    u_put(u);
}
static long u_shut(struct file *f, int how) { struct usock *u = US(f); u->shut |= how + 1; wq_wake(&u->rq, 1); wq_wake(&u->wq, 1); if (u->peer) { wq_wake(&u->peer->rq, POLLIN | POLLRDHUP); wq_wake(&u->peer->wq, 1); } return 0; }
static int u_name(struct file *f, u8 *a, int peer) { struct usock *u = US(f); if (peer) { if (!u->connected && !u->dst) return -ENOTCONN; u = u->dst ? u->dst : u->peer; if (!u) return -ENOTCONN; } if (!u->alen) { a[0] = 1; a[1] = 0; return 2; } memcpy(a, u->addr, (u64)u->alen); if (u->addr[2] && u->alen < 110) { a[u->alen] = 0; return (int)(strlen(u->addr + 2) + 3); } return u->alen; }
static long u_getopt(struct file *f, int l, int o, u8 *v, int *n) {
    struct usock *u = US(f); if (l != 1) return -ENOPROTOOPT;
    if (o == 17) { struct usock *p = u->peer ? u->peer : u; u32 c[3] = { (u32)ns_num(p->pid), uid_in(p->uid), gid_in(p->gid) }; *n = MIN(*n, 12); memcpy(v, c, (u64)*n); return 0; }
    if (o == 31) return -ENODATA;
    if (o == 59) { *n = 0; return 0; }
    return -ENOPROTOOPT;
}
const struct sockops unix_ops = { u_bind, u_connect, u_listen, u_accept, u_send, u_recv, u_shut, u_name, 0, u_getopt };
static long u_create(int type, struct file **o) { if (type != 1 && type != 2 && type != 5) return -EPROTONOSUPPORT; *o = sock_file(&u_new(type)->s); return 0; }

// ---- as files
extern u32 inet_poll_file(struct file *f, struct waitq **q); extern void inet_close(struct file *f); extern long inet_ioctl(struct file *f, u32 c, u64 a);
static struct sock *SO(struct file *f) { return f->priv; }
static long so_rd(struct file *f, struct uio *u, u64 *p) { (void)p; struct msg *m = kzalloc(sizeof *m); m->u = *u; long r = SO(f)->op->recv(f, m); for (int i = 0; i < m->nfds; i++) file_put(m->fds[i]); *u = m->u; kfree(m); return r; }
static long so_wr(struct file *f, struct uio *u, u64 *p) { (void)p; struct msg *m = kzalloc(sizeof *m); m->u = *u; long r = SO(f)->op->send(f, m); *u = m->u; kfree(m); return r; }
static u32 so_poll(struct file *f, struct waitq **q) { return SO(f)->dom == 1 ? u_poll(f, q) : inet_poll_file(f, q); }
static void so_close(struct file *f) { if (SO(f)->dom == 1) u_close(US(f)); else inet_close(f); }
static long so_ioctl(struct file *f, u32 c, u64 a) { if (SO(f)->dom == 1) { if (c == 0x541B) { int n = 0; for (struct skb *k = US(f)->h; k; k = k->next) { n += (int)(k->len - k->off); if (US(f)->s.type != 1) break; } return PUT(a, n); } if (c == 0x5411) { int n = US(f)->peer ? (int)US(f)->peer->qlen : 0; return PUT(a, n); } if ((c >> 8) != 0x89) return -ENOTTY; } return inet_ioctl(f, c, a); }
const struct fops sock_fops = { .read = so_rd, .write = so_wr, .poll = so_poll, .close = so_close, .ioctl = so_ioctl };

#define A long a, long b, long c, long d, long e, long f
#define U (void)a; (void)b; (void)c; (void)d; (void)e; (void)f
static struct file *sfd(long fd, long *e) { struct file *g = fd_file((int)fd); if (!g) { *e = -EBADF; return 0; } if (g->op != &sock_fops) { file_put(g); *e = -ENOTSOCK; return 0; } return g; }
#define S(v, n) long v##_e = 0; struct file *v = sfd(n, &v##_e); if (!v) return v##_e
long sock_create(int dom, int type, int proto, struct file **o) { if (dom == 1) return u_create(type, o); if (dom == 2 || dom == 10) return inet_create(dom, type, proto, o); if (dom == 16) return netlink_create(type, proto, o); return -EAFNOSUPPORT; }
long sk_socket(A) { U; struct file *g; long r = sock_create((int)a, (int)b & 15, (int)c, &g); if (r) return r; g->flags |= (u32)b & O_NONBLOCK; return fd_install(g, 0, !!(b & O_CLOEXEC)); }
long sk_socketpair(A) { U; if (a != 1) return -EOPNOTSUPP; struct file *x, *y; long r = u_create((int)b & 15, &x); if (r) return r; u_create((int)b & 15, &y); join(US(x), US(y)); x->flags |= (u32)b & O_NONBLOCK; y->flags |= (u32)b & O_NONBLOCK; int v[2]; v[0] = fd_install(x, 0, !!(b & O_CLOEXEC)); if (v[0] < 0) { file_put(y); return v[0]; } v[1] = fd_install(y, 0, !!(b & O_CLOEXEC)); if (v[1] < 0) { fd_close(v[0]); return v[1]; } return copy_out((u64)d, v, 8); }
static long getaddr(long u, long n, u8 *a) { if (n < 0 || n > 128) return -EINVAL; memset(a, 0, 130); return copy_in(a, (u64)u, (u64)n); }
static long putaddr(long u, long un, u8 *a, int n) { int k; if (!u) return 0; if (GET(k, un)) return -EFAULT; if (k < 0) return -EINVAL; if (copy_out((u64)u, a, (u64)MIN(k, n))) return -EFAULT; return PUT(un, n); }
long sk_bind(A) { U; u8 k[130]; S(g, a); long r = getaddr(b, c, k); if (!r) r = SO(g)->op->bind ? SO(g)->op->bind(g, k, (int)c) : -EOPNOTSUPP; file_put(g); return r; }
long sk_connect(A) { U; u8 k[130]; S(g, a); long r = getaddr(b, c, k); if (!r) r = SO(g)->op->connect ? SO(g)->op->connect(g, k, (int)c) : -EOPNOTSUPP; if (g_trace > 1) kprintf("[%d %s] connect %s = %d\n", cur->tid, cur->comm, k[0] == 1 ? (char *)k + 2 + !k[2] : "(net)", (int)r); file_put(g); return r; }
long sk_listen(A) { U; S(g, a); long r = SO(g)->op->listen ? SO(g)->op->listen(g, (int)b) : -EOPNOTSUPP; file_put(g); return r; }
long sk_accept4(A) { U; if ((u32)d & ~(u32)(O_CLOEXEC | O_NONBLOCK)) return -EINVAL; S(g, a); struct file *n; long r = SO(g)->op->accept ? SO(g)->op->accept(g, &n) : -EOPNOTSUPP; if (!r) { u8 k[130] = { 0 }; int l = SO(n)->op->name(n, k, 1); if (l < 0) { k[0] = (u8)SO(n)->dom; l = k[0] == 1 ? 2 : 16; } if (b) putaddr(b, c, k, l); n->flags |= (u32)d & O_NONBLOCK; r = fd_install(n, 0, !!(d & O_CLOEXEC)); } file_put(g); return r; }
long sk_accept(A) { return sk_accept4(a, b, c, 0, e, f); }
long sk_shutdown(A) { U; S(g, a); long r = b < 0 || b > 2 ? -EINVAL : SO(g)->op->shutdown ? SO(g)->op->shutdown(g, (int)b) : -EOPNOTSUPP; file_put(g); return r; }
long sk_getsockname(A) { U; S(g, a); u8 k[130] = { 0 }; int n = SO(g)->op->name(g, k, 0); long r = n < 0 ? n : putaddr(b, c, k, n); file_put(g); return r; }
long sk_getpeername(A) { U; S(g, a); u8 k[130] = { 0 }; int n = SO(g)->op->name(g, k, 1); long r = n < 0 ? n : putaddr(b, c, k, n); file_put(g); return r; }
long sk_sendto(A) { S(g, a); struct msg *m = kzalloc(sizeof *m); struct iov v; u8 k[130]; long r = 0; if (c && !uok((u64)b, (u64)c)) r = -EFAULT; uio_one(&m->u, &v, (void *)b, (u64)c, 0); if (e && !r) { r = getaddr(e, f, k); m->name = k; m->nlen = (int)f; } m->flags = (int)d; if (!r) r = SO(g)->op->send(g, m); kfree(m); file_put(g); return r; }
long sk_recvfrom(A) { S(g, a); struct msg *m = kzalloc(sizeof *m); struct iov v; u8 k[130]; long r = c && !uok((u64)b, (u64)c) ? -EFAULT : 0; uio_one(&m->u, &v, (void *)b, (u64)c, 0); m->flags = (int)d; m->name = k; m->ncap = 128; if (!r) r = SO(g)->op->recv(g, m); for (int i = 0; i < m->nfds; i++) file_put(m->fds[i]); if (r >= 0 && e) { long q = putaddr(e, f, k, m->nlen); if (q) r = q; } kfree(m); file_put(g); return r; }
struct mh { u64 name; u32 nlen, p1; u64 iov, niov, ctl, clen; u32 fl, p2; };
static long sm(struct file *g, u64 um, int fl) {
    struct mh h; struct msg *m; struct iov *v; u8 k[130]; long r;
    if (GET(h, um)) return -EFAULT; if (h.niov > 1024) return -EMSGSIZE;
    m = kzalloc(sizeof *m); v = kmalloc(h.niov * 16 + 16);
    r = uio_user(&m->u, v, 1024, h.iov, (int)h.niov); m->flags = fl;
    if (!r && h.name && h.nlen) { r = getaddr((long)h.name, h.nlen, k); m->name = k; m->nlen = (int)h.nlen; }
    if (!r && h.ctl && h.clen >= 16) {
        u64 n = MIN(h.clen, 4096ull); u8 *cb = kmalloc(n);
        if (copy_in(cb, h.ctl, n)) r = -EFAULT; else for (u64 o = 0; o + 16 <= n;) {
            u64 l = *(u64 *)(cb + o); int lv = *(int *)(cb + o + 8), ty = *(int *)(cb + o + 12);
            if (l < 16 || o + l > n) break;
            if (lv == 1 && ty == 1) for (u64 i = 16; i + 4 <= l && m->nfds < 64; i += 4) { struct file *x = fd_file(*(int *)(cb + o + i)); if (!x) { r = -EBADF; break; } m->fds[m->nfds++] = x; }
            if (lv == 1 && ty == 2 && l >= 28) { m->hascred = 1; m->pid = *(int *)(cb + o + 16); m->uid = uid_out(*(u32 *)(cb + o + 20)); m->gid = gid_out(*(u32 *)(cb + o + 24)); if (cur->p->euid && (m->uid != cur->p->uid || m->pid != cur->p->upid)) r = -EPERM; m->pid = ns_glob(m->pid); }
            o += (l + 7) & ~7ull;
        }
        kfree(cb);
    }
    if (!r) r = SO(g)->op->send(g, m);
    for (int i = 0; i < m->nfds; i++) file_put(m->fds[i]);
    kfree(m); kfree(v); return r;
}
static long rm(struct file *g, u64 um, int fl) {
    struct mh h; struct msg *m; struct iov *v; u8 k[130]; long r;
    if (GET(h, um)) return -EFAULT; if (h.niov > 1024) return -EMSGSIZE;
    m = kzalloc(sizeof *m); v = kmalloc(h.niov * 16 + 16);
    r = uio_user(&m->u, v, 1024, h.iov, (int)h.niov); m->flags = fl; m->name = k; m->ncap = 128;
    if (!r) r = SO(g)->op->recv(g, m);
    if (r >= 0) {
        u8 cb[16 + 256 + 40]; u64 cl = 0; memset(cb, 0, sizeof cb);
        if (SO(g)->passcred && m->hascred && h.ctl && h.clen >= 28) { *(u64 *)cb = 28; *(int *)(cb + 8) = 1; *(int *)(cb + 12) = 2; *(int *)(cb + 16) = ns_num(m->pid); *(u32 *)(cb + 20) = uid_in(m->uid); *(u32 *)(cb + 24) = gid_in(m->gid); cl = 32; }
        if (m->nfds) {
            int room = h.ctl && h.clen >= cl + 20 ? (int)MIN((h.clen - cl - 16) / 4, 64ull) : 0, n = 0;
            for (int i = 0; i < m->nfds; i++) { if (i < room) { int fd = fd_install(m->fds[i], 0, !!(fl & 0x40000000)); if (fd >= 0) *(int *)(cb + cl + 16 + 4 * n++) = fd; } else { file_put(m->fds[i]); m->oflags |= 8; } }
            m->nfds = 0;
            if (n) { *(u64 *)(cb + cl) = 16 + 4 * (u64)n; *(int *)(cb + cl + 8) = 1; *(int *)(cb + cl + 12) = 1; cl += (16 + 4 * (u64)n + 7) & ~7ull; }
        }
        if (cl > h.clen) cl = h.clen;
        if (cl && copy_out(h.ctl, cb, cl)) r = -EFAULT;
        u32 of = (u32)m->oflags; PUT(um + 40, cl); PUT(um + 48, of);
        if (h.name) { copy_out(h.name, k, (u64)MIN((u32)m->nlen, h.nlen)); u32 nl = (u32)m->nlen; PUT(um + 8, nl); }
    }
    for (int i = 0; i < m->nfds; i++) file_put(m->fds[i]);
    kfree(m); kfree(v); return r;
}
long sk_sendmsg(A) { U; S(g, a); long r = sm(g, (u64)b, (int)c); file_put(g); return r; }
long sk_recvmsg(A) { U; S(g, a); long r = rm(g, (u64)b, (int)c); file_put(g); return r; }
long sk_sendmmsg(A) { U; S(g, a); long n = 0, r = 0; for (; n < c; n++) { r = sm(g, (u64)b + (u64)n * 64, (int)d); if (r < 0) break; u32 l = (u32)r; PUT(b + n * 64 + 56, l); } file_put(g); return n ? n : r; }
long sk_recvmmsg(A) { U; S(g, a); long n = 0, r = 0; for (; n < c; n++) { r = rm(g, (u64)b + (u64)n * 64, (int)d | (n ? 0x40 : 0)); if (r < 0) break; u32 l = (u32)r; PUT(b + n * 64 + 56, l); if (d & 0x10000) d |= 0x40; } file_put(g); return n ? n : r; }
long sk_setsockopt(A) { U; S(g, a); u8 v[256] = { 0 }; long r = 0; int n = (int)MIN(e, 256l); if (e < 0) r = -EINVAL; else if (d && copy_in(v, (u64)d, (u64)n)) r = -EFAULT; else if (b == 1 && c == 16) SO(g)->passcred = *(int *)v; else r = SO(g)->op->setopt ? SO(g)->op->setopt(g, (int)b, (int)c, v, n) : 0; file_put(g); return r; }
long sk_getsockopt(A) {
    U; S(g, a); u8 v[256] = { 0 }; int n; long r; if (GET(n, e) || n < 0) { file_put(g); return -EFAULT; } n = MIN(n, 256);
    r = -ENOPROTOOPT; int *i = (int *)v;
    if (b == 1) { r = 0; switch (c) { case 3: *i = SO(g)->type; n = 4; break; case 4: r = -ENOPROTOOPT; break; case 7: case 8: *i = 212992; n = 4; break; case 16: *i = SO(g)->passcred; n = 4; break; case 38: *i = SO(g)->proto; n = 4; break; case 39: *i = SO(g)->dom; n = 4; break; case 30: *i = SO(g)->dom == 1 && US(g)->listening; n = 4; break; case 2: case 6: case 9: case 10: case 15: *i = 0; n = 4; break; case 13: case 20: case 21: memset(v, 0, 16); break; default: r = -ENOPROTOOPT; } }
    if (r == -ENOPROTOOPT && SO(g)->op->getopt) r = SO(g)->op->getopt(g, (int)b, (int)c, v, &n);
    if (r == -ENOPROTOOPT && b == 1 && c == 4) { *i = 0; n = 4; r = 0; }
    if (!r && (copy_out((u64)d, v, (u64)n) || PUT(e, n))) r = -EFAULT;
    file_put(g); return r;
}
