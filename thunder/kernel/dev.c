// /dev: the simple ones, plus terminals. And /proc and /sys next door in proc.c.
#include "k.h"

// ---- registry
struct dev { struct dev *next; u64 rdev; u32 mode; const struct fops *op; void *priv; char path[40]; };
static struct dev *devs;
extern const struct fops pts_f;
const struct fops *dev_fops(u64 r, void **priv, u32 mode) { if ((mode & S_IFMT) == S_IFCHR && (r >> 8 & 0xFFF) == 136) return &pts_f; for (struct dev *d = devs; d; d = d->next) if (d->rdev == r && (d->mode & S_IFMT) == (mode & S_IFMT)) { *priv = d->priv; return d->op; } return 0; }
static struct sb *devsb;
static void mkdirs(const char *p) { char b[64]; for (int i = 5; p[i]; i++) if (p[i] == '/') { memcpy(b, p, (u64)i); b[i] = 0; vfs_mknod(g_root, 1 + b, S_IFDIR | 0755, 0, 0); } }
void dev_add(const char *path, u32 mode, u64 rdev, const struct fops *op, void *priv) {
    struct dev *d = kzalloc(sizeof *d); d->rdev = rdev; d->mode = mode; d->op = op; d->priv = priv; strlcpy(d->path, path, 40);
    struct dev **q = &devs; while (*q) q = &(*q)->next;
    *q = d;
    if (devsb) { mkdirs(path); vfs_mknod(g_root, 1 + path, mode, rdev, 0); }
}

void dev_priv(u64 rdev, void *priv) { for (struct dev *d = devs; d; d = d->next) if (d->rdev == rdev) d->priv = priv; }

static long null_rd(struct file *f, struct uio *u, u64 *p) { (void)f; (void)u; (void)p; return 0; }
static long sink(struct file *f, struct uio *u, u64 *p) { (void)f; (void)p; return (long)u->left; }
static long zero_rd(struct file *f, struct uio *u, u64 *p) { (void)f; (void)p; return uio_zero(u, u->left); }
static long full_wr(struct file *f, struct uio *u, u64 *p) { (void)f; (void)u; (void)p; return -ENOSPC; }
static long rnd_rd(struct file *f, struct uio *u, u64 *p) { (void)f; (void)p; u8 b[256]; long d = 0; while (u->left) { u64 n = MIN(u->left, 256ull); krand_bytes(b, n); long r = uio_put(u, b, n); if (r <= 0) return d ? d : r; d += r; } return d; }
static long zero_mmap(struct file *f, struct vma *v) { (void)f; if (v->flags & VMF_SHARED) { struct inode *i = tmpfs_file("zero", v->end - v->start); file_put(v->file); v->file = file_new(i, 0, &reg_fops, O_RDWR); v->off = 0; i->wmaps++; return 0; } file_put(v->file); v->file = 0; return 0; }
static long rnd_ioctl(struct file *f, u32 c, u64 a) { (void)f; if (c == 0x80045200) { int n = 256; return PUT(a, n); } return -ENOTTY; }
static long kmsg_wr(struct file *f, struct uio *u, u64 *p) { (void)f; (void)p; char b[512]; long n = uio_get(u, b, 511); if (n < 0) return n; b[n] = 0; char *s = b; if (*s == '<') { while (*s && *s != '>') s++; if (*s) s++; } kprintf("%s", s); if (n && b[n - 1] != '\n') kprintf("\n"); return n; }
static long kmsg_rd(struct file *f, struct uio *u, u64 *p) { char b[640]; int h; do { u64 q = *p; h = snprintf(b, 64, "6,%lu,0,-;", q); int n = klog_line(p, b + h, 512); if (!n) return f->flags & O_NONBLOCK ? -EAGAIN : 0; h += n; } while (b[h - 2] == ';'); return uio_put(u, b, (u64)h) ? -EFAULT : h; }
static const struct fops null_f = { .read = null_rd, .write = sink }, zero_f = { .read = zero_rd, .write = sink, .mmap = zero_mmap }, full_f = { .read = zero_rd, .write = full_wr }, rnd_f = { .read = rnd_rd, .write = sink, .ioctl = rnd_ioctl }, kmsg_f = { .read = kmsg_rd, .write = kmsg_wr };

