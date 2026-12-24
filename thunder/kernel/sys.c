// The system call table: Linux x86-64 numbers and behaviour, ThunderOS insides.
#include "k.h"

#define A long a, long b, long c, long d, long e, long f
#define U (void)a; (void)b; (void)c; (void)d; (void)e; (void)f
#define SYS(name) static long s_##name(A)
#define CUR cur->p
static void kfp(char **p) { if (*p && !IS_ERR(*p)) kfree(*p); }
static void ffp(struct file **p) { if (*p) file_put(*p); }
#define CLEAN __attribute__((cleanup(kfp)))
#define FCLEAN __attribute__((cleanup(ffp)))
static char *upath(long u) { char *p = kmalloc(4096); long r = str_in(p, (u64)u, 4096); if (r < 0) { kfree(p); return ERR_PTR(r); } return p; }
#define PATH(v, u) char *v CLEAN = upath(u); if (IS_ERR(v)) return PTR_ERR(v)
#define FD(v, n) struct file *v FCLEAN = fd_file((int)(n)); if (!v) return -EBADF
static void tnow(tspec *t) { u64 n = wall_ns(); t->sec = n / 1000000000; t->nsec = n % 1000000000; }
static u64 ns_of(tspec *t) { return t->sec > 9000000000ull ? FOREVER / 4 : t->sec * 1000000000ull + t->nsec; }