// ---- terminals. Two sides: the program's, and whoever draws it (a pty master or the serial line).
#define TB 8192
struct tios { u32 i, o, c, l; u8 line, cc[19]; };
struct ring { u8 b[TB]; u32 h, t; };
struct tty {
    struct tios t; u16 ws[4]; int sid, pgrp, id, ispty, locked, slaves, everopen, mclosed, pkt, eof;
    struct ring in, out; char ln[4096]; int n; struct waitq inq, outq; int lines, hung; struct inode *node;
};
static u32 rlen(struct ring *r) { return r->h - r->t; }
static void rput(struct ring *r, u8 c) { if (rlen(r) < TB) r->b[r->h++ % TB] = c; }
static const struct tios tdef = { 0x500, 5, 0xBF, 0x8A3B, 0, { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22 } };
static struct tty con = { .t = { 0x500, 5, 0xBF, 0x8A3B, 0, { 3, 28, 127, 21, 4, 0, 1, 0, 17, 19, 26, 0, 18, 15, 23, 22 } }, .ws = { 30, 100, 0, 0 } };
static struct tty *ptys[256];
extern void con_out(const char *s, u64 n);

static void emit1(struct tty *t, u8 c) { if (t == &con) { char k = (char)c; con_out(&k, 1); } else rput(&t->out, c); }
static void outc(struct tty *t, u8 c) { if ((t->t.o & 1) && c == '\n' && (t->t.o & 4)) emit1(t, '\r'); emit1(t, c); }
static void echo(struct tty *t, u8 c) { if (!(t->t.l & 8)) { if (c == '\n' && (t->t.l & 0x40)) outc(t, c); return; } if (c < 32 && c != '\n' && c != '\t' && (t->t.l & 0x200)) { outc(t, '^'); outc(t, c + 64); } else outc(t, c); }
void tty_input(struct tty *t, u8 c) {
    struct tios *k = &t->t;
    if (c == '\r') { if (k->i & 0x80) return; if (k->i & 0x100) c = '\n'; } else if (c == '\n' && (k->i & 0x40)) c = '\r';
    if (k->l & 1) {
        int s = c == k->cc[0] && c ? SIGINT : c == k->cc[1] && c ? SIGQUIT : c == k->cc[10] && c ? SIGTSTP : 0;
        if (s) { echo(t, c); if (!(k->l & 0x80)) { t->n = 0; t->in.t = t->in.h; t->lines = 0; } if (t->pgrp) sig_send_pgrp(t->pgrp, s); wq_wake(&t->outq, POLLIN); return; }
    }
    if (k->l & 2) {
        if (c == k->cc[2] || c == 8) { if (t->n) { while (t->n > 1 && (t->ln[t->n - 1] & 0xC0) == 0x80) t->n--; t->n--; if (k->l & 0x10) { outc(t, 8); outc(t, ' '); outc(t, 8); } } wq_wake(&t->outq, POLLIN); return; }
        if (c == k->cc[3] && c) { while (t->n) { t->n--; outc(t, 8); outc(t, ' '); outc(t, 8); } wq_wake(&t->outq, POLLIN); return; }
        if (c == k->cc[14] && c) { while (t->n && t->ln[t->n - 1] == ' ') { t->n--; outc(t, 8); outc(t, ' '); outc(t, 8); } while (t->n && t->ln[t->n - 1] != ' ') { t->n--; outc(t, 8); outc(t, ' '); outc(t, 8); } wq_wake(&t->outq, POLLIN); return; }
        if (c == k->cc[4] && c) { for (int i = 0; i < t->n; i++) rput(&t->in, (u8)t->ln[i]); if (t->n) t->lines++; else t->eof = 1; t->n = 0; wq_wake(&t->inq, POLLIN); return; }
        if (t->n < 4095) t->ln[t->n++] = (char)c;
        echo(t, c); wq_wake(&t->outq, POLLIN);
        if (c == '\n' || (c && (c == k->cc[11]))) { for (int i = 0; i < t->n; i++) rput(&t->in, (u8)t->ln[i]); t->n = 0; t->lines++; wq_wake(&t->inq, POLLIN); }
        return;
    }
    rput(&t->in, c); if (k->l & 8) { echo(t, c); wq_wake(&t->outq, POLLIN); }
    wq_wake(&t->inq, POLLIN);
}
void con_input(u8 c) { tty_input(&con, c); }
static struct tty *TT(struct file *f) { if (f->priv == (void *)1) return cur->p->tty ? cur->p->tty : &con; return f->priv; }
static long tty_rd(struct file *f, struct uio *u, u64 *p) {
    struct tty *t = TT(f); (void)p; long d = 0;
    if (t->sid && cur->p->tty == t && t->pgrp && cur->p->pgid != t->pgrp && cur->p->sid == t->sid) { if ((cur->mask & SBIT(SIGTTIN)) || cur->sh->a[SIGTTIN - 1].fn == 1) return -EIO; sig_send_pgrp(cur->p->pgid, SIGTTIN); return -ERESTART; }
    int canon = t->t.l & 2; u32 vmin = canon ? 1 : t->t.cc[6]; u64 dl = !canon && t->t.cc[5] ? now_ns() + t->t.cc[5] * 100000000ull : FOREVER;
    for (;;) {
        if (rlen(&t->in) && (!canon || t->lines || rlen(&t->in) >= TB - 1)) break;
        if (t->eof) { t->eof = 0; return 0; }
        if (t->hung || (t->ispty && t->mclosed)) return t->ispty ? -EIO : 0;
        if (!canon && !vmin && (!t->t.cc[5] || now_ns() >= dl)) return 0;
        if (f->flags & O_NONBLOCK) return -EAGAIN;
        int r = sleep_on(&t->inq, vmin ? FOREVER : dl); if (r == -ETIMEDOUT) return 0; if (r) return r;
    }
    while (rlen(&t->in) && u->left) { u8 c = t->in.b[t->in.t++ % TB]; if (uio_put(u, &c, 1) != 1) return d ? d : -EFAULT; d++; if (canon && (c == '\n' || c == t->t.cc[11])) { t->lines--; break; } if (canon && !rlen(&t->in)) { t->lines = 0; break; } }
    return d;
}
static long tty_wr(struct file *f, struct uio *u, u64 *p) {
    struct tty *t = TT(f); (void)p; long d = 0; char b[256];
    if (t->hung || (t->ispty && t->mclosed)) return -EIO;
    if (t == &con) { while (u->left) { long n = uio_get(u, b, MIN(u->left, 256ull)); if (n <= 0) return d ? d : n; con_out(b, (u64)n); d += n; } return d; }
    while (u->left) {
        u32 room = TB - rlen(&t->out);
        if (room < 2) { wq_wake(&t->outq, POLLIN); if (f->flags & O_NONBLOCK) return d ? d : -EAGAIN; int r = sleep_on(&t->inq, FOREVER); if (r) return d ? d : r; if (t->mclosed) return -EIO; continue; }
        long n = uio_get(u, b, MIN(MIN(u->left, 256ull), (u64)room / 2)); if (n <= 0) return d ? d : n;
        for (long i = 0; i < n; i++) outc(t, (u8)b[i]);
        d += n;
    }
    wq_wake(&t->outq, POLLIN); return d;
}
static u32 tty_poll(struct file *f, struct waitq **q) { struct tty *t = TT(f); q[0] = &t->inq; u32 m = 0; if (t->hung || (t->ispty && t->mclosed)) return POLLIN | POLLHUP | POLLOUT; if ((rlen(&t->in) && (!(t->t.l & 2) || t->lines)) || t->eof) m |= POLLIN; if (t == &con || TB - rlen(&t->out) > 256) m |= POLLOUT; return m; }
static long tty_ctl(struct tty *t, u32 c, u64 a) {
    struct proc *p = cur->p;
    switch (c) {
    case 0x5401: return copy_out(a, &t->t, 36);
    case 0x5402: case 0x5403: case 0x5404: { u32 l = t->t.l; if (copy_in(&t->t, a, 36)) return -EFAULT; if (c == 0x5404) { t->in.t = t->in.h; t->lines = 0; } if ((l & 2) && !(t->t.l & 2)) { for (int i = 0; i < t->n; i++) rput(&t->in, (u8)t->ln[i]); t->n = 0; } wq_wake(&t->inq, 1); return 0; }
    case 0x802C542A: { u8 b[44] = { 0 }; memcpy(b, &t->t, 36); *(u32 *)(b + 36) = *(u32 *)(b + 40) = 38400; return copy_out(a, b, 44); }
    case 0x402C542B: case 0x402C542C: case 0x402C542D: return copy_in(&t->t, a, 36);
    case 0x5413: return copy_out(a, t->ws, 8);
    case 0x5414: { u16 w[4]; if (copy_in(w, a, 8)) return -EFAULT; if (memcmp(w, t->ws, 8)) { memcpy(t->ws, w, 8); if (t->pgrp) sig_send_pgrp(t->pgrp, SIGWINCH); } return 0; }
    case 0x540F: { if (!t->pgrp) return -ENOTTY; { int g = ns_num(t->pgrp); return PUT(a, g); } }
    case 0x5410: { int g; if (GET(g, a)) return -EFAULT; if (p->tty != t) return -ENOTTY; t->pgrp = ns_glob(g); return 0; }
    case 0x540E: if (p->sid != p->pid) return -EPERM; if (t->sid && t->sid != p->sid && proc_find(t->sid) && !(a == 1 && !p->euid)) return -EPERM; t->sid = p->sid; t->pgrp = p->pgid; p->tty = t; return 0;
    case 0x5422: p->tty = 0; return 0;
    case 0x5429: { if (!t->sid) return -ENOTTY; { int g = ns_num(t->sid); return PUT(a, g); } }
    case 0x541B: { int n = (int)rlen(&t->in); return PUT(a, n); }
    case 0x5411: { int n = (int)rlen(&t->out); return PUT(a, n); }
    case 0x540B: if (a != 1) { t->in.t = t->in.h; t->lines = 0; t->n = 0; } return 0;
    case 0x5409: case 0x540A: case 0x5425: case 0x540C: case 0x540D: return 0;
    case 0x4B33: { u8 z = 0x66; return PUT(a, z); } case 0x4B3B: { int z = 0; return PUT(a, z); }
    }
    return -ENOTTY;
}
static long tty_ioctl(struct file *f, u32 c, u64 a) { long r = tty_ctl(TT(f), c, a); if (c == 0x540E && !r && f->priv == &con) con.id = (int)f->i->rdev; return r; }     // the console has several names, so remember which one was used
static void tty_free(struct tty *t) { ptys[t->id] = 0; char b[24]; snprintf(b, 24, "/dev/pts/%d", t->id); char last[260]; struct dentry *d = path_walk(g_root, 1 + b, LK_PARENT, last); if (!IS_ERR(d)) { struct dentry *x = d_lookup(d, last); if (!IS_ERR(x)) { if (x->i) { d->i->op->unlink(d->i, last, x->i); d_drop(x); d_stale(d, last); } d_put(x); } d_put(d); } for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p->tty == t) p->tty = 0; free_pages(va_pg(t), 3); }
static void pts_close(struct file *f) { struct tty *t = TT(f); if (!t->ispty || f->priv == (void *)1) return; if (!--t->slaves) { wq_wake(&t->outq, POLLHUP); if (t->mclosed) tty_free(t); } }
static const struct fops tty_f = { .read = tty_rd, .write = tty_wr, .poll = tty_poll, .ioctl = tty_ioctl };
const struct fops pts_f = { .read = tty_rd, .write = tty_wr, .poll = tty_poll, .ioctl = tty_ioctl, .close = pts_close };