// ---- read, write
static long rw(struct file *f, struct uio *u, u64 *pos, int wr) {
    int acc = f->flags & O_ACC;
    if (f->flags & O_PATH) return -EBADF;
    if (wr ? acc == 0 : acc == O_WRONLY) return -EBADF;
    long (*fn)(struct file *, struct uio *, u64 *) = wr ? f->op->write : f->op->read;
    if (!fn) return f->i && S_ISDIR(f->i->mode) ? -EISDIR : -EINVAL;
    // Everybody who shares this file claims their piece of it first, on whatever core. See rd_quick, which does the same
    long r; u64 at, want = 0;
    if (pos == &f->pos && f->i && (wr ? S_ISREG(f->i->mode) && !(f->flags & O_APPEND) : f->op->read == gen_read)) {
        at = __atomic_load_n(pos, __ATOMIC_RELAXED); do { u64 sz = __atomic_load_n(&f->i->size, __ATOMIC_ACQUIRE); want = wr ? u->left : at >= sz ? 0 : MIN(u->left, sz - at); } while (want && !__atomic_compare_exchange_n(pos, &at, at + want, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
    }
    if (want) { u64 p = at, e = at + want; if (!wr) u->left = want; r = fn(f, u, &p); if (p != e) __atomic_compare_exchange_n(pos, &e, p, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); } else r = fn(f, u, pos);
    if (wr && r > 0 && f->d && f->d->parent && f->d->parent->i && (f->d->parent->i->watches || f->i->watches)) notify_ev(f->d->parent->i, f->d->name, 2, f->i);
    return r;
}
static long rw1(long fd, long buf, long n, u64 *pos, int wr) {
    FD(f, fd); if (n < 0) return -EINVAL;
    if (n && !uok((u64)buf, (u64)n)) return -EFAULT;
    struct iov v; struct uio u; uio_one(&u, &v, (void *)buf, (u64)n, 0);
    return rw(f, &u, pos ? pos : &f->pos, wr);
}
static long rwv(long fd, long iov, long n, u64 *pos, int wr) {
    FD(f, fd); struct iov few[16], *v = few; struct uio u;
    if (n < 0 || n > 1024) return -EINVAL;
    if (n > 16) v = kmalloc((u64)n * 16);
    long r = uio_user(&u, v, (int)n, (u64)iov, (int)n);
    if (!r) r = rw(f, &u, pos ? pos : &f->pos, wr);
    if (v != few) kfree(v);
    return r;
}
SYS(read) { U; return rw1(a, b, c, 0, 0); }
SYS(write) { U; return rw1(a, b, c, 0, 1); }
SYS(pread) { U; u64 p = (u64)d; if (d < 0) return -EINVAL; return rw1(a, b, c, &p, 0); }
SYS(pwrite) { U; u64 p = (u64)d; if (d < 0) return -EINVAL; return rw1(a, b, c, &p, 1); }
SYS(readv) { U; return rwv(a, b, c, 0, 0); }
SYS(writev) { U; return rwv(a, b, c, 0, 1); }
SYS(preadv) { U; u64 p = (u64)d; return rwv(a, b, c, d == -1 ? 0 : &p, 0); }
SYS(pwritev) { U; u64 p = (u64)d; return rwv(a, b, c, d == -1 ? 0 : &p, 1); }
static long shovel(struct file *in, u64 *ip, struct file *out, u64 *op, u64 n) {
    u8 *b = kmalloc(65536); long done = 0;
    if (!b) return -ENOMEM;
    if (!in->op->read || !out->op->write) { kfree(b); return -EINVAL; }
    while (n) {
        struct iov v; struct uio u; u64 k = MIN(n, 65536ull), save = *ip;
        uio_one(&u, &v, b, k, 1); long r = in->op->read(in, &u, ip);
        if (r <= 0) { if (!done) done = r; break; }
        uio_one(&u, &v, b, (u64)r, 1); long w = out->op->write(out, &u, op);
        if (w <= 0) { *ip = save; if (!done) done = w; break; }
        done += w; n -= (u64)w;
        if (w < r) { *ip = save + (u64)w; break; }
        if ((u64)r < k) break;
    }
    kfree(b); return done;
}
SYS(sendfile) { U; FD(o, a); FD(i, b); u64 p; if (c && GET(p, c)) return -EFAULT; long r = shovel(i, c ? &p : &i->pos, o, &o->pos, (u64)d); if (c) PUT(c, p); return r; }
SYS(copy_file_range) { U; FD(i, a); FD(o, c); u64 p, q; if (!S_ISREG(i->i->mode) || !S_ISREG(o->i->mode)) return -EINVAL; if (b && GET(p, b)) return -EFAULT; if (d && GET(q, d)) return -EFAULT; long r = shovel(i, b ? &p : &i->pos, o, d ? &q : &o->pos, MIN((u64)e, 1ull << 30)); if (b) PUT(b, p); if (d) PUT(d, q); return r; }
SYS(splice) { U; FD(i, a); FD(o, c); u64 p, q; if (b && GET(p, b)) return -EFAULT; if (d && GET(q, d)) return -EFAULT; long r = shovel(i, b ? &p : &i->pos, o, d ? &q : &o->pos, MIN((u64)e, 65536ull)); if (b) PUT(b, p); if (d) PUT(d, q); return r; }
static long do_seek(struct file *f, i64 b, long c) {
    i64 p = b;
    if (f->op->seek) return f->op->seek(f, b, (int)c);
    if (!f->i || (!S_ISREG(f->i->mode) && !S_ISDIR(f->i->mode) && (f->i->mode & S_IFMT) != S_IFBLK)) { if (f->i && (f->i->mode & S_IFMT) == S_IFCHR) return 0; return -ESPIPE; }
    if (c == 1) p += (i64)f->pos; else if (c == 2) p += (i64)f->i->size;
    else if (c == 3) { if (b < 0 || (u64)b >= f->i->size) return -ENXIO; } else if (c == 4) { if (b < 0 || (u64)b >= f->i->size) return -ENXIO; p = (i64)f->i->size; } else if (c) return -EINVAL;
    if (p < 0) return -EINVAL;
    f->pos = (u64)p; return p;
}
SYS(lseek) { U; FD(g, a); return do_seek(g, b, c); }

// ---- open and names
long fifo_open(struct file *f);
static struct dentry *base(int dfd, const char *p, long *err) {
    *err = 0; if (*p == '/' || dfd == AT_FDCWD) return 0;
    struct file *f = fd_file(dfd); if (!f) { *err = -EBADF; return 0; }
    struct dentry *d = f->d; if (!d || !d->i || !S_ISDIR(d->i->mode)) { file_put(f); *err = -ENOTDIR; return 0; }
    d_get(d); file_put(f); return d;
}
#define BASE(v, dfd, p) long v##_e; struct dentry *v = base((int)(dfd), p, &v##_e); if (v##_e) return v##_e
static long do_open(int dfd, char *p, u32 fl, u32 mode) {
    BASE(at, dfd, p);
    struct file *f;
    if (fl & O_TMPFILE) {                       // a file with no name, on the same disk as this folder, so it can still get one
        struct dentry *dd = path_walk(at, p, 0, 0); if (at) d_put(at); if (IS_ERR(dd)) return PTR_ERR(dd);
        struct inode *di = dd->i, *ti = 0; long e = !S_ISDIR(di->mode) ? -ENOTDIR : !(fl & O_ACC) ? -EINVAL : d_ro(dd) ? -EROFS : may(di, 3) ? -EACCES : !di->op || !di->op->create ? -EOPNOTSUPP : di->op->create(di, 0, S_IFREG | (mode & 07777 & ~CUR->umask), 0, 0, &ti);
        struct dentry *nd = e ? 0 : d_attach(0, "/tmp/#", ti); if (nd) { nd->sb = dd->sb; inode_get(ti); f = file_new(ti, nd, &reg_fops, fl & (O_ACC | O_APPEND)); } d_put(dd); if (e) return e;
    }
    else { f = file_open(at, p, fl, mode); if (at) d_put(at); }
    if (g_trace > 1) kprintf("[%d %s] open %s = %d\n", cur->tid, cur->comm, p, IS_ERR(f) ? (int)PTR_ERR(f) : 0);
    if (IS_ERR(f)) return PTR_ERR(f);
    long r = fifo_open(f); if (r) { file_put(f); return r; }
    return fd_install(f, 0, !!(fl & O_CLOEXEC));
}
SYS(open) { U; PATH(p, a); return do_open(AT_FDCWD, p, (u32)b, (u32)c); }
SYS(creat) { U; PATH(p, a); return do_open(AT_FDCWD, p, O_CREAT | O_WRONLY | O_TRUNC, (u32)b); }
SYS(openat) { U; PATH(p, b); return do_open((int)a, p, (u32)c, (u32)d); }
SYS(openat2) {
    U; u64 h[3], x; PATH(p, b); if (d < 24) return -EINVAL; if (d > 4096) return -E2BIG; if (copy_in(h, (u64)c, 24)) return -EFAULT;
    for (u64 i = 24; i < (u64)d; i += 8) { x = 0; if (copy_in(&x, (u64)c + i, MIN((u64)d - i, 8ull))) return -EFAULT; if (x) return -E2BIG; }
    if (h[2] & ~0x3Full || (h[2] & 24) == 24 || h[0] >> 32 || h[1] & ~07777ull || (h[1] && !(h[0] & O_CREAT) && (h[0] & O_TMPFILE) != O_TMPFILE)) return -EINVAL;
    if (h[2] & 32) return -EAGAIN;      // "only if you needn't wait": we'd rather not promise, they all ask again
    if (!h[2]) return do_open((int)a, p, (u32)h[0], (u32)h[1]);
    struct dentry *at; if ((int)a == AT_FDCWD) { at = CUR->cwd; d_get(at); } else { struct file *f = fd_file((int)a); if (!f) return -EBADF; at = f->d; if (at) d_get(at); file_put(f); if (!at || !at->i || !S_ISDIR(at->i->mode)) { if (at) d_put(at); return -ENOTDIR; } }
    struct fence z = { h[2] & 24 ? at : 0, *p == '/' && !(h[2] & 16) ? CUR->root->m : at->m, (u32)h[2] }; cur->fence = &z; long r = do_open((int)a, p, (u32)h[0], (u32)h[1]); cur->fence = 0; d_put(at); return r;
}
SYS(close) { U; return fd_close((int)a); }
#define ODD(v, ok) ((u32)(v) & ~(u32)(ok))       // flags nobody has invented yet. Chromium tries them all to see who notices
SYS(close_range) { U; struct fdt *t = cur->fd; if ((u32)a > (u32)b || ODD(c, 6)) return -EINVAL; for (u32 i = (u32)a; i <= (u32)b && i < (u32)t->cap; i++) { if (c & 4) t->cx[i] = 1; else if (t->f[i]) fd_close((int)i); } return 0; }
SYS(dup) { U; struct file *g = fd_file((int)a); return g ? fd_install(g, 0, 0) : -EBADF; }
static long dup_to(int o, int n, int cx) { struct file *g = fd_file(o); if (!g) return -EBADF; if (n < 0 || (u64)n >= CUR->rlim[7][0]) { file_put(g); return -EBADF; } return fd_swap(g, n, cx); }
SYS(dup2) { U; if (a == b) { FD(g, a); return b; } return dup_to((int)a, (int)b, 0); }
SYS(dup3) { U; if (a == b || ODD(c, O_CLOEXEC)) return -EINVAL; return dup_to((int)a, (int)b, !!(c & O_CLOEXEC)); }
long do_lock(struct file *f, int cmd, u64 arg);
long do_flock(struct file *f, int op);
SYS(flock) { U; FD(g, a); return do_flock(g, (int)b); }
SYS(fcntl) {
    U; FD(g, a); struct fdt *t = cur->fd;
    switch (b) {
    case 0: case 1030: file_get(g); return fd_install(g, (int)c, b == 1030);
    case 1: return t->cx[a]; case 2: t->cx[a] = c & 1; return 0;
    case 3: return (long)(g->flags & ~(u32)O_CLOEXEC) | (S_ISREG(g->i->mode) ? 0100000 : 0);
    case 4: g->flags = (g->flags & ~(u32)(O_APPEND | O_NONBLOCK | 020000 | O_DIRECT)) | ((u32)c & (O_APPEND | O_NONBLOCK | 020000 | O_DIRECT)); return 0;
    case 5: case 6: case 7: case 36: case 37: case 38: return do_lock(g, (int)b, (u64)c);
    case 8: g->owner = (int)c; return 0; case 9: return g->owner;
    case 10: return 0; case 11: return 0; case 15: case 16: return 0;
    case 1024: return 0; case 1025: return 2; case 1026: return -EINVAL;
    case 1031: return 65536; case 1032: return 65536;
    case 1033: if (!(g->i->seals & SEALABLE) || c & ~63) return -EINVAL; if (!(g->flags & O_ACC) || g->i->seals & 1) return -EPERM; if (c & 8 && g->i->wmaps) return -EBUSY; g->i->seals |= (int)c; return 0;
    case 1034: return g->i->seals & SEALABLE ? g->i->seals & 63 : -EINVAL;
    }
    return -EINVAL;
}
SYS(ioctl) {
    U; FD(g, a); u32 q = (u32)b;
    if (q == 0x5421) { int v; if (GET(v, c)) return -EFAULT; if (v) g->flags |= O_NONBLOCK; else g->flags &= ~(u32)O_NONBLOCK; return 0; }
    if (q == 0x5450) { cur->fd->cx[a] = 0; return 0; }
    if (q == 0x5451) { cur->fd->cx[a] = 1; return 0; }
    if (q == 0x541B && S_ISREG(g->i->mode)) { int n = (int)(g->i->size - g->pos); return PUT(c, n); }
    return g->op->ioctl ? g->op->ioctl(g, q, (u64)c) : -ENOTTY;
}

// ---- stat
static long st_at(int dfd, long up, int fl, struct kstat *s) {
    PATH(p, up);
    if (!*p && (fl & 0x1000)) {
        if (dfd == AT_FDCWD) { inode_stat(CUR->cwd->i, s); return 0; }
        FD(g, dfd); inode_stat(g->i, s); return 0;
    }
    struct dentry *d = path_at(dfd, p, fl & 0x100 ? LK_NOFOLLOW : 0, 0);
    if (IS_ERR(d)) { if (g_trace > 2) kprintf("[%d %s] stat %s = %d\n", cur->tid, cur->comm, p, (int)PTR_ERR(d)); return PTR_ERR(d); }
    inode_stat(d->i, s); d_put(d); return 0;
}
SYS(stat) { U; struct kstat s; long r = st_at(AT_FDCWD, a, 0, &s); return r ? r : PUT(b, s); }
SYS(lstat) { U; struct kstat s; long r = st_at(AT_FDCWD, a, 0x100, &s); return r ? r : PUT(b, s); }
SYS(fstat) { U; FD(g, a); struct kstat s; inode_stat(g->i, &s); return PUT(b, s); }
SYS(newfstatat) { U; struct kstat s; long r = st_at((int)a, b, (int)d, &s); return r ? r : PUT(c, s); }
SYS(statx) {
    U; struct kstat s; long r = st_at((int)a, b, (int)c, &s); if (r) return r;
    u8 o[256]; memset(o, 0, 256);
    *(u32 *)o = 0x17FF; *(u32 *)(o + 4) = 4096; *(u32 *)(o + 16) = (u32)s.nlink; *(u32 *)(o + 20) = s.uid; *(u32 *)(o + 24) = s.gid; *(u16 *)(o + 28) = (u16)s.mode;
    *(u64 *)(o + 32) = s.ino; *(u64 *)(o + 40) = (u64)s.size; *(u64 *)(o + 48) = (u64)s.blocks;
    tspec *t[4] = { &s.atime, &s.ctime, &s.ctime, &s.mtime };
    for (int i = 0; i < 4; i++) { *(u64 *)(o + 64 + i * 16) = t[i]->sec; *(u32 *)(o + 72 + i * 16) = (u32)t[i]->nsec; }
    *(u32 *)(o + 128) = (u32)(s.rdev >> 8 & 0xFFF); *(u32 *)(o + 132) = (u32)((s.rdev & 0xFF) | (s.rdev >> 12 & 0xFFF00)); *(u32 *)(o + 136) = (u32)(s.dev >> 8); *(u32 *)(o + 140) = (u32)(s.dev & 0xFF);
    return copy_out((u64)e, o, 256);
}
static long acc_at(int dfd, long up, int m, int fl) {
    PATH(p, up); struct dentry *d = !*p && (fl & 0x1000) ? 0 : path_at(dfd, p, fl & 0x100 ? LK_NOFOLLOW : 0, 0);
    if (!d) { FD(g, dfd); return may(g->i, m); }
    if (IS_ERR(d)) return PTR_ERR(d);
    long r = m ? may(d->i, m) : 0; if (!r && (m & 2) && d_ro(d) && (S_ISREG(d->i->mode) || S_ISDIR(d->i->mode))) r = -EROFS;
    d_put(d); return r;
}
SYS(access) { U; return acc_at(AT_FDCWD, a, (int)b, 0); }
SYS(faccessat) { U; return acc_at((int)a, b, (int)c, 0); }
SYS(faccessat2) { U; return acc_at((int)a, b, (int)c, (int)d); }
static long rl_at(int dfd, long up, long buf, long n) {
    PATH(p, up); if (n <= 0) return -EINVAL;
    struct dentry *x;
    if (!*p) { FD(g, dfd); if (!g->d) return -ENOENT; x = g->d; d_get(x); } else x = path_at(dfd, p, LK_NOFOLLOW, 0);
    if (IS_ERR(x)) return PTR_ERR(x);
    long r = -EINVAL;
    if (S_ISLNK(x->i->mode)) { char *k = kmalloc(4096); r = x->i->op->readlink(x->i, k, 4096); if (r > n) r = n; if (r > 0 && copy_out((u64)buf, k, (u64)r)) r = -EFAULT; kfree(k); }
    d_put(x); return r;
}
SYS(readlink) { U; return rl_at(AT_FDCWD, a, b, c); }
SYS(readlinkat) { U; return rl_at((int)a, b, c, d); }
SYS(getcwd) { U; char *k = kmalloc(4096); int n = d_path(CUR->cwd, k, 4096); long r = (u64)n + 1 > (u64)b ? -ERANGE : copy_out((u64)a, k, (u64)n + 1) ? -EFAULT : n + 1; kfree(k); return r; }
static long go_dir(struct dentry *x) { if (IS_ERR(x)) return PTR_ERR(x); if (!S_ISDIR(x->i->mode)) { d_put(x); return -ENOTDIR; } if (may(x->i, 1)) { d_put(x); return -EACCES; } struct dentry *o = CUR->cwd; CUR->cwd = x; d_put(o); fs_shared(); return 0; }
SYS(chdir) { U; PATH(p, a); return go_dir(path_walk(0, p, 0, 0)); }
SYS(fchdir) { U; FD(g, a); if (!g->d || !g->d->i) return -ENOTDIR; d_get(g->d); return go_dir(g->d); }
SYS(chroot) { U; PATH(p, a); if (CUR->euid && !ns_cap(18)) return -EPERM; struct dentry *x = path_walk(0, p, 0, 0); if (IS_ERR(x)) return PTR_ERR(x); if (!S_ISDIR(x->i->mode)) { d_put(x); return -ENOTDIR; } d_put(CUR->root); CUR->root = x; fs_shared(); return 0; }
static long mk_at(int dfd, long up, u32 mode, u64 dev, const char *l) { PATH(p, up); BASE(at, dfd, p); long r = vfs_mknod(at, p, (mode & S_IFMT) == S_IFLNK ? mode : mode & ~CUR->umask, dev, l); if (at) d_put(at); return r; }
SYS(mkdir) { U; return mk_at(AT_FDCWD, a, S_IFDIR | (b & 07777), 0, 0); }
SYS(mkdirat) { U; return mk_at((int)a, b, S_IFDIR | (c & 07777), 0, 0); }
SYS(mknod) { U; if (!(b & S_IFMT)) b |= S_IFREG; return mk_at(AT_FDCWD, a, (u32)b, (u64)c, 0); }
SYS(mknodat) { U; if (!(c & S_IFMT)) c |= S_IFREG; return mk_at((int)a, b, (u32)c, (u64)d, 0); }
SYS(symlink) { U; PATH(l, a); return mk_at(AT_FDCWD, b, S_IFLNK | 0777, 0, l); }
SYS(symlinkat) { U; PATH(l, a); return mk_at((int)b, c, S_IFLNK | 0777, 0, l); }
static int sticky(struct inode *dir, struct inode *i) { return (dir->mode & 01000) && CUR->euid && CUR->euid != i->uid && CUR->euid != dir->uid; }
static long rm_at(int dfd, long up, int dir) {
    PATH(p, up); char last[260]; struct dentry *q = path_at(dfd, p, LK_PARENT, last);
    if (IS_ERR(q)) { u64 l = strlen(p); return PTR_ERR(q) != -EEXIST ? PTR_ERR(q) : !dir ? -EISDIR : l && p[l - 1] == '.' ? -EINVAL : -EBUSY; }
    u64 n = strlen(last); if (last[n - 1] == '/') { if (!dir) { d_put(q); return -EISDIR; } last[n - 1] = 0; }
    struct dentry *x = d_lookup(q, last); long r = 0;
    if (IS_ERR(x)) { d_put(q); return PTR_ERR(x); }
    if (!x->i) r = -ENOENT; else if (x->mnt) r = -EBUSY; else if (dir && !S_ISDIR(x->i->mode)) r = -ENOTDIR; else if (!dir && S_ISDIR(x->i->mode)) r = -EISDIR;
    else if (d_ro(q)) r = -EROFS; else if (may(q->i, 3) || sticky(q->i, x->i)) r = -EACCES; else if (!q->i->op->unlink) r = -EPERM;
    else { r = q->i->op->unlink(q->i, last, x->i); if (!r) { notify_ev(q->i, last, 0x200 | (dir ? 0x40000000 : 0), 0); if (dir || !x->i->nlink) notify_gone(x->i); else notify_ev(0, 0, 4, x->i); d_drop(x); d_stale(q, last); } }
    d_put(x); d_put(q); return r;
}
SYS(unlink) { U; return rm_at(AT_FDCWD, a, 0); }
SYS(rmdir) { U; return rm_at(AT_FDCWD, a, 1); }
SYS(unlinkat) { U; return rm_at((int)a, b, !!(c & 0x200)); }
static long ln_at(int od, long op, int nd, long np, int fl) {
    PATH(p, op); PATH(q, np); char last[260]; struct dentry *s;
    if (!*p && (fl & 0x1000)) { FD(g, od); if (!g->d || !g->d->i) return -ENOENT; s = g->d; d_get(s); } else s = path_at(od, p, fl & 0x400 ? 0 : LK_NOFOLLOW, 0);
    if (IS_ERR(s)) return PTR_ERR(s);
    struct dentry *t = path_at(nd, q, LK_PARENT, last); if (IS_ERR(t)) { d_put(s); return PTR_ERR(t); }
    u64 n = strlen(last); int sl = last[n - 1] == '/'; if (sl) last[n - 1] = 0;
    struct dentry *x = d_lookup(t, last); long r;
    if (IS_ERR(x)) r = PTR_ERR(x); else {
        if (x->i) r = -EEXIST; else if (sl) r = -ENOENT; else if (S_ISDIR(s->i->mode)) r = -EPERM; else if (s->sb != t->sb || (s->m && s->m != t->m)) r = -EXDEV; else if (d_ro(t)) r = -EROFS; else if (may(t->i, 3)) r = -EACCES; else if (!t->i->op->link) r = -EPERM;
        else { r = t->i->op->link(t->i, last, s->i); if (!r) { inode_get(s->i); d_name(x, s->i); notify_ev(t->i, last, 0x100, 0); } }
        d_put(x);
    }
    d_put(s); d_put(t); return r;
}
SYS(link) { U; return ln_at(AT_FDCWD, a, AT_FDCWD, b, 0); }
SYS(linkat) { U; return ln_at((int)a, b, (int)c, d, (int)e); }
static long mv_at(int od, long op, int nd, long np, u32 fl) {
    PATH(p, op); PATH(q, np); char on[260], nn[260];
    struct dentry *s = path_at(od, p, LK_PARENT, on); if (IS_ERR(s)) return PTR_ERR(s) == -EEXIST ? -EBUSY : PTR_ERR(s);
    struct dentry *t = path_at(nd, q, LK_PARENT, nn); if (IS_ERR(t)) { d_put(s); return PTR_ERR(t); }
    u64 n = strlen(on); if (on[n - 1] == '/') on[n - 1] = 0;
    n = strlen(nn); if (nn[n - 1] == '/') nn[n - 1] = 0;
    struct dentry *x = d_lookup(s, on), *y = d_lookup(t, nn); long r = 0;
    if (IS_ERR(x)) { r = PTR_ERR(x); x = 0; } if (IS_ERR(y)) { r = PTR_ERR(y); y = 0; }
    if (r) goto out;
    r = -ENOENT; if (!x->i) goto out;
    if (x->i == y->i) { r = 0; goto out; }
    r = -EXDEV; if (s->sb != t->sb || s->m != t->m) goto out;
    r = -EROFS; if (d_ro(s)) goto out;
    r = -EACCES; if (may(s->i, 3) || may(t->i, 3) || sticky(s->i, x->i) || (y->i && sticky(t->i, y->i))) goto out;
    r = -EBUSY; if (x->mnt || y->mnt) goto out;
    r = -EEXIST; if (y->i && (fl & 1)) goto out;
    r = -EINVAL; if ((fl & 2) || !s->i->op->rename) goto out;
    for (struct dentry *k = t; k; k = k->parent) if (k == x) goto out;
    if (y->i) { r = -ENOTDIR; if (S_ISDIR(x->i->mode) && !S_ISDIR(y->i->mode)) goto out; r = -EISDIR; if (!S_ISDIR(x->i->mode) && S_ISDIR(y->i->mode)) goto out; }
    r = s->i->op->rename(s->i, on, t->i, nn, x->i, y->i);
    if (!r) {
        u32 dir = S_ISDIR(x->i->mode) ? 0x40000000 : 0; notify_ev(s->i, on, 0x40 | dir, 0); notify_ev(t->i, nn, 0x80 | dir, 0); notify_ev(0, 0, 0x800 | dir, x->i); if (y->i && (dir || !y->i->nlink)) notify_gone(y->i);
        // Kids hang off the old dentry, so move it instead of starting fresh.
        void d_move(struct dentry *x, struct dentry *np, const char *nn, struct dentry **slot); d_drop(y); d_move(x, t, nn, &x); d_stale(s, on); d_stale(t, nn);
    }
out: if (x) d_put(x); if (y) d_put(y); d_put(s); d_put(t); return r;
}
// Dentries keep their name inline: make a new one, then hand over children and mounts.
void d_move(struct dentry *x, struct dentry *np, const char *nn, struct dentry **slot) {
    struct inode *i = x->i; inode_get(i);
    struct dentry *n = d_attach(np, nn, i);
    d_drop(x);
    void d_reparent(struct dentry *k, struct dentry *np);
    while (x->kids) { struct dentry *k = x->kids; x->kids = k->sib; if (k->sib) k->sib->sibp = 0; k->sib = k->sibp = 0; d_reparent(k, n); }
    for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p->cwd == x) { d_get(n); d_put(x); p->cwd = n; }
    d_put(x); *slot = n;
}
SYS(rename) { U; return mv_at(AT_FDCWD, a, AT_FDCWD, b, 0); }
SYS(renameat) { U; return mv_at((int)a, b, (int)c, d, 0); }
SYS(renameat2) { U; return mv_at((int)a, b, (int)c, d, (u32)e); }
static long own(struct inode *i, long u, long g) { if ((int)u != -1) { u32 k = uid_out((u32)u); if (k == ~0u) return -EINVAL; u = k; } if ((int)g != -1) { u32 k = gid_out((u32)g); if (k == ~0u) return -EINVAL; g = k; } if (CUR->euid && (CUR->euid != i->uid || (u != -1 && (u32)u != i->uid))) return -EPERM; if ((int)u != -1) i->uid = (u32)u; if ((int)g != -1) i->gid = (u32)g; if (S_ISREG(i->mode)) i->mode &= ~06000u; tnow(&i->ct); if (i->op && i->op->touch) i->op->touch(i); return 0; }
static long mod(struct inode *i, long m) { if (CUR->euid && CUR->euid != i->uid) return -EPERM; i->mode = (i->mode & S_IFMT) | ((u32)m & 07777); tnow(&i->ct); if (i->op && i->op->touch) i->op->touch(i); return 0; }
static long told(struct dentry *x, long r, u32 m) { if (!r) notify_at(x, m); return r; }
#define ONPATHM(dfd, up, fl, m, expr) PATH(p, up); struct dentry *x; if (!*p) { FD(g, dfd); struct inode *I = g->i; return told(g->d, expr, m); } x = path_at((int)(dfd), p, fl, 0); if (IS_ERR(x)) return PTR_ERR(x); struct inode *I = x->i; long r = told(x, d_ro(x) ? -EROFS : expr, m); d_put(x); return r
#define ONPATH(dfd, up, fl, expr) ONPATHM(dfd, up, fl, 4, expr)
SYS(chmod) { U; ONPATH(AT_FDCWD, a, 0, mod(I, b)); }
SYS(fchmodat) { U; ONPATH(a, b, 0, mod(I, c)); }
SYS(fchmodat2) { U; if (d & ~0x1100l) return -EINVAL; ONPATH(a, b, d & 0x100 ? LK_NOFOLLOW : 0, S_ISLNK(I->mode) ? -EOPNOTSUPP : mod(I, c)); }      // a link has no mode of its own. tar asks anyway
SYS(fchmod) { U; FD(g, a); return told(g->d, mod(g->i, b), 4); }
SYS(chown) { U; ONPATH(AT_FDCWD, a, 0, own(I, b, c)); }
SYS(lchown) { U; ONPATH(AT_FDCWD, a, LK_NOFOLLOW, own(I, b, c)); }
SYS(fchownat) { U; ONPATH(a, b, e & 0x100 ? LK_NOFOLLOW : 0, own(I, c, d)); }
SYS(fchown) { U; FD(g, a); return told(g->d, own(g->i, b, c), 4); }
static long trunc_i(struct inode *i, long n) { if (n < 0 || !S_ISREG(i->mode)) return -EINVAL; if (!i->op->trunc) return -EINVAL; if (((u64)n < i->size && i->seals & 2) || ((u64)n > i->size && i->seals & 4)) return -EPERM; return vfs_trunc(i, (u64)n); }
SYS(truncate) { U; ONPATHM(AT_FDCWD, a, 0, 2, may(I, 2) ? -EACCES : trunc_i(I, b)); }
SYS(ftruncate) { U; FD(g, a); if (!(g->flags & O_ACC)) return -EINVAL; return told(g->d, trunc_i(g->i, b), 2); }
SYS(fallocate) { U; FD(g, a); if (!S_ISREG(g->i->mode)) return -ENODEV; if (b & 2) { u8 *z = kzalloc(4096); u64 p = (u64)c, n = MIN((u64)d, g->i->size > p ? g->i->size - p : 0); while (n) { u64 k = MIN(n, 4096 - (p & 4095)); struct page *pg = cache_peek(g->i, p >> 12); if (pg || (g->i->op->store)) { if (pg) pg_put(pg); file_kwrite(g, p, z, k); } p += k; n -= k; } kfree(z); return 0; } if (b & ~1) return -EOPNOTSUPP; if (!(b & 1) && (u64)(c + d) > g->i->size) return trunc_i(g->i, c + d); return 0; }
static long times_i(struct inode *i, u64 ut, int us) {
    tspec t[2]; tspec n; tnow(&n);
    if (!ut) t[0] = t[1] = n; else { if (copy_in(t, ut, 32)) return -EFAULT; for (int k = 0; k < 2; k++) { if (us) t[k].nsec *= 1000; else if (t[k].nsec == 0x3FFFFFFF) t[k] = n; } }
    if (CUR->euid && CUR->euid != i->uid && (ut || may(i, 2))) return ut ? -EPERM : -EACCES;
    if (us || t[0].nsec != 0x3FFFFFFE) i->at = t[0];
    if (us || t[1].nsec != 0x3FFFFFFE) i->mt = t[1];
    i->ct = n; if (i->op && i->op->touch) i->op->touch(i);
    return 0;
}
SYS(utimensat) { U; if (!b) { FD(g, a); return told(g->d, times_i(g->i, (u64)c, 0), 4); } ONPATH(a, b, d & 0x100 ? LK_NOFOLLOW : 0, times_i(I, (u64)c, 0)); }
SYS(utimes) { U; ONPATH(AT_FDCWD, a, 0, times_i(I, (u64)b, 1)); }
SYS(futimesat) { U; ONPATH(a, b, 0, times_i(I, (u64)c, 1)); }
SYS(utime) { U; ONPATH(AT_FDCWD, a, 0, times_i(I, 0, 1)); }
SYS(umask) { U; u32 o = CUR->umask; CUR->umask = (u32)a & 0777; fs_shared(); return o; }
SYS(getdents64) { U; FD(g, a); if (!g->op->readdir) return -ENOTDIR; struct iov v; struct uio u; uio_one(&u, &v, (void *)b, (u64)c, 0); struct dirctx x = { &u, (u64)c, 0, 0, 0 }; long r = g->op->readdir(g, &x); if (r < 0) return r; return x.any ? c - (long)x.cap : x.full ? -EINVAL : 0; }
SYS(fsync) { U; FD(g, a); return g->i ? vfs_fsync(g->i, 0) : 0; }
SYS(fdatasync) { U; FD(g, a); return g->i ? vfs_fsync(g->i, 1) : 0; }
SYS(syncfs) { U; FD(g, a); if (g->i && g->i->sb) sb_writeback(g->i->sb, 1); return g->i && g->i->sb && g->i->sb->fsync ? vfs_fsync(g->i, 0) : 0; }
SYS(sync) { U; vfs_sync(); return 0; }
// "I'll need this part soon", "I'm done with that one", "I'll be all over the place". They mean well, so we listen.
SYS(fadvise) { U; FD(g, a); struct inode *i = g->i; if (!i || b < 0 || c < 0) return -EINVAL; if (!S_ISREG(i->mode)) return 0; u64 x = (u64)b >> 12, z = c ? ((u64)b + (u64)c + 4095) >> 12 : ~0ull; switch ((int)d) { case 0: case 2: g->ra.any = 0; return 0; case 1: g->ra.any = 1; return 0; case 3: cache_ahead(i, x, (int)MIN(z - x, 8192ull)); return 0; case 4: cache_let(i, ((u64)b + 4095) >> 12, c ? ((u64)b + (u64)c) >> 12 : ~0ull); return 0; case 5: return 0; } return -EINVAL; }
SYS(readahead) { U; FD(g, a); if (!g->i || !S_ISREG(g->i->mode)) return -EINVAL; if (c > 0 && b >= 0) cache_ahead(g->i, (u64)b >> 12, (int)MIN(((u64)c + 4095) >> 12, 8192ull)); return 0; }
SYS(nop) { U; return 0; }
SYS(nosys) { U; return -ENOSYS; }
SYS(eperm) { U; return -EPERM; } SYS(unshare) { U; return do_unshare((u64)a); } SYS(seccomp) { U; return do_seccomp((u32)a, (u32)b, (u64)c); }
static long stfs(struct dentry *d, struct sb *s, long u) { u64 o[16] = { 0 }; if (s && s->statfs) s->statfs(s, o); else { o[0] = 0x9FA0; o[1] = 4096; o[8] = 255; } u8 k[120]; memset(k, 0, 120); memcpy(k, o, 56); *(u64 *)(k + 64) = 255; *(u64 *)(k + 72) = o[9] ? o[9] : 4096; *(u64 *)(k + 80) = 0x20 | (s && s->ro ? 1 : 0) | (d && d->m ? (u64)d->m->fl & 15 : 0); return copy_out((u64)u, k, 120); }
SYS(statfs) { U; PATH(p, a); struct dentry *x = path_walk(0, p, 0, 0); if (IS_ERR(x)) return PTR_ERR(x); long r = stfs(x, x->sb, b); d_put(x); return r; }
SYS(fstatfs) { U; FD(g, a); return stfs(g->d, g->d && g->d->sb ? g->d->sb : g->i->sb, b); }
SYS(xattr) { U; return -EOPNOTSUPP; }
struct inode *blockdev_inode(u64 rdev);
SYS(mount) {
    U; char *s CLEAN = a ? upath(a) : kstrdup("none"); PATH(t, b); char *ty CLEAN = c ? upath(c) : kstrdup("");
    if (IS_ERR(s)) return PTR_ERR(s);
    if (IS_ERR(ty)) return PTR_ERR(ty);
    char *op CLEAN = e && !(d & 0x1E3020) ? upath(e) : kstrdup(""); if (IS_ERR(op)) return PTR_ERR(op);
    return do_mount(s, t, ty, (u32)d, op);
}
SYS(umount) { U; PATH(t, a); return do_umount(t, (u32)b); }
SYS(pivot_root) { U; PATH(p, a); PATH(q, b); return do_pivot(p, q); }

// ---- memory
SYS(mmap) {
    U; struct file *g FCLEAN = 0;
    if ((d & 3) == 3) d = (d & ~3) | 1;
    if (!(d & 3)) return -EINVAL;
    if (!(d & MAP_ANON)) { g = fd_file((int)e); if (!g) return -EBADF; int acc = g->flags & O_ACC; if (acc == O_WRONLY) return -EACCES; if ((d & MAP_SHARED) && (c & 2) && acc != O_RDWR) return -EACCES; }
    if ((d & MAP_FIXED) && mm_sealed(cur->mm, (u64)a, (u64)a + PG_UP(b))) return -EPERM;
    return mm_map(cur->mm, (u64)a, (u64)b, (u32)c, (u32)d, g, d & MAP_ANON ? 0 : (u64)f);
}
SYS(munmap) { U; if (a & 4095 || !b) return -EINVAL; if (mm_sealed(cur->mm, (u64)a, (u64)a + PG_UP(b))) return -EPERM; return mm_unmap(cur->mm, (u64)a, (u64)a + PG_UP(b)); }
SYS(mprotect) { U; if (mm_sealed(cur->mm, (u64)a, (u64)a + PG_UP(b))) return -EPERM; return mm_protect(cur->mm, (u64)a, (u64)a + (u64)b, (u32)c); }
SYS(mseal) { U; if (c || a & 4095 || (u64)a + PG_UP(b) < (u64)a) return -EINVAL; return b ? mm_seal(cur->mm, (u64)a, (u64)a + PG_UP(b)) : 0; }
SYS(mremap) { U; if (mm_sealed(cur->mm, (u64)a, (u64)a + PG_UP(b)) || (d & 2 && mm_sealed(cur->mm, (u64)e, (u64)e + PG_UP(c)))) return -EPERM; return mm_remap(cur->mm, (u64)a, (u64)b, (u64)c, (int)d, (u64)e); }
SYS(madvise) { U; return mm_advise(cur->mm, (u64)a, (u64)b, (int)c); }
SYS(brk) {
    U; return mm_brk(cur->mm, (u64)a);
}
SYS(msync) { U; struct vma v; if (!vma_look(cur->mm, (u64)a, &v)) return -ENOMEM; struct file *g = v.file; if (g && (v.flags & VMF_SHARED) && g->i->op && g->i->op->store && c & 4) { file_get(g); long r = vfs_fsync(g->i, 1); file_put(g); return r; } return 0; }
SYS(mincore) { U; u64 n = PG_UP(b) >> 12; if (a & 4095) return -EINVAL; if (b < 0 || !uok((u64)a, (u64)b)) return -ENOMEM; u8 v[256]; for (u64 d = 0, k; d < n; d += k) { k = MIN(n - d, 256ull); long r = mm_core(cur->mm, (u64)a + d * PG_SZ, (int)k, v); if (r) return r; if (copy_out((u64)c + d, v, k)) return -EFAULT; } return 0; }
// Chromium asks with every flag set, to see whether we know which ones exist
SYS(memfd_create) { U; char n[260] = "memfd:"; if ((u32)b & ~0x1Fu || (b & 0x18) == 0x18) return -EINVAL; if (b & 4) return -ENOSYS; if (str_in(n + 6, (u64)a, 250) < 0) return -EFAULT; struct inode *i = tmpfs_file(n, 0); i->seals = SEALABLE | !(b & 2); return (inode_get(i), fd_install(file_new(i, d_attach(0, n, i), &reg_fops, O_RDWR), 0, b & 1)); }
struct shm { struct shm *next; int id, ipc, key, n, dead; u64 size; struct inode *i; u32 mode, uid; };
static struct shm *shms;
SYS(shmget) { U; static int ids = 1; for (struct shm *s = shms; s; s = s->next) if (a && s->key == (int)a && s->ipc == CUR->ipc && !s->dead) { if ((c & 03000) == 03000) return -EEXIST; return s->id; } if (a && !(c & 01000)) return -ENOENT; struct shm *s = kzalloc(sizeof *s); s->id = ids++; s->ipc = CUR->ipc; s->key = (int)a; s->size = PG_UP(b); s->i = tmpfs_file("shm", s->size); s->i->uid = CUR->euid; s->mode = c & 0777; s->uid = CUR->euid; s->next = shms; shms = s; return s->id; }
static void shm_ref(struct vma *v) { for (struct shm *s = shms; s; s = s->next) if (s->i == v->file->i) s->n++; }
static void shm_drop(struct vma *v) { for (struct shm **q = &shms; *q; q = &(*q)->next) if ((*q)->i == v->file->i) { struct shm *s = *q; if (--s->n <= 0 && s->dead) { *q = s->next; inode_put(s->i); kfree(s); } return; } }
static const struct fops shm_fops = { .read = gen_read, .write = gen_write, .vma_dup = shm_ref, .vma_drop = shm_drop };
SYS(shmat) { U; for (struct shm *s = shms; s; s = s->next) if (s->id == (int)a && s->ipc == CUR->ipc) { inode_get(s->i); struct file *g = file_new(s->i, 0, &shm_fops, O_RDWR); s->n++; long r = mm_map(cur->mm, (u64)b, s->size, c & 010000 ? 1 : 3, MAP_SHARED | (b ? MAP_FIXED : 0), g, 0); if (r < 0) s->n--; file_put(g); return r; } return -EINVAL; }
SYS(shmdt) { U; struct vma v; if (!vma_look(cur->mm, (u64)a, &v) || !v.file || v.file->op != &shm_fops) return -EINVAL; return mm_unmap(cur->mm, v.start, v.end); }
SYS(shmctl) { U; for (struct shm **q = &shms; *q; q = &(*q)->next) if ((*q)->id == (int)a && (*q)->ipc == CUR->ipc) { struct shm *s = *q; b &= 0xFF; if (b == 0) { s->dead = 1; s->key = 0; if (s->n <= 0) { *q = s->next; inode_put(s->i); kfree(s); } return 0; } if (b == 2) { u64 k[14] = { 0 }; ((u32 *)k)[0] = (u32)s->key; ((u32 *)k)[1] = s->uid; ((u32 *)k)[3] = s->uid; ((u32 *)k)[5] = s->mode; k[6] = s->size; k[12] = (u64)s->n; k[11] = 0; return copy_out((u64)c, k, 112); } return 0; } return -EINVAL; }
struct sem { struct sem *next; int id, ipc, key, n; struct waitq q; u16 v[]; };
static struct sem *sems;
SYS(semget) { U; static int ids = 1; for (struct sem *s = sems; s; s = s->next) if (a && s->key == (int)a && s->ipc == CUR->ipc) return (c & 03000) == 03000 ? -EEXIST : s->id; if (a && !(c & 01000)) return -ENOENT; if (b < 1 || b > 1000) return -EINVAL; struct sem *s = kzalloc(sizeof *s + (u64)b * 2); s->id = ids++; s->ipc = CUR->ipc; s->key = (int)a; s->n = (int)b; s->next = sems; sems = s; return s->id; }
static struct sem *semf(int id) { for (struct sem *s = sems; s; s = s->next) if (s->id == id && s->ipc == CUR->ipc) return s; return 0; }
SYS(semop) { U; struct { u16 n; i16 op, fl; } o[32]; if (c < 1 || c > 32) return -E2BIG; if (copy_in(o, (u64)b, (u64)c * 6)) return -EFAULT; for (;;) { struct sem *s = semf((int)a); if (!s) return -EINVAL; int ok = 1, nb = 0; for (long i = 0; i < c; i++) { if (o[i].n >= s->n) return -EFBIG; if (o[i].op < 0 ? s->v[o[i].n] < -o[i].op : !o[i].op && s->v[o[i].n]) { ok = 0; nb = o[i].fl & 04000; } } if (ok) { for (long i = 0; i < c; i++) s->v[o[i].n] = (u16)(s->v[o[i].n] + o[i].op); wq_wake(&s->q, 1); return 0; } if (nb) return -EAGAIN; int r = sleep_on(&s->q, FOREVER); if (r) return -EINTR; } }
SYS(semctl) { U; struct sem *s = semf((int)a); if (!s) return -EINVAL; switch (c & 0xFF) { case 0: for (struct sem **q = &sems; *q; q = &(*q)->next) if (*q == s) { *q = s->next; wq_wake(&s->q, 1); kfree(s); return 0; } return 0; case 12: return b < s->n ? s->v[b] : -EINVAL; case 16: if (b >= s->n) return -EINVAL; s->v[b] = (u16)d; wq_wake(&s->q, 1); return 0; case 17: if (copy_in(s->v, (u64)d, (u64)s->n * 2)) return -EFAULT; wq_wake(&s->q, 1); return 0; case 13: return copy_out((u64)d, s->v, (u64)s->n * 2); case 11: return 0; case 2: { u64 k[13] = { 0 }; k[10] = (u64)s->n; return copy_out((u64)d, k, 104); } } return 0; }

// ---- processes
SYS(clone) { U; return do_clone(cur->regs, (u64)a & ~0xFFull, (u64)b, (u64)c, (u64)d, (u64)e, (u64)c, (int)(a & 0xFF)); }
SYS(fork) { U; return do_clone(cur->regs, 0, 0, 0, 0, 0, 0, SIGCHLD); }
SYS(vfork) { U; return do_clone(cur->regs, 0x4100, 0, 0, 0, 0, 0, SIGCHLD); }
SYS(clone3) { U; u64 k[11] = { 0 }; if (b < 64 || copy_in(k, (u64)a, MIN((u64)b, sizeof k))) return -EINVAL; return do_clone(cur->regs, k[0], k[5] ? k[5] + k[6] : 0, k[3], k[2], k[7], k[1], (int)k[4]); }
static char **strs(u64 u, long *err, u64 *room) {
    u64 cap = 64, n = 0; char **v = kmalloc(cap * 8 + 8); *err = 0;
    if (u) for (;; n++) {
        u64 p; if (GET(p, u + n * 8)) { *err = -EFAULT; break; }
        if (!p) break;
        if (n == cap) { cap *= 2; v = krealloc(v, cap * 8 + 8); }
        char tmp[256]; long l = str_in(tmp, p, 256);
        if (l == -ENAMETOOLONG) { char *big = kmalloc(131072); l = str_in(big, p, 131072); if (l < 0) { kfree(big); *err = l == -EFAULT ? l : -E2BIG; break; } v[n] = krealloc(big, 1); }
        else if (l < 0) { *err = l; break; } else { v[n] = kmalloc((u64)l + 1); memcpy(v[n], tmp, (u64)l + 1); }
        *room += (u64)l + 9; if (*room > 6ull << 20) { n++; *err = -E2BIG; break; }
    }
    v[n] = 0; return v;
}
static void strs_free(char **v) { for (int i = 0; v[i]; i++) kfree(v[i]); kfree(v); }
static long ex(int dfd, long up, long av, long ev, int fl) {
    PATH(p, up); long r, r2; u64 room = 0; struct file *g;
    char **x = strs((u64)av, &r, &room), **y = strs((u64)ev, &r2, &room);
    if (!r) r = r2;
    if (!r) {
        if (!*p && (fl & 0x1000)) { g = fd_file(dfd); if (!g) r = -EBADF; else { d_path(g->d, p, 4096); g->pos = 0; } }
        else { struct dentry *d = path_at(dfd, p, 0, 0); if (IS_ERR(d)) r = PTR_ERR(d); else { if (!S_ISREG(d->i->mode)) r = -EACCES; else r = may(d->i, 1); if (!r) { inode_get(d->i); g = file_new(d->i, d, d->i->fop, 0); } else d_put(d); } }
        if (!r) { r = do_exec(cur->regs, g, p, x, y); file_put(g); }
    }
    strs_free(x); strs_free(y); return r;
}
SYS(execve) { U; return ex(AT_FDCWD, a, b, c, 0); }
SYS(execveat) { U; return ex((int)a, b, c, d, (int)e); }
SYS(exit) { U; task_exit((a & 0xFF) << 8); }
SYS(exit_group) { U; proc_exit((a & 0xFF) << 8); }
SYS(wait4) { U; return do_wait4((int)a, (u64)b, (int)c | 0, (u64)d, 0); }
int pidfd_pid(struct file *f);
SYS(waitid) { U; struct siginfo si; int nb = 0, pid = a == 0 ? -1 : a == 1 ? (int)b : a == 2 ? -(int)b : 0; if (a == 3) { FD(g, b); pid = pidfd_pid(g); if (pid < 0) return -EBADF; if (!(pid = ns_num(pid))) return -ECHILD; nb = !(d & 1) && g->flags & O_NONBLOCK; } long r = do_wait4(pid, 0, (int)d | nb, (u64)e, &si); if (r < 0) return r; if (!r && nb) return -EAGAIN; if (!r) memset(&si, 0, sizeof si); return c ? copy_out((u64)c, &si, 128) : 0; }
SYS(getpid) { U; return CUR->upid; } SYS(gettid) { U; return cur->utid; }
SYS(getppid) { U; return CUR->ppc = CUR->parent ? ns_pid(CUR->parent) : 0; }
SYS(getuid) { U; return uid_in(CUR->uid); } SYS(geteuid) { U; return uid_in(CUR->euid); } SYS(getgid) { U; return gid_in(CUR->gid); } SYS(getegid) { U; return gid_in(CUR->egid); }
// Root, or something that was root and asked to keep its powers while it changes clothes.
#define PRIV (CUR->un ? ns_cap(7) : !CUR->euid || CUR->capk)
static long setres(u32 *r, u32 *e, u32 *s, long a, long b, long c) { u32 o[3] = { *r, *e, *s }; long v[3] = { (int)a, (int)b, (int)c }; for (int i = 0; i < 3; i++) if (v[i] != -1) { u32 k = r == &CUR->uid ? uid_out((u32)v[i]) : gid_out((u32)v[i]); if (k == ~0u) return -EINVAL; v[i] = k; } if (!PRIV) for (int i = 0; i < 3; i++) if (v[i] != -1 && (u32)v[i] != o[0] && (u32)v[i] != o[1] && (u32)v[i] != o[2]) return -EPERM; if (v[0] != -1) *r = (u32)v[0]; if (v[1] != -1) *e = (u32)v[1]; if (v[2] != -1) *s = (u32)v[2]; return 0; }
SYS(setresuid) { U; int was = !CUR->euid; long r = setres(&CUR->uid, &CUR->euid, &CUR->suid, a, b, c); if (!r && was && CUR->euid && CUR->keepcaps && !CUR->un) CUR->capk = 1; if (!r && CUR->un && uid_in(CUR->euid)) { CUR->cap[0] = 0; if (!CUR->keepcaps) CUR->cap[1] = 0; } return r; }
SYS(setresgid) { U; return setres(&CUR->gid, &CUR->egid, &CUR->sgid, a, b, c); }
SYS(setuid) { U; return !PRIV ? s_setresuid(-1, a, -1, 0, 0, 0) : s_setresuid(a, a, a, 0, 0, 0); }
SYS(setgid) { U; return !PRIV ? s_setresgid(-1, a, -1, 0, 0, 0) : s_setresgid(a, a, a, 0, 0, 0); }
SYS(setreuid) { U; return s_setresuid(a, b, (int)b != -1 ? b : -1, 0, 0, 0); }
SYS(setregid) { U; return s_setresgid(a, b, (int)b != -1 ? b : -1, 0, 0, 0); }
SYS(getresuid) { U; u32 v[3] = { uid_in(CUR->uid), uid_in(CUR->euid), uid_in(CUR->suid) }; return PUT(a, v[0]) || PUT(b, v[1]) || PUT(c, v[2]) ? -EFAULT : 0; }
SYS(getresgid) { U; u32 v[3] = { gid_in(CUR->gid), gid_in(CUR->egid), gid_in(CUR->sgid) }; return PUT(a, v[0]) || PUT(b, v[1]) || PUT(c, v[2]) ? -EFAULT : 0; }
SYS(getgroups) { U; if (!a) return CUR->ngroups; if (a < CUR->ngroups) return -EINVAL; u32 k[32]; for (int i = 0; i < CUR->ngroups; i++) k[i] = gid_in(CUR->groups[i]); return copy_out((u64)b, k, (u64)CUR->ngroups * 4) ? -EFAULT : CUR->ngroups; }
SYS(setgroups) { U; if (CUR->un ? !ns_cap(6) || CUR->un->nogrp || !CUR->un->g.n : !PRIV) return -EPERM; if (a < 0 || a > 32) return -EINVAL; u32 k[32]; if (copy_in(k, (u64)b, (u64)a * 4)) return -EFAULT; for (int i = 0; i < a; i++) if ((k[i] = gid_out(k[i])) == ~0u) return -EINVAL; memcpy(CUR->groups, k, (u64)a * 4); CUR->ngroups = (int)a; return 0; }
SYS(setfsuid) { U; return uid_in(CUR->euid); }
SYS(setpgid) { U; struct proc *p = a ? proc_see((int)a) : CUR; if (!p || (p != CUR && p->parent != CUR)) return -ESRCH; if (p->sid == p->pid) return -EPERM; int g = b ? ns_glob((int)b) : p->pid; if (g < 0) return -EPERM; p->pgid = g; return 0; }
SYS(getpgid) { U; struct proc *p = a ? proc_see((int)a) : CUR; return p ? ns_num(p->pgid) : -ESRCH; } SYS(getpgrp) { U; return ns_num(CUR->pgid); }
SYS(getsid) { U; struct proc *p = a ? proc_see((int)a) : CUR; return p ? ns_num(p->sid) : -ESRCH; }
SYS(setsid) { U; if (CUR->pgid == CUR->pid) return -EPERM; CUR->sid = CUR->pgid = CUR->pid; CUR->tty = 0; return CUR->upid; }
SYS(set_tid_address) { U; cur->ctid = (u64)a; return cur->utid; }
SYS(set_robust_list) { U; cur->robust = (u64)a; return 0; }
SYS(get_robust_list) { U; struct task *t = a ? task_see((int)a) : cur; if (!t) return -ESRCH; u64 n = 24; return PUT(b, t->robust) || PUT(c, n) ? -EFAULT : 0; }
SYS(arch_prctl) { U; switch (a) { case 0x1001: wrmsr(0xC0000102, (u64)b); return 0; case 0x1002: if ((u64)b >= USER_TOP) return -EPERM; wrmsr(0xC0000100, (u64)b); return 0; case 0x1003: { u64 v = rdmsr(0xC0000100); return PUT(b, v); } case 0x1004: { u64 v = rdmsr(0xC0000102); return PUT(b, v); } } return -EINVAL; }
SYS(prctl) {
    U; switch (a) {
    case 1: cur->pdeath = (u32)b; return 0; case 2: return PUT(b, cur->pdeath);
    case 3: return CUR->dumpable; case 4: CUR->dumpable = (int)b; return 0;
    case 7: return CUR->keepcaps; case 8: CUR->keepcaps = !!b; return 0; case 27: return 0; case 28: return 0; case 41: case 42: return 0;
    case 15: { char n[16] = { 0 }; if (str_in(n, (u64)b, 15) == -EFAULT) return -EFAULT; n[15] = 0; memcpy(cur->comm, n, 16); if (cur->tid == CUR->pid) memcpy(CUR->comm, n, 16); return 0; }
    case 16: return copy_out((u64)b, cur->comm, 16);
    case 21: return cur->seccomp; case 22: return b == 1 ? do_seccomp(0, 0, 0) : b == 2 ? do_seccomp(1, 0, (u64)c) : -EINVAL; case 23: return b >= 0 && b <= 40 ? 1 : -EINVAL; case 24: return 0;
    case 29: return 0; case 30: return 50000; case 33: case 34: return 0; case 36: CUR->subreaper = !!b; return 0; case 37: { int v = CUR->subreaper; return PUT(b, v); }
    case 38: if (b != 1) return -EINVAL; CUR->nnp = 1; return 0; case 39: return CUR->nnp; case 47: return 0; case 0x59616d61: return 0; case 0x53564d41: return 0;
    } return -EINVAL;
}
SYS(set_thread_area) { U; struct { u32 n, base, lim, fl; } k; if (GET(k, a)) return -EFAULT; int i = (int)k.n - 12; if ((int)k.n == -1) { for (i = 0; i < 3 && cur->tls32[i]; i++) {} if (i == 3) return -ESRCH; k.n = (u32)i + 12; PUT(a, k.n); } if (i < 0 || i > 2) return -EINVAL; u32 g = k.fl >> 4 & 1, db = k.fl & 1; cur->tls32[i] = (k.lim & 0xFFFF) | (u64)(k.base & 0xFFFFFF) << 16 | (0xF3ull << 40) | (u64)(k.lim >> 16 & 15) << 48 | (u64)(g << 3 | db << 2) << 52 | (u64)(k.base >> 24) << 56; cpu()->gdt[12 + i] = cur->tls32[i]; return 0; }
// int 0x80, the 32-bit way in. Wine uses it for one thing: a segment for a 32-bit thread's own block.
long old_call(struct registers *r) { u32 n = (u32)r->rax; if (n == 243) return s_set_thread_area((long)(u32)r->rbx, 0, 0, 0, 0, 0); if (n == 20) return CUR->upid; kprintf("[%d %s] 32-bit call %u\n", cur->tid, cur->comm, n); return -ENOSYS; }

// ---- signals
static long kill_g(int p, int n);
SYS(kill) { U; int p = (int)a, n = (int)b; if (CUR->ns && p && p != -1) { int g = ns_glob(p < 0 ? -p : p); if (g < 0) return -ESRCH; p = p < 0 ? -g : g; } return kill_g(p, n); }
static long kill_g(int p, int n) { if (n < 0 || n > NSIG) return -EINVAL; struct siginfo si = { .signo = n }; si.k.pid = CUR->pid; si.k.uid = CUR->uid; int hit = 0, no = 0;
    for (struct proc *x = proc_next(0); x; x = proc_next(x->pid)) { if (p > 0 ? x->pid != p : p == 0 ? x->pgid != CUR->pgid : p == -1 ? ns_pid(x) <= 1 || x == CUR : x->pgid != -p) continue; if (CUR->euid && CUR->euid != x->uid && CUR->uid != x->uid) { no = 1; continue; } hit = 1; sig_send_proc(x, n, &si); }
    return hit ? 0 : no ? -EPERM : -ESRCH; }
static long tk(int tg, int tid, int n, struct siginfo *s) { if (n < 0 || n > NSIG) return -EINVAL; struct task *t = task_see(tid); if (!t || !t->p || (tg > 0 && ns_pid(t->p) != tg)) return -ESRCH; if (CUR->euid && CUR->euid != t->p->uid) return -EPERM; struct siginfo si = { .signo = n, .code = -6 }; si.k.pid = CUR->pid; si.k.uid = CUR->uid; sig_send_task(t, n, s ? s : &si); return 0; }
SYS(tkill) { U; return tk(0, (int)a, (int)b, 0); } SYS(tgkill) { U; return tk((int)a, (int)b, (int)c, 0); }
SYS(rt_sigqueueinfo) { U; struct siginfo si; if (copy_in(&si, (u64)c, 128)) return -EFAULT; struct proc *p = proc_see((int)a); if (!p) return -ESRCH; if (CUR->ns) si.k.pid = CUR->pid; if (CUR->euid && CUR->euid != p->uid && CUR->uid != p->uid) return -EPERM; sig_send_proc(p, (int)b, &si); return 0; }
SYS(rt_tgsigqueueinfo) { U; struct siginfo si; if (copy_in(&si, (u64)d, 128)) return -EFAULT; return tk((int)a, (int)b, (int)c, &si); }
SYS(rt_sigaction) { U; if (a < 1 || a > NSIG || d != 8) return -EINVAL; struct ksigact n, o = cur->sh->a[a - 1]; if (b) { if (GET(n, b)) return -EFAULT; if (a == SIGKILL || a == SIGSTOP) return -EINVAL; n.mask &= ~(SBIT(SIGKILL) | SBIT(SIGSTOP)); cur->sh->a[a - 1] = n; } return c ? PUT(c, o) : 0; }
SYS(rt_sigprocmask) { U; u64 n, o = cur->mask; if (d != 8) return -EINVAL; if (b) { if (GET(n, b)) return -EFAULT; if (a == 0) cur->mask |= n; else if (a == 1) cur->mask &= ~n; else if (a == 2) cur->mask = n; else return -EINVAL; cur->mask &= ~(SBIT(SIGKILL) | SBIT(SIGSTOP)); } return c ? PUT(c, o) : 0; }
SYS(rt_sigreturn) { U; return sig_return(cur->regs); }
SYS(rt_sigpending) { U; u64 v = (cur->pending | CUR->pending) & cur->mask; return PUT(a, v); }
SYS(rt_sigsuspend) { U; u64 m; if (GET(m, a)) return -EFAULT; cur->savedmask = cur->mask; cur->mask = m & ~(SBIT(SIGKILL) | SBIT(SIGSTOP)); cur->restoremask = 1; while (!sig_waiting(cur)) sleep_on(0, FOREVER); return -EINTR; }
SYS(pause) { U; while (!sig_waiting(cur)) sleep_on(0, FOREVER); return -EINTR; }
int sig_take(struct task *t, u64 set, struct siginfo *si);
SYS(rt_sigtimedwait) { U; u64 m, dl = FOREVER; tspec t; struct siginfo si; if (GET(m, a)) return -EFAULT; if (c) { if (GET(t, c)) return -EFAULT; dl = now_ns() + ns_of(&t); } for (;;) { int n = sig_take(cur, m, &si); if (n) { if (b && copy_out((u64)b, &si, 128)) return -EFAULT; return n; } int r = sleep_on(&cur->dummyq, dl); if (r == -ETIMEDOUT) return -EAGAIN; if (r) { n = sig_take(cur, m, &si); if (n) { if (b) copy_out((u64)b, &si, 128); return n; } return -EINTR; } } }
SYS(sigaltstack) { U; struct { u64 sp; u32 fl, pad; u64 sz; } n, o = { cur->alt_sp, cur->alt_sz ? 0 : 2, 0, cur->alt_sz }; u64 sp = cur->regs->rsp; int on = cur->alt_sz && sp > cur->alt_sp && sp <= cur->alt_sp + cur->alt_sz; if (on) o.fl = 1; if (a) { if (GET(n, a)) return -EFAULT; if (on) return -EPERM; if (n.fl & 2) { cur->alt_sp = cur->alt_sz = 0; cur->alt_fl = 2; } else { if (n.sz < 2048) return -ENOMEM; cur->alt_sp = n.sp; cur->alt_sz = n.sz; cur->alt_fl = 0; } } return b ? PUT(b, o) : 0; }

// ---- time
static u64 clk(int c) { switch (c) { case 0: case 5: case 8: case 11: return wall_ns(); case 2: { u64 s = CUR->utime + CUR->stime; for (struct task *t = CUR->threads; t; t = t->tnext) s += t->utime + t->stime; return s; } case 3: return cur->utime + cur->stime; default: if (c < 0) { struct task *t = task_find(~(c >> 3)); if (t && t->p) return c & 4 ? t->utime + t->stime : t->p->utime + t->utime + t->stime; } return now_ns(); } }
static void tput(u64 n, tspec *t) { t->sec = n / 1000000000; t->nsec = n % 1000000000; }
SYS(clock_gettime) { U; tspec t; if (a > 11) return -EINVAL; tput(clk((int)a), &t); return PUT(b, t); }
SYS(clock_getres) { U; tspec t = { 0, 1 }; return b ? PUT(b, t) : 0; }
extern int g_rtc_local; void rtc_put(u64 ns); static void now_its(u64 ns) { static u64 put; u64 was = wall_ns(), n = now_ns(); i64 d = (i64)(ns - was); wall_set(ns); if (d > 500000000 || d < -500000000 || n - put > 3600000000000ull) { put = n; rtc_put(ns); } }
SYS(clock_settime) { U; tspec t; if (CUR->euid) return -EPERM; if (a) return -EINVAL; if (GET(t, b)) return -EFAULT; now_its(ns_of(&t)); return 0; }
SYS(gettimeofday) { U; u64 n = wall_ns(), v[2] = { n / 1000000000, n % 1000000000 / 1000 }; return a ? copy_out((u64)a, v, 16) : 0; }
// No time but a time zone means: the clock on the board was local all along. That counts once.
SYS(settimeofday) {
    U; u64 v[2]; i32 z[2]; if (CUR->euid) return -EPERM;
    if (!a) { if (!b) return 0; if (GET(z, b)) return -EFAULT; if (z[0] < -900 || z[0] > 900) return -EINVAL; if (!g_rtc_local) wall_set(wall_ns() + (u64)((i64)z[0] * 60000000000ll)); g_rtc_local = 1; return 0; }
    if (copy_in(v, (u64)a, 16)) return -EFAULT; now_its(v[0] * 1000000000 + v[1] * 1000); return 0;
}
SYS(time) { U; long n = (long)(wall_ns() / 1000000000); if (a && PUT(a, n)) return -EFAULT; return n; }
static long naps(u64 dl, u64 rem) { cur->until = dl = cur->redo ? cur->redo : dl; for (;;) { int r = sleep_on(0, dl); if (r == -ETIMEDOUT) return 0; if (r) { if (rem) { tspec t; u64 n = now_ns(); tput(dl > n ? dl - n : 0, &t); if (PUT(rem, t)) return -EFAULT; } return -EINTR; } } }
SYS(nanosleep) { U; tspec t; if (GET(t, a)) return -EFAULT; if (t.nsec > 999999999 || (i64)t.sec < 0) return -EINVAL; return naps(now_ns() + ns_of(&t), (u64)b); }
SYS(clock_nanosleep) { U; tspec t; if (GET(t, c)) return -EFAULT; if (t.nsec > 999999999 || (i64)t.sec < 0) return -EINVAL; u64 n = ns_of(&t); if (b & 1) { if (a == 0) { u64 w = wall_ns(); n = n > w ? now_ns() + n - w : 0; } return naps(n, 0) ; } return naps(now_ns() + n, (u64)d); }
static void it_fire(struct timer *t) { struct proc *p = container_of(t, struct proc, itimer); if (p->it_int) { p->it_next += p->it_int; timer_add(t, p->it_next); } else p->it_next = 0; sig_send_proc(p, SIGALRM, 0); }
SYS(setitimer) { U; u64 v[4], o[4]; if (a) return 0; u64 n = now_ns(), l = CUR->it_next > n ? CUR->it_next - n : 0; o[0] = CUR->it_int / 1000000000; o[1] = CUR->it_int % 1000000000 / 1000; o[2] = l / 1000000000; o[3] = l % 1000000000 / 1000; if (b) { if (copy_in(v, (u64)b, 32)) return -EFAULT; timer_del(&CUR->itimer); CUR->itimer.fn = it_fire; CUR->it_int = v[0] * 1000000000 + v[1] * 1000; u64 x = v[2] * 1000000000 + v[3] * 1000; CUR->it_next = x ? n + x : 0; if (x) timer_add(&CUR->itimer, CUR->it_next); } return c ? copy_out((u64)c, o, 32) : 0; }
SYS(getitimer) { U; return s_setitimer(a, 0, b, 0, 0, 0); }
SYS(alarm) { U; u64 n = now_ns(), l = CUR->it_next > n ? (CUR->it_next - n + 999999999) / 1000000000 : 0; timer_del(&CUR->itimer); CUR->itimer.fn = it_fire; CUR->it_int = 0; CUR->it_next = a ? n + (u64)a * 1000000000 : 0; if (a) timer_add(&CUR->itimer, CUR->it_next); return (long)l; }
SYS(times) { U; u64 st = CUR->stime; for (struct task *t = CUR->threads; t; t = t->tnext) st += t->stime; u64 v[4] = { (clk(2) - st) / 10000000, st / 10000000, CUR->cutime / 10000000, CUR->cstime / 10000000 }; if (a && copy_out((u64)a, v, 32)) return -EFAULT; return (long)(now_ns() / 10000000); }
SYS(getrusage) { U; u64 v[18] = { 0 }; int kids = (int)a == -1; u64 ut = kids ? CUR->cutime : CUR->utime, st = kids ? CUR->cstime : CUR->stime; if (!kids) for (struct task *t = CUR->threads; t; t = t->tnext) { ut += t->utime; st += t->stime; } v[0] = ut / 1000000000; v[1] = ut / 1000 % 1000000; v[2] = st / 1000000000; v[3] = st / 1000 % 1000000; v[4] = cur->mm->rss * 4; v[8] = CUR->minflt; return copy_out((u64)b, v, 144); }

// ---- waiting for things
struct pfds { int fd; u16 ev, rev; };
long do_poll(struct pfds *v, int n, u64 dl);
long ep_wait(int efd, u64 out, int max, u64 dl);
static long pollu(long a, long n, u64 dl) { if (n < 0 || n > 65536) return -EINVAL; struct pfds few[32], *v = n > 32 ? kmalloc((u64)n * 8) : few; long r = -EFAULT; if (!copy_in(v, (u64)a, (u64)n * 8)) { r = do_poll(v, (int)n, dl); if (r >= 0 && copy_out((u64)a, v, (u64)n * 8)) r = -EFAULT; } if (v != few) kfree(v); return r; }
static long tmpmask(long u, long sz) { if (!u) return 0; u64 m; if (sz != 8 || GET(m, u)) return -EFAULT; cur->savedmask = cur->mask; cur->mask = m & ~(SBIT(SIGKILL) | SBIT(SIGSTOP)); cur->restoremask = 1; return 0; }
static long unmask(long r) { if (cur->restoremask && r != -EINTR) { cur->restoremask = 0; cur->mask = cur->savedmask; } return r; }
SYS(poll) { U; return pollu(a, b, (int)c < 0 ? FOREVER : now_ns() + (u64)(int)c * 1000000); }
SYS(ppoll) { U; tspec t; u64 dl = FOREVER; if (c) { if (GET(t, c)) return -EFAULT; dl = now_ns() + ns_of(&t); } long r = tmpmask(d, e); return r ? r : unmask(pollu(a, b, dl)); }
static long sel(long n, long rs, long ws, long es, u64 dl) {
    if (n < 0 || n > 65536) return -EINVAL; u64 by = (u64)(n + 63) / 64 * 8; u8 *b = kzalloc(by * 6 + 8); long uu[3] = { rs, ws, es }, r = -EFAULT; static const u16 want[3] = { POLLIN, POLLOUT, POLLPRI }; static const u16 got[3] = { POLLIN | POLLHUP | POLLERR, POLLOUT | POLLERR, POLLPRI };
    for (int k = 0; k < 3; k++) if (uu[k] && copy_in(b + by * (u64)k, (u64)uu[k], by)) { kfree(b); return r; }
    struct pfds *v = kmalloc((u64)n * 8 + 8); int c = 0;
    for (int i = 0; i < n; i++) { u16 ev = 0; for (int k = 0; k < 3; k++) if (b[by * (u64)k + (u64)i / 8] >> (i & 7) & 1) ev |= want[k]; if (ev) v[c++] = (struct pfds){ i, ev, 0 }; }
    r = do_poll(v, c, dl);
    if (r >= 0) { r = 0; for (int i = 0; i < c; i++) { if (v[i].rev & POLLNVAL) { r = -EBADF; break; } for (int k = 0; k < 3; k++) if ((v[i].ev & want[k]) && (v[i].rev & got[k])) { b[by * (u64)(k + 3) + (u64)v[i].fd / 8] |= (u8)(1 << (v[i].fd & 7)); r++; } } if (r >= 0) for (int k = 0; k < 3; k++) if (uu[k] && copy_out((u64)uu[k], b + by * (u64)(k + 3), by)) r = -EFAULT; }
    kfree(v); kfree(b); return r;
}
SYS(select) { U; u64 v[2], dl = FOREVER; if (e) { if (copy_in(v, (u64)e, 16)) return -EFAULT; dl = now_ns() + v[0] * 1000000000 + v[1] * 1000; } return sel(a, b, c, d, dl); }
SYS(pselect6) { U; tspec t; u64 dl = FOREVER, m[2] = { 0, 8 }; if (e) { if (GET(t, e)) return -EFAULT; dl = now_ns() + ns_of(&t); } if (f && copy_in(m, (u64)f, 16)) return -EFAULT; long r = tmpmask((long)m[0], (long)m[1]); return r ? r : unmask(sel(a, b, c, d, dl)); }
SYS(epoll_wait) { U; return ep_wait((int)a, (u64)b, (int)c, (int)d < 0 ? FOREVER : now_ns() + (u64)(int)d * 1000000); }
SYS(epoll_pwait) { U; long r = tmpmask(e, f); return r ? r : unmask(s_epoll_wait(a, b, c, d, 0, 0)); }
SYS(epoll_pwait2) { U; tspec t; u64 dl = FOREVER; if (d) { if (GET(t, d)) return -EFAULT; dl = now_ns() + ns_of(&t); } long r = tmpmask(e, f); return r ? r : unmask(ep_wait((int)a, (u64)b, (int)c, dl)); }
long sys_epoll_create1(int), sys_epoll_ctl(int, int, int, u64), sys_eventfd2(u64, int), sys_timerfd_create(int, int), sys_timerfd_settime(int, int, u64, u64), sys_timerfd_gettime(int, u64), sys_signalfd4(int, u64, u64, int);
long sys_inotify_init1(int), inotify_add(int, const char *, u32), sys_inotify_rm_watch(int, int), sys_timer_create(int, u64, u64), sys_timer_settime(int, int, u64, u64), sys_timer_gettime(int, u64), sys_timer_delete(int);
SYS(epoll_create) { U; return sys_epoll_create1(0); } SYS(epoll_create1) { U; if (ODD(a, O_CLOEXEC)) return -EINVAL; return sys_epoll_create1((int)a); } SYS(epoll_ctl) { U; return sys_epoll_ctl((int)a, (int)b, (int)c, (u64)d); }
SYS(eventfd) { U; return sys_eventfd2((u64)a, 0); } SYS(eventfd2) { U; if (ODD(b, O_CLOEXEC | O_NONBLOCK | 1)) return -EINVAL; return sys_eventfd2((u64)a, (int)b); }
SYS(timerfd_create) { U; if (ODD(b, O_CLOEXEC | O_NONBLOCK)) return -EINVAL; return sys_timerfd_create((int)a, (int)b); } SYS(timerfd_settime) { U; return sys_timerfd_settime((int)a, (int)b, (u64)c, (u64)d); } SYS(timerfd_gettime) { U; return sys_timerfd_gettime((int)a, (u64)b); }
SYS(signalfd) { U; return sys_signalfd4((int)a, (u64)b, (u64)c, 0); } SYS(signalfd4) { U; if (ODD(d, O_CLOEXEC | O_NONBLOCK)) return -EINVAL; return sys_signalfd4((int)a, (u64)b, (u64)c, (int)d); }
SYS(inotify_init) { U; return sys_inotify_init1(0); } SYS(inotify_init1) { U; if (ODD(a, O_CLOEXEC | O_NONBLOCK)) return -EINVAL; return sys_inotify_init1((int)a); } SYS(inotify_rm) { U; return sys_inotify_rm_watch((int)a, (int)b); }
SYS(inotify_add) { U; PATH(p, b); return inotify_add((int)a, p, (u32)c); }
SYS(timer_create) { U; return sys_timer_create((int)a, (u64)b, (u64)c); } SYS(timer_settime) { U; return sys_timer_settime((int)a, (int)b, (u64)c, (u64)d); } SYS(timer_gettime) { U; return sys_timer_gettime((int)a, (u64)b); } SYS(timer_delete) { U; return sys_timer_delete((int)a); }
SYS(pipe2) { U; struct file *r, *w; if (ODD(b, O_CLOEXEC | O_NONBLOCK | O_DIRECT)) return -EINVAL; pipe_make(&r, &w, (u32)b & O_NONBLOCK); int v[2]; v[0] = fd_install(r, 0, !!(b & O_CLOEXEC)); if (v[0] < 0) { file_put(w); return v[0]; } v[1] = fd_install(w, 0, !!(b & O_CLOEXEC)); if (v[1] < 0) { fd_close(v[0]); return v[1]; } return PUT(a, v); }
SYS(pipe) { U; return s_pipe2(a, 0, 0, 0, 0, 0); }
SYS(futex) { U; return do_futex((u64)a, (int)b, (u32)c, (u64)d, (u64)e, (u32)f); }
struct file *pidfd_file(struct proc *p, int tid, u32 fl); int pidfd_who(struct file *f, struct proc **p, struct task **t);
SYS(setns) { U; FD(g, a); return do_setns(g, (int)b); }
// 0x80 asks for one thread, and nothing but that thread
SYS(pidfd_open) {
    U; if (a <= 0 || b & ~(0x80l | O_NONBLOCK)) return -EINVAL;
    struct proc *p = proc_see((int)a); struct task *t = task_see((int)a); if (!p && !t) return -ESRCH;
    if (b & 0x80) return fd_install(t ? pidfd_file(t->p, t->tid, (u32)b) : pidfd_file(p, p->pid, (u32)b), 0, 1);
    return p ? fd_install(pidfd_file(p, 0, (u32)b), 0, 1) : -EINVAL;
}
// flags: 0 whatever the pidfd is about, 1 the thread, 2 everybody in there, 4 the whole group
SYS(pidfd_send_signal) {
    U; if (d != 0 && d != 1 && d != 2 && d != 4) return -EINVAL; if (b < 0 || b > NSIG) return -EINVAL;
    FD(g, a); struct proc *p; struct task *t; int k = pidfd_who(g, &p, &t), n = (int)b; if (k < 0) return k;
    struct siginfo si = { .signo = n, .code = k && d < 2 ? -6 : 0 }; si.k.pid = CUR->pid; si.k.uid = CUR->uid;
    if (c) { if (copy_in(&si, (u64)c, 128)) return -EFAULT; if (si.signo != n) return -EINVAL; if ((si.code >= 0 || si.code == -6) && p != CUR) return -EPERM; if (CUR->ns) si.k.pid = CUR->pid; }
    if (d == 4) return kill_g(-p->pgid, n);
    if (CUR->euid && CUR->euid != p->uid && CUR->uid != p->uid) return -EPERM;
    if (d == 1 && !t && !(t = p->leader ? p->leader : p->threads)) return -ESRCH;
    if (t && d != 2) sig_send_task(t, n, &si); else sig_send_proc(p, n, &si);
    return 0;
}
// A file somebody else has open, for the ones who may look inside them anyway
SYS(pidfd_getfd) {
    U; if (c) return -EINVAL; FD(g, a); struct proc *p; struct task *t; int k = pidfd_who(g, &p, &t); if (k < 0) return k;
    if (!t && !(t = p->leader ? p->leader : p->threads)) return -ESRCH; if (!can_peek(p)) return -EPERM; if (!t->fd) return -ESRCH;
    struct file *h = fd_grab(t->fd, (int)b); return h ? fd_install(h, 0, 1) : -EBADF;
}

// ---- the machine
char g_host[65] = "thunder";
SYS(uname) { U; char u[390]; memset(u, 0, 390); strcpy(u, "Linux"); strcpy(u + 65, CUR->uts ? CUR->uts->n : g_host); strcpy(u + 130, "6.12.0-thunder"); strcpy(u + 195, "#1 SMP ThunderOS boltkernel"); strcpy(u + 260, "x86_64"); strcpy(u + 325, "(none)"); return copy_out((u64)a, u, 390); }
SYS(sethostname) { U; if (CUR->un ? !CUR->uts || !ns_cap(21) : CUR->euid) return -EPERM; if (b < 0 || b > 64) return -EINVAL; char t[65] = { 0 }; if (copy_in(t, (u64)a, (u64)b)) return -EFAULT; memcpy(CUR->uts ? CUR->uts->n : g_host, t, 65); return 0; }
SYS(sysinfo) { U; struct { i64 up; u64 ld[3], tr, fr, sh, bu, ts, fs; u16 np, pad; u32 pad2; u64 th, fh; u32 un; char p[4]; } s; memset(&s, 0, sizeof s); s.up = (i64)(now_ns() / 1000000000); s.tr = g_total_pages << 12; s.fr = g_free_pages << 12; s.bu = g_cache_pages << 12; s.un = 1; for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) s.np++; return copy_out((u64)a, &s, 112); }
SYS(getrandom) { U; if (ODD(c, 7)) return -EINVAL; u8 k[256]; u64 n = (u64)b, o = 0; while (o < n) { u64 m = MIN(n - o, 256ull); krand_bytes(k, m); if (copy_out((u64)a + o, k, m)) return -EFAULT; o += m; } return b; }
SYS(sched_yield) { U; sched_yield_now(); return 0; }
SYS(sched_getaffinity) { U; u64 m[2] = { g_ncpu >= 64 ? ~0ull : (1ull << g_ncpu) - 1, 0 }; if (b < 8) return -EINVAL; u64 n = MIN((u64)b, 16ull) & ~7ull; return copy_out((u64)c, m, n) ? -EFAULT : (long)n; }
SYS(getcpu) { U; u32 c0 = (u32)cpu()->id, z = 0; if (a) PUT(a, c0); if (b) PUT(b, z); return 0; }
SYS(getpriority) { U; return 20 - cur->nice; } SYS(setpriority) { U; if (a == 0) { struct task *t = b ? task_see((int)b) : cur; if (!t) return -ESRCH; if (c < t->nice && CUR->euid) return -EACCES; t->nice = (int)MAX(-20l, MIN(19l, c)); } return 0; }
SYS(sched_getparam) { U; int z = 0; return PUT(b, z); } SYS(prio_max) { U; return a == 1 || a == 2 ? 99 : 0; } SYS(prio_min) { U; return a == 1 || a == 2 ? 1 : 0; }
SYS(sched_getattr) { U; u32 k[14] = { 56 }; k[4] = (u32)cur->nice; return copy_out((u64)b, k, MIN((u64)c, 56ull)); }
SYS(rr_interval) { U; tspec t = { 0, 4000000 }; return PUT(b, t); }
static long rlim(struct proc *p, long w, long nw, long old) { if (w < 0 || w > 15) return -EINVAL; u64 v[2]; if (nw && copy_in(v, (u64)nw, 16)) return -EFAULT; if (old && copy_out((u64)old, p->rlim[w], 16)) return -EFAULT; if (nw) { if (v[0] > v[1]) return -EINVAL; if (v[1] > p->rlim[w][1] && CUR->euid) return -EPERM; p->rlim[w][0] = v[0]; p->rlim[w][1] = v[1]; } return 0; }
SYS(getrlimit) { U; return rlim(CUR, a, 0, b); } SYS(setrlimit) { U; return rlim(CUR, a, b, 0); }
SYS(prlimit64) { U; struct proc *p = a ? proc_see((int)a) : CUR; if (p && p != CUR && CUR->euid && CUR->euid != p->uid) return -EPERM; return p ? rlim(p, b, c, d) : -ESRCH; }
void power_off(void); void power_reset(void);
SYS(reboot) { U; if (CUR->euid) return -EPERM; if ((u32)c == 0x4321FEDC || (u32)c == 0xCDEF0123) { vfs_sync(); power_off(); } if ((u32)c == 0x01234567) { vfs_sync(); power_reset(); } return 0; }
SYS(syslog) { U; if (a == 10) return 131072; if (a == 3 || a == 4 || a == 2) { if (c < 0) return -EINVAL; u64 n = 131072; char *k = kmalloc(n); klog_read(k, &n); u64 m = MIN(n, (u64)c); long r = copy_out((u64)b, k + (n - m), m) ? -EFAULT : (long)m; kfree(k); return r; } return 0; }
SYS(capset) { U; u32 v[6]; if (b && copy_in(v, (u64)b, 24)) return -EFAULT;
    if (b && CUR->un) { u64 e = v[0] | (u64)v[3] << 32, p = v[1] | (u64)v[4] << 32; if (p & ~CUR->cap[1] || e & ~p) return -EPERM; CUR->cap[0] = e; CUR->cap[1] = p; return 0; }
    if (b && !(v[0] & 0xC0)) CUR->capk = 0; return 0; }
SYS(capget) { U; u32 v[6]; u32 m = PRIV ? ~0u : 0; v[0] = m; v[1] = m; v[2] = 0; v[3] = m & 0x1FF; v[4] = m & 0x1FF; v[5] = 0; if (CUR->un) { v[0] = (u32)CUR->cap[0]; v[1] = (u32)CUR->cap[1]; v[3] = (u32)(CUR->cap[0] >> 32); v[4] = (u32)(CUR->cap[1] >> 32); } u32 h[2]; if (GET(h, a)) return -EFAULT; if (h[0] != 0x20080522 && h[0] != 0x20071026) { h[0] = 0x20080522; PUT(a, h[0]); return b ? -EINVAL : 0; } return b ? copy_out((u64)b, v, 24) : 0; }
static long peek(int pid, long lv, long ln, long rv, long rn, int wr) {
    struct proc *p = proc_see(pid); if (!p || !p->threads || !p->threads->mm) return -ESRCH; if (!can_peek(p)) return -EPERM; struct mm *m = p->threads->mm; m->ref++;
    struct iov lk[64], rk[64]; struct uio lu, ru; long r = uio_user(&lu, lk, 64, (u64)lv, (int)ln); if (!r) r = uio_user(&ru, rk, 64, (u64)rv, (int)rn);
    long done = 0; if (!r) for (long i = 0; i < rn; i++) for (u64 o = 0; o < rk[i].len;) { u64 va = rk[i].base + o, n = MIN(PG_SZ - (va & 4095), rk[i].len - o); struct page *pg = mm_page(m, va, wr); if (!pg) goto end; char *at = (char *)pg_va(pg) + (va & 4095); long k = wr ? uio_get(&lu, at, n) : uio_put(&lu, at, n); pg_put(pg); if (k <= 0) goto end; done += k; o += (u64)k; }
end: mm_put(m); return r ? r : done ? done : lu.left ? -EFAULT : 0;
}
SYS(vm_readv) { U; return peek((int)a, b, c, d, e, 0); } SYS(vm_writev) { U; return peek((int)a, b, c, d, e, 1); }