static long ptm_rd(struct file *f, struct uio *u, u64 *p) {
    struct tty *t = f->priv; (void)p; long d = 0;
    while (!rlen(&t->out)) { if (t->everopen && !t->slaves) return -EIO; if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&t->outq, FOREVER); if (r) return r; }
    if (t->pkt) { u8 z = 0; uio_put(u, &z, 1); d = 1; }
    while (rlen(&t->out) && u->left) { u32 o = t->out.t % TB, n = MIN(MIN(rlen(&t->out), TB - o), (u32)MIN(u->left, (u64)TB)); long r = uio_put(u, t->out.b + o, n); if (r <= 0) return d ? d : r; t->out.t += (u32)r; d += r; }
    wq_wake(&t->inq, POLLOUT); return d;
}
static long ptm_wr(struct file *f, struct uio *u, u64 *p) { struct tty *t = f->priv; (void)p; long d = 0; char b[256]; while (u->left) { if (TB - rlen(&t->in) < 256) { if (f->flags & O_NONBLOCK) return d ? d : -EAGAIN; return d ? d : -EAGAIN; } long n = uio_get(u, b, MIN(u->left, 256ull)); if (n <= 0) return d ? d : n; for (long i = 0; i < n; i++) tty_input(t, (u8)b[i]); d += n; } return d; }
static u32 ptm_poll(struct file *f, struct waitq **q) { struct tty *t = f->priv; q[0] = &t->outq; u32 m = POLLOUT; if (rlen(&t->out)) m |= POLLIN; if (t->everopen && !t->slaves) m |= POLLHUP; return m; }
static long ptm_ioctl(struct file *f, u32 c, u64 a) {
    struct tty *t = f->priv;
    if (c == 0x80045430) return PUT(a, t->id);
    if (c == 0x40045431) { int v; if (GET(v, a)) return -EFAULT; t->locked = v; return 0; }
    if (c == 0x5420) { int v; if (GET(v, a)) return -EFAULT; t->pkt = v; return 0; }
    if (c == 0x5441) { char b[24]; snprintf(b, 24, "/dev/pts/%d", t->id); t->locked = 0; struct file *g = file_open(g_root, 1 + b, (u32)a & ~O_NOCTTY, 0); return IS_ERR(g) ? PTR_ERR(g) : fd_install(g, 0, !!(a & O_CLOEXEC)); }
    if (c == 0x541B) { int n = (int)rlen(&t->out); return PUT(a, n); }
    if (c == 0x540E || c == 0x5410) return -ENOTTY;
    return tty_ctl(t, c, a);
}
static void ptm_close(struct file *f) { struct tty *t = f->priv; t->mclosed = 1; if (t->pgrp && t->sid) sig_send_pgrp(t->pgrp, SIGHUP); wq_wake(&t->inq, POLLHUP | POLLIN); if (!t->slaves) tty_free(t); }
static const struct fops ptm_f = { .read = ptm_rd, .write = ptm_wr, .poll = ptm_poll, .ioctl = ptm_ioctl, .close = ptm_close };
static const struct fops ptmx_f = { 0 };

// Called on every open of a char device, once the file exists.
long dev_opened(struct file *f) {
    void input_opened(struct file *f), drm_opened(struct file *f); input_opened(f); drm_opened(f); int snd_opened(struct file *f); int e = snd_opened(f); if (e) return e;
    if (f->op == &ptmx_f) {
        int i = 0; while (i < 256 && ptys[i]) i++;
        if (i == 256) return -EAGAIN;
        struct tty *t = pg_va(alloc_pages(3, A_ZERO)); _Static_assert(sizeof(struct tty) <= 32768, "tty size");
        t->t = tdef; t->id = i; t->ispty = 1; t->locked = 1; t->ws[0] = 24; t->ws[1] = 80; ptys[i] = t; f->priv = t; f->op = &ptm_f;
        char b[24]; snprintf(b, 24, "/dev/pts/%d", i);
        struct proc *p = cur->p; u32 um = p->umask, eu = p->euid; p->umask = 0; p->euid = 0;       // the directory is root's, the terminal is yours
        vfs_mknod(g_root, 1 + b, S_IFCHR | 0620, MKDEV(136, i), 0); p->umask = um;
        struct dentry *d = path_walk(g_root, 1 + b, 0, 0); p->euid = eu; if (!IS_ERR(d)) { d->i->uid = p->uid; d->i->gid = 5; d_put(d); }
        return 0;
    }
    if (f->op == &pts_f) {
        int i = (int)(f->i->rdev & 0xFF); struct tty *t = ptys[i];
        if (!t) return -EIO;
        f->priv = t; t->slaves++; t->everopen = 1;
    }
    if ((f->op == &pts_f || f->op == &tty_f) && !(f->flags & O_NOCTTY) && f->i->rdev != MKDEV(5, 1) && f->priv != (void *)1) { struct proc *p = cur->p; struct tty *t = f->priv; if (p && p->sid == p->pid && !p->tty && !t->sid) { p->tty = t; t->sid = p->sid; t->pgrp = p->pgid; if (t == &con) con.id = (int)f->i->rdev; } }
    if (f->priv == (void *)1) {                 // /dev/tty is whichever terminal you have right now, and stays that one
        struct tty *t = cur->p->tty; if (!t) return -ENXIO;
        f->priv = t; if (t->ispty) { f->op = &pts_f; t->slaves++; }
    }
    return 0;
}
void tty_leader_gone(struct proc *p) { if (p->sid == p->pid && p->tty) { struct tty *t = p->tty; t->sid = 0; int g = t->pgrp; t->pgrp = 0; if (g) { sig_send_pgrp(g, SIGHUP); sig_send_pgrp(g, SIGCONT); } } }
int tty_nr(struct proc *p) { return p->tty ? p->tty->ispty ? 136 << 8 | p->tty->id : con.id ? con.id : 1025 : 0; }