// ---- sockets live in sock.c
#define SK(n) long sk_##n(A);
SK(socket) SK(connect) SK(accept) SK(sendto) SK(recvfrom) SK(sendmsg) SK(recvmsg) SK(shutdown) SK(bind) SK(listen) SK(getsockname) SK(getpeername) SK(socketpair) SK(setsockopt) SK(getsockopt) SK(accept4) SK(recvmmsg) SK(sendmmsg)

typedef long (*sysfn)(A);
SYS(personality) { U; u32 o = CUR->persona; if ((u32)a != 0xFFFFFFFF) CUR->persona = (u32)a; return o; }
SYS(ptrace) { U; return do_ptrace((int)a, (int)b, (u64)c, (u64)d); }
static const sysfn tab[470] = {
    [0] = s_read, s_write, s_open, s_close, s_stat, s_fstat, s_lstat, s_poll, s_lseek, s_mmap, s_mprotect, s_munmap, s_brk, s_rt_sigaction, s_rt_sigprocmask, s_rt_sigreturn, s_ioctl, s_pread, s_pwrite, s_readv, s_writev, s_access, s_pipe, s_select, s_sched_yield, s_mremap, s_msync, s_mincore, s_madvise, s_shmget, s_shmat, s_shmctl, s_dup, s_dup2, s_pause, s_nanosleep, s_getitimer, s_alarm, s_setitimer, s_getpid,
    [40] = s_sendfile, sk_socket, sk_connect, sk_accept, sk_sendto, sk_recvfrom, sk_sendmsg, sk_recvmsg, sk_shutdown, sk_bind, sk_listen, sk_getsockname, sk_getpeername, sk_socketpair, sk_setsockopt, sk_getsockopt, s_clone, s_fork, s_vfork, s_execve, s_exit, s_wait4, s_kill, s_uname, s_semget, s_semop, s_semctl, s_shmdt,
    [72] = s_fcntl, s_flock, s_fsync, s_fdatasync, s_truncate, s_ftruncate, s_nosys, s_getcwd, s_chdir, s_fchdir, s_rename, s_mkdir, s_rmdir, s_creat, s_link, s_unlink, s_symlink, s_readlink, s_chmod, s_fchmod, s_chown, s_fchown, s_lchown, s_umask, s_gettimeofday, s_getrlimit, s_getrusage, s_sysinfo, s_times, s_ptrace, s_getuid, s_syslog, s_getgid, s_setuid, s_setgid, s_geteuid, s_getegid, s_setpgid, s_getppid, s_getpgrp, s_setsid, s_setreuid, s_setregid, s_getgroups, s_setgroups, s_setresuid, s_getresuid, s_setresgid, s_getresgid, s_getpgid, s_setfsuid, s_setfsuid, s_getsid, s_capget, s_capset, s_rt_sigpending, s_rt_sigtimedwait, s_rt_sigqueueinfo, s_rt_sigsuspend, s_sigaltstack, s_utime, s_mknod,
    [135] = s_personality, [137] = s_statfs, s_fstatfs, [140] = s_getpriority, s_setpriority, s_nop, s_sched_getparam, s_nop, s_nop, s_prio_max, s_prio_min, s_rr_interval, s_nop, s_nop, s_nop, s_nop,
    [155] = s_pivot_root, [157] = s_prctl, s_arch_prctl, [160] = s_setrlimit, s_chroot, s_sync, [164] = s_settimeofday, s_mount, s_umount, [169] = s_reboot, s_sethostname, s_nop,
    [186] = s_gettid, s_readahead, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_xattr, s_tkill, s_time, s_futex, s_nop, s_sched_getaffinity, s_set_thread_area,
    [213] = s_epoll_create, [217] = s_getdents64, s_set_tid_address, s_eperm, s_semop, s_fadvise, s_timer_create, s_timer_settime, s_timer_gettime, s_nop, s_timer_delete, s_clock_settime, s_clock_gettime, s_clock_getres, s_clock_nanosleep, s_exit_group, s_epoll_wait, s_epoll_ctl, s_tgkill, s_utimes,
    [247] = s_waitid, [251] = s_nop, s_nop, s_inotify_init, s_inotify_add, s_inotify_rm, [257] = s_openat, s_mkdirat, s_mknodat, s_fchownat, s_futimesat, s_newfstatat, s_unlinkat, s_renameat, s_linkat, s_symlinkat, s_readlinkat, s_fchmodat, s_faccessat, s_pselect6, s_ppoll, s_unshare, s_set_robust_list, s_get_robust_list, s_splice, [277] = s_nop,
    [280] = s_utimensat, s_epoll_pwait, s_signalfd, s_timerfd_create, s_eventfd, s_fallocate, s_timerfd_settime, s_timerfd_gettime, sk_accept4, s_signalfd4, s_eventfd2, s_epoll_create1, s_dup3, s_pipe2, s_inotify_init1, s_preadv, s_pwritev, s_rt_tgsigqueueinfo, [299] = sk_recvmmsg, [302] = s_prlimit64, [308] = s_setns, [306] = s_syncfs, sk_sendmmsg, [309] = s_getcpu, s_vm_readv, s_vm_writev, [314] = s_nop, s_sched_getattr, s_renameat2, s_seccomp, [318] = s_getrandom, s_memfd_create, [322] = s_execveat, [326] = s_copy_file_range, s_preadv, s_pwritev,
    [332] = s_statx, [424] = s_pidfd_send_signal, [434] = s_pidfd_open, s_clone3, s_close_range, s_openat2, [438] = s_pidfd_getfd, s_faccessat2, [441] = s_epoll_pwait2, [452] = s_fchmodat2, [462] = s_mseal,
};
int g_trace;
long sys_dispatch(struct registers *r) {
    u64 n = r->rax;
    cur->lastsys = n;
    if (n >= ARRLEN(tab) || !tab[n]) {
        static u8 seen[64]; if (n < 512 && !(seen[n / 8] >> (n & 7) & 1)) { seen[n / 8] |= (u8)(1 << (n & 7)); if (n != 334 && n != 317 && n != 324 && n != 430 && n != 449) kprintf("[%d %s] no syscall %lu\n", cur->tid, cur->comm, n); }
        return -ENOSYS;
    }
    extern int g_ktrace; void ktrace_in(struct registers *), ktrace_out(struct registers *, u64, long); if (g_ktrace) ktrace_in(r);
    n = below(n, ARRLEN(tab)); long v = tab[n]((long)r->rdi, (long)r->rsi, (long)r->rdx, (long)r->r10, (long)r->r8, (long)r->r9);
    if (g_ktrace) ktrace_out(r, n, v);
    if (g_trace > 3) kprintf("[%d %s] sys %lu(%lx %lx %lx) = %ld\n", cur->tid, cur->comm, n, r->rdi, r->rsi, r->rdx, v);
    return v;
}