struct sb *devfs_new(void) {
    struct sb *s = tmpfs_new(0755); s->type = "devtmpfs"; strcpy(s->src, "udev"); return s;
}
void dev_mount(void) {
    devsb = devfs_new(); vfs_mount(devsb, "/dev");
    static const char *dirs[] = { "/dev/pts", "/dev/shm", "/dev/input", "/dev/dri", "/dev/snd", "/dev/disk", "/dev/disk/by-label" };
    for (u64 i = 0; i < ARRLEN(dirs); i++) vfs_mknod(g_root, 1 + dirs[i], S_IFDIR | (i == 1 ? 01777 : 0755), 0, 0);
    vfs_mknod(g_root, "dev/fd", S_IFLNK | 0777, 0, "/proc/self/fd"); vfs_mknod(g_root, "dev/stdin", S_IFLNK | 0777, 0, "/proc/self/fd/0"); vfs_mknod(g_root, "dev/stdout", S_IFLNK | 0777, 0, "/proc/self/fd/1"); vfs_mknod(g_root, "dev/stderr", S_IFLNK | 0777, 0, "/proc/self/fd/2");
    for (struct dev *d = devs; d; d = d->next) { mkdirs(d->path); vfs_mknod(g_root, 1 + d->path, d->mode, d->rdev, 0); }
}
void dev_init(void) {
    void tun_init(void); tun_init();
    dev_add("/dev/null", S_IFCHR | 0666, MKDEV(1, 3), &null_f, 0); dev_add("/dev/zero", S_IFCHR | 0666, MKDEV(1, 5), &zero_f, 0); dev_add("/dev/full", S_IFCHR | 0666, MKDEV(1, 7), &full_f, 0);
    dev_add("/dev/random", S_IFCHR | 0666, MKDEV(1, 8), &rnd_f, 0); dev_add("/dev/urandom", S_IFCHR | 0666, MKDEV(1, 9), &rnd_f, 0); dev_add("/dev/kmsg", S_IFCHR | 0644, MKDEV(1, 11), &kmsg_f, 0);
    dev_add("/dev/tty", S_IFCHR | 0666, MKDEV(5, 0), &tty_f, (void *)1); dev_add("/dev/console", S_IFCHR | 0600, MKDEV(5, 1), &tty_f, &con); dev_add("/dev/ptmx", S_IFCHR | 0666, MKDEV(5, 2), &ptmx_f, 0);
    dev_add("/dev/tty0", S_IFCHR | 0620, MKDEV(4, 0), &tty_f, &con); dev_add("/dev/tty1", S_IFCHR | 0620, MKDEV(4, 1), &tty_f, &con); dev_add("/dev/ttyS0", S_IFCHR | 0660, MKDEV(4, 64), &tty_f, &con);
}
