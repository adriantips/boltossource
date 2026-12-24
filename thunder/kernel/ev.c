// The files that are really events: pipes, epoll, eventfd, timerfd, signalfd, inotify, pidfd.
#include "k.h"

static struct inode *anon_inode(u32 mode) { static struct sb s = { .type = "anon_inodefs", .dev = 6 }; return inode_new(&s, mode, 0, 0); }
struct file *anon_file(const char *name, const struct fops *op, void *priv, u32 fl) {
    struct inode *i = anon_inode(0600); i->ref = 2;
    struct file *f = file_new(i, d_attach(0, name, i), op, fl);
    f->priv = priv; return f;
}

// ---- pipes
#define PBUF 65536u
// Everything in here is guarded by l, not by the big lock. Sleepers of our own hang off rs and ws. rq and wq are for poll and epoll, which do live under the big one, and `seen` says somebody has ever looked that way.
struct nap { struct nap *next; struct task *t; volatile int woken; };
struct pipe { u8 *b; u32 h, t; int rd, wr; struct waitq rq, wq; int refs; u32 rgen, wgen; int anon, seen; lk_t l; struct nap *rs, *ws; };
static struct pipe *pipe_new(void) { struct pipe *p = kzalloc(sizeof *p); p->b = pg_va(alloc_pages(4, 0)); return p; }
static void pipe_free(struct pipe *p) { free_pages(va_pg(p->b), 4); kfree(p); }
static struct pipe *PP(struct file *f) { return f->i->pipe; }
static void rise(struct nap **q) { while (*q) { struct nap *n = *q; *q = n->next; struct task *t = n->t; __atomic_store_n(&n->woken, 1, __ATOMIC_SEQ_CST); sched_wake(t); } }
static int nap(struct pipe *p, struct nap **q) {     // comes in with l, leaves without
    struct nap n = { *q, cur, 0 }; *q = &n; ulk(&p->l);
    int r = doze(&n.woken, FOREVER);
    lk(&p->l); for (struct nap **x = q; *x; x = &(*x)->next) if (*x == &n) { *x = n.next; break; }
    ulk(&p->l); return r;
}
static void tell(struct waitq *q, u32 ev) { int big = bkl_mine(); if (!big) { bkl_lock(); cur->tail = 1; } wq_wake(q, ev); if (!big) bkl_unlock(); }
static long pipe_rd(struct file *f, struct uio *u, u64 *pos) {
    struct pipe *p = PP(f); long d = 0; (void)pos;
    if (!u->left) return 0;
    for (;;) {
        int stuck = 0; lk(&p->l);
        while (p->h != p->t && u->left) {
            u32 o = p->t % PBUF, n = MIN(MIN(p->h - p->t, PBUF - o), (u32)MIN(u->left, 16384u)); long r = uio_dry(u, p->b + o, n, 0);
            p->t += (u32)r; d += r; if (r < (long)n) { stuck = 1; break; }
        }
        if (d) rise(&p->ws);
        int seen = p->seen;
        if (stuck) {      // the page isn't there yet. Touch it without the lock, then go on
            ulk(&p->l);
            if (!uio_ready(u, 1, 0)) continue;
            if (!d) return -EFAULT;
        } else if (d) ulk(&p->l);
        if (d) { if (seen) tell(&p->wq, POLLOUT); return d; }
        if (!p->wr) { ulk(&p->l); return 0; }
        if (f->flags & O_NONBLOCK) { ulk(&p->l); return -EAGAIN; }
        int r = nap(p, &p->rs); if (r) return r;
    }
}
static long pipe_wr(struct file *f, struct uio *u, u64 *pos) {
    struct pipe *p = PP(f); long d = 0, said = 0; (void)pos; u64 whole = u->left <= 4096 ? u->left : 1;
    if (!u->left) return 0;
    for (;;) {
        int stuck = 0; lk(&p->l);
        if (!p->rd) { ulk(&p->l); if (d) return d; int big = bkl_mine(); if (!big) bkl_lock(); cur->tail = 1; sig_send_task(cur, SIGPIPE, 0); if (!big) bkl_unlock(); return -EPIPE; }
        if (PBUF - (p->h - p->t) >= whole) while (p->h - p->t < PBUF && u->left) {
            u32 o = p->h % PBUF, n = MIN(MIN(PBUF - (p->h - p->t), PBUF - o), (u32)MIN(u->left, 16384u)); u32 h = p->h; long r = uio_dry(u, p->b + o, n, 1);
            // Small writes go in whole or not at all. A page that isn't there would split one, so take back what we did.
            if (r < (long)n) { stuck = 1; if (whole > 1 && r) { u->left += (u64)r; while ((u64)r > u->off) { r -= (long)u->off; u->off = u->v[--u->i].len; } u->off -= (u64)r; r = 0; } }
            p->h = h + (u32)r; d += r; if (r) whole = 1;
            if (stuck) break;
        }
        if (d) rise(&p->rs);
        int seen = p->seen, full = !stuck && u->left;
        if (stuck) {
            ulk(&p->l);
            if (!uio_ready(u, whole, 1)) continue;
            if (!d) return -EFAULT;
        } else if (!full || (f->flags & O_NONBLOCK) || (seen && said != d)) ulk(&p->l);
        if (seen && said != d) { said = d; tell(&p->rq, POLLIN); if (full && !(f->flags & O_NONBLOCK) && !stuck) continue; }
        if (!full) return d;
        if (f->flags & O_NONBLOCK) return d ? d : -EAGAIN;
        int r = nap(p, &p->ws); if (r) return d ? d : r;
    }
}
static u32 pipe_poll(struct file *f, struct waitq **q) {
    struct pipe *p = PP(f); u32 m = 0; int acc = f->flags & O_ACC; lk(&p->l); p->seen = 1;
    if (acc != O_WRONLY) { q[0] = &p->rq; if (p->h != p->t) m |= POLLIN; if (!p->wr && p->wgen) m |= POLLHUP; }
    if (acc) { q[acc == O_RDWR] = &p->wq; if (PBUF - (p->h - p->t) >= 4096) m |= POLLOUT; if (!p->rd) m |= POLLERR; }
    ulk(&p->l); return m;
}
static void pipe_close(struct file *f) {
    struct pipe *p = PP(f); int acc = f->flags & O_ACC; lk(&p->l);
    if (acc != O_WRONLY) p->rd--;
    if (acc) p->wr--;
    rise(&p->rs); rise(&p->ws); ulk(&p->l);
    wq_wake(&p->rq, POLLIN | POLLHUP); wq_wake(&p->wq, POLLOUT | POLLERR);
    if (!p->rd && !p->wr && !--p->refs) { f->i->pipe = 0; pipe_free(p); }
}
// read and write of a pipe, straight from the front door.
static const struct fops pipe_fops;
int pp_quick(struct registers *r, long *out) {
    int wr = r->rax == 1; struct file *f; struct iov v; struct uio u; u64 pos = 0;
    if ((long)r->rdx < 0 || !uok(r->rsi, r->rdx) || !(f = fd_grab(cur->fd, (int)r->rdi))) return 0;
    int ok = f->op == &pipe_fops && !(f->flags & O_PATH) && (f->flags & O_ACC) != (wr ? 0u : O_WRONLY);
    if (ok) { uio_one(&u, &v, (void *)r->rsi, MIN(r->rdx, 0x7FFFF000ull), 0); *out = wr ? pipe_wr(f, &u, &pos) : pipe_rd(f, &u, &pos); }
    file_put(f); return ok;
}
static long pipe_ioctl(struct file *f, u32 c, u64 a) { if (c == 0x541B) { int n = (int)(PP(f)->h - PP(f)->t); return PUT(a, n); } return -ENOTTY; }
static const struct fops pipe_fops = { .read = pipe_rd, .write = pipe_wr, .poll = pipe_poll, .close = pipe_close, .ioctl = pipe_ioctl };
int pipe_make(struct file **r, struct file **w, u32 fl) {
    struct inode *i = anon_inode(S_IFIFO | 0600); struct pipe *p = pipe_new();
    i->pipe = p; p->rd = p->wr = 1; p->refs = 1; p->anon = 1; p->wgen = p->rgen = 1; i->ref = 4;
    *r = file_new(i, d_attach(0, "pipe:", i), &pipe_fops, fl); *w = file_new(i, d_attach(0, "pipe:", i), &pipe_fops, fl | O_WRONLY);
    return 0;
}
// Named ones find their pipe through the inode, and wait for company when opened.
static long fifo_enter(struct file *f) {
    struct inode *i = f->i; int acc = f->flags & O_ACC;
    if (!i->pipe) i->pipe = pipe_new();
    struct pipe *p = i->pipe;
    if (acc == O_WRONLY && (f->flags & O_NONBLOCK) && !p->rd) return -ENXIO;
    if (!p->rd && !p->wr) p->refs = 1;
    lk(&p->l); if (acc != O_WRONLY) { p->rd++; p->rgen++; } if (acc) { p->wr++; p->wgen++; } ulk(&p->l);
    if (acc != O_WRONLY) wq_wake(&p->wq, 1);
    if (acc) wq_wake(&p->rq, 1);
    f->op = &pipe_fops;
    if ((f->flags & O_NONBLOCK) || p->anon) return 0;      // /dev/fd/N of a plain pipe never waits
    u32 g = acc == O_WRONLY ? p->rgen : p->wgen; int r = 0;
    if (acc == O_WRONLY) { while (!p->rd && p->rgen == g && !r) r = sleep_on(&p->wq, FOREVER); }
    else if (acc == 0) { while (!p->wr && p->wgen == g && !r) r = sleep_on(&p->rq, FOREVER); }
    return r;
}
const struct fops fifo_fops = { 0 };
long fifo_open(struct file *f) { return f->op == &fifo_fops ? fifo_enter(f) : 0; }

// ---- eventfd
struct evfd { u64 v; int sem; struct waitq q; };
static long ev_rd(struct file *f, struct uio *u, u64 *pos) {
    struct evfd *e = f->priv; (void)pos;
    if (u->left < 8) return -EINVAL;
    while (!e->v) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&e->q, FOREVER); if (r) return r; }
    u64 v = e->sem ? 1 : e->v; e->v -= v; wq_wake(&e->q, POLLOUT);
    return uio_put(u, &v, 8);
}
static long ev_wr(struct file *f, struct uio *u, u64 *pos) {
    struct evfd *e = f->priv; u64 v; (void)pos;
    if (u->left < 8) return -EINVAL;
    if (uio_get(u, &v, 8) != 8) return -EFAULT;
    if (v == ~0ull) return -EINVAL;
    while (e->v + v < e->v || e->v + v == ~0ull) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&e->q, FOREVER); if (r) return r; }
    e->v += v; wq_wake(&e->q, POLLIN);
    return 8;
}
static u32 ev_poll(struct file *f, struct waitq **q) { struct evfd *e = f->priv; q[0] = &e->q; return (e->v ? POLLIN : 0) | (e->v < ~0ull - 1 ? POLLOUT : 0); }
static void priv_free(struct file *f) { kfree(f->priv); }
static const struct fops ev_fops = { .read = ev_rd, .write = ev_wr, .poll = ev_poll, .close = priv_free };
long sys_eventfd2(u64 v, int fl) { struct evfd *e = kzalloc(sizeof *e); e->v = (u32)v; e->sem = fl & 1; return fd_install(anon_file("anon_inode:[eventfd]", &ev_fops, e, O_RDWR | (u32)(fl & O_NONBLOCK)), 0, !!(fl & O_CLOEXEC)); }

// ---- timerfd
struct tfd { struct timer t; u64 n, per, at; int clk; struct waitq q; };
static void tfd_fire(struct timer *t) {
    struct tfd *d = container_of(t, struct tfd, t); d->n++;
    if (d->per) { u64 now = now_ns(); d->at += d->per; if (d->at <= now) { u64 k = (now - d->at) / d->per + 1; d->n += k; d->at += k * d->per; } timer_add(t, d->at); } else d->at = 0;
    wq_wake(&d->q, POLLIN);
}
static long tfd_rd(struct file *f, struct uio *u, u64 *pos) {
    struct tfd *d = f->priv; (void)pos;
    if (u->left < 8) return -EINVAL;
    while (!d->n) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&d->q, FOREVER); if (r) return r; }
    u64 v = d->n; d->n = 0; return uio_put(u, &v, 8);
}
static u32 tfd_poll(struct file *f, struct waitq **q) { struct tfd *d = f->priv; q[0] = &d->q; return d->n ? POLLIN : 0; }
static void tfd_close(struct file *f) { struct tfd *d = f->priv; timer_del(&d->t); kfree(d); }
static const struct fops tfd_fops = { .read = tfd_rd, .poll = tfd_poll, .close = tfd_close };
long sys_timerfd_create(int clk, int fl) {
    if (clk != 0 && clk != 1 && clk != 7 && clk != 8 && clk != 9) return -EINVAL;
    struct tfd *d = kzalloc(sizeof *d); d->clk = clk; d->t.fn = tfd_fire;
    return fd_install(anon_file("anon_inode:[timerfd]", &tfd_fops, d, O_RDWR | (u32)(fl & O_NONBLOCK)), 0, !!(fl & O_CLOEXEC));
}
static u64 tsns(tspec *t) { return t->sec > 9000000000ull ? FOREVER / 4 : t->sec * 1000000000ull + t->nsec; }
static void nsts(u64 n, tspec *t) { t->sec = n / 1000000000; t->nsec = n % 1000000000; }
static void tfd_get(struct tfd *d, tspec o[2]) { u64 n = now_ns(); nsts(d->per, &o[0]); nsts(d->at ? (d->at > n ? d->at - n : 1) : 0, &o[1]); }
long sys_timerfd_settime(int fd, int fl, u64 nw, u64 old) {
    struct file *f = fd_file(fd); if (!f) return -EBADF;
    if (f->op != &tfd_fops) { file_put(f); return -EINVAL; }
    struct tfd *d = f->priv; tspec t[2], o[2]; long r = 0;
    if (copy_in(t, nw, 32)) { file_put(f); return -EFAULT; }
    tfd_get(d, o); timer_del(&d->t);
    d->per = tsns(&t[0]); u64 v = tsns(&t[1]); d->n = 0; d->at = 0;
    if (v) {
        if (fl & 1) { if (d->clk == 0 || d->clk == 8) { u64 w = wall_ns(); v = v > w ? now_ns() + v - w : now_ns(); } } else v += now_ns();
        d->at = v ? v : 1; timer_add(&d->t, d->at);
    }
    if (old && copy_out(old, o, 32)) r = -EFAULT;
    file_put(f); return r;
}
long sys_timerfd_gettime(int fd, u64 out) {
    struct file *f = fd_file(fd); if (!f) return -EBADF;
    tspec o[2]; long r = -EINVAL; if (f->op == &tfd_fops) { tfd_get(f->priv, o); r = copy_out(out, o, 32); }
    file_put(f); return r;
}

// ---- POSIX timers and itimers
struct ptimer { struct ptimer *next; struct timer t; struct proc *p; int id, sig, tid, clk, notify; u64 val, per, at; };
static void pt_fire(struct timer *t) {
    struct ptimer *x = container_of(t, struct ptimer, t);
    if (x->per) { x->at += x->per; u64 n = now_ns(); if (x->at < n) x->at = n + x->per; timer_add(t, x->at); } else x->at = 0;
    if (x->notify == 1) return;
    struct siginfo si = { .signo = x->sig, .code = -2 }; si.k.pid = x->id; si.k.val = x->val;
    struct task *k = x->tid ? task_find(x->tid) : 0;
    if (k && k->p == x->p) sig_send_task(k, x->sig, &si); else if (!x->tid) sig_send_proc(x->p, x->sig, &si);
}
long sys_timer_create(int clk, u64 sev, u64 idp) {
    struct { u64 val; int sig, notify, tid; } s = { 0, SIGALRM, 0, 0 };
    if (sev && copy_in(&s, sev, sizeof s)) return -EFAULT;
    static int ids = 1; struct ptimer *x = kzalloc(sizeof *x);
    x->id = ids++; x->sig = s.sig; x->notify = s.notify; x->val = sev ? s.val : (u64)x->id; x->tid = 0; if (s.notify == 4) { struct task *k = task_see(s.tid); if (!k || k->p != cur->p) { kfree(x); return -EINVAL; } x->tid = k->tid; } x->clk = clk; x->t.fn = pt_fire;
    if (x->sig < 1 || x->sig > NSIG) { if (x->notify != 1) { kfree(x); return -EINVAL; } }
    x->p = cur->p; x->next = cur->p->ptimers; cur->p->ptimers = x;
    return PUT(idp, x->id);
}
static struct ptimer *ptf(int id) { for (struct ptimer *x = cur->p->ptimers; x; x = x->next) if (x->id == id) return x; return 0; }
long sys_timer_gettime(int id, u64 out) { struct ptimer *x = ptf(id); if (!x) return -EINVAL; tspec o[2]; u64 n = now_ns(); nsts(x->per, &o[0]); nsts(x->at ? (x->at > n ? x->at - n : 1) : 0, &o[1]); return copy_out(out, o, 32); }
long sys_timer_settime(int id, int fl, u64 nw, u64 old) {
    struct ptimer *x = ptf(id); tspec t[2]; if (!x) return -EINVAL;
    if (copy_in(t, nw, 32)) return -EFAULT;
    if (old) { long r = sys_timer_gettime(id, old); if (r) return r; }
    timer_del(&x->t); x->per = tsns(&t[0]); u64 v = tsns(&t[1]); x->at = 0;
    if (v) { if (fl & 1) { if (x->clk == 0) { u64 w = wall_ns(); v = v > w ? now_ns() + v - w : 1; } } else v += now_ns(); x->at = v; timer_add(&x->t, v); }
    return 0;
}
long sys_timer_delete(int id) { for (struct ptimer **q = &cur->p->ptimers; *q; q = &(*q)->next) if ((*q)->id == id) { struct ptimer *x = *q; *q = x->next; timer_del(&x->t); kfree(x); return 0; } return -EINVAL; }
void ptimers_free(struct proc *p) { while (p->ptimers) { struct ptimer *x = p->ptimers; p->ptimers = x->next; timer_del(&x->t); kfree(x); } }

// ---- signalfd
struct sfd { u64 mask; struct waitq q; struct sfd *next; };
static struct sfd *sfds;
int sig_take(struct task *t, u64 set, struct siginfo *si);
void sigfd_poke(struct proc *p) { (void)p; for (struct sfd *s = sfds; s; s = s->next) wq_wake(&s->q, POLLIN); }
static long sfd_rd(struct file *f, struct uio *u, u64 *pos) {
    struct sfd *s = f->priv; (void)pos; long d = 0;
    while (u->left >= 128) {
        struct siginfo si;
        if (!((cur->pending | cur->p->pending) & s->mask) || !sig_take(cur, s->mask, &si)) {
            if (d) break;
            if (f->flags & O_NONBLOCK) return -EAGAIN;
            int r = sleep_on(&s->q, FOREVER); if (r) return r; continue;
        }
        u32 b[32] = { 0 }; b[0] = (u32)si.signo; b[1] = (u32)si.err; b[2] = (u32)si.code; b[3] = (u32)si.k.pid; b[4] = si.k.uid; b[10] = (u32)si.k.val; b[11] = (u32)si.k.val; memcpy(&b[12], &si.k.val, 8);
        uio_put(u, b, 128); d += 128;
    }
    return d ? d : -EINVAL;
}
static u32 sfd_poll(struct file *f, struct waitq **q) { struct sfd *s = f->priv; q[0] = &s->q; return (cur->pending | (cur->p ? cur->p->pending : 0)) & s->mask ? POLLIN : 0; }
static void sfd_close(struct file *f) { for (struct sfd **q = &sfds; *q; q = &(*q)->next) if (*q == f->priv) { *q = (*q)->next; break; } kfree(f->priv); }
static const struct fops sfd_fops = { .read = sfd_rd, .poll = sfd_poll, .close = sfd_close };
long sys_signalfd4(int fd, u64 mask, u64 sz, int fl) {
    u64 m; if (sz != 8 || GET(m, mask)) return -EINVAL;
    if (fd >= 0) { struct file *f = fd_file(fd); if (!f) return -EBADF; if (f->op != &sfd_fops) { file_put(f); return -EINVAL; } ((struct sfd *)f->priv)->mask = m; file_put(f); return fd; }
    struct sfd *s = kzalloc(sizeof *s); s->mask = m; s->next = sfds; sfds = s;
    return fd_install(anon_file("anon_inode:[signalfd]", &sfd_fops, s, O_RDWR | (u32)(fl & O_NONBLOCK)), 0, !!(fl & O_CLOEXEC));
}

// ---- pidfd
struct pfd { struct pfd *next; struct proc *p; int pid, tid, over; struct waitq dead; };      // tid: it is about one thread only
static struct pfd *pfds;
static u32 pfd_poll(struct file *f, struct waitq **q) { struct pfd *d = f->priv; if (!d->p || d->over) { q[0] = &d->dead; return POLLIN | POLLHUP; } q[0] = &d->p->exitq; return d->p->zombie ? POLLIN : 0; }
static void pfd_close(struct file *f) { for (struct pfd **q = &pfds; *q; q = &(*q)->next) if (*q == f->priv) { *q = (*q)->next; break; } kfree(f->priv); }
static const struct fops pfd_fops = { .poll = pfd_poll, .close = pfd_close };
struct file *pidfd_file(struct proc *p, int tid, u32 fl) { struct pfd *d = kzalloc(sizeof *d); d->p = p; d->pid = p->pid; d->tid = tid; d->over = tid && !task_find(tid); d->next = pfds; pfds = d; return anon_file("anon_inode:[pidfd]", &pfd_fops, d, O_RDWR | (fl & O_NONBLOCK) | (tid ? 0x80 : 0)); }
void pidfd_thread_over(struct proc *p, int tid) { for (struct pfd *d = pfds; d; d = d->next) if (d->tid == tid && d->p == p) d->over = 1; }
void pidfd_orphan(struct proc *p) {
    // Sleepers sit on the dying proc's own queue. Move them over before it goes.
    while (p->exitq.head) { struct wait *w = p->exitq.head; wq_del(w); struct pfd *d = 0; for (struct pfd *x = pfds; x; x = x->next) if (x->p == p) d = x; if (d) wq_add(&d->dead, w); }
    for (struct pfd *d = pfds; d; d = d->next) if (d->p == p) d->p = 0;
}
int pidfd_pid(struct file *f) { return f->op == &pfd_fops ? ((struct pfd *)f->priv)->pid : -1; }
// Who it stands for. A thread only if it was asked for by that name. -EBADF: it isn't one of these at all
int pidfd_who(struct file *f, struct proc **p, struct task **t) {
    struct pfd *d = f->priv; *p = 0; *t = 0; if (f->op != &pfd_fops) return -EBADF; if (!d->p || d->over) return -ESRCH;
    *p = d->p; if (d->tid && !(*t = task_find(d->tid))) return -ESRCH; return d->tid != 0;
}

// ---- epoll
struct ep; struct epitem { struct ep *ep; struct file *f; int fd; u32 ev, off, inready; u64 data; struct wait w[2]; struct epitem *next, *fnext, *rn, *rp; };
struct ep { struct epitem *items, *rh, *rt; struct waitq q; };
static void rput(struct epitem *e) { if (e->inready) return; struct ep *p = e->ep; e->inready = 1; e->rn = 0; e->rp = p->rt; if (p->rt) p->rt->rn = e; else p->rh = e; p->rt = e; }
static void rcut(struct epitem *e) { if (!e->inready) return; struct ep *p = e->ep; if (e->rp) e->rp->rn = e->rn; else p->rh = e->rn; if (e->rn) e->rn->rp = e->rp; else p->rt = e->rp; e->inready = 0; }
static void ep_cb(struct wait *w, u32 ev) {
    struct epitem *e = w->arg;
    if (e->off || (ev && !(ev & (e->ev | POLLERR | POLLHUP)) && ev != 1)) return;
    rput(e); wq_wake_n(&e->ep->q, POLLIN, 1);
}
static u32 fpoll(struct file *f, struct waitq **q) { q[0] = q[1] = 0; return f->op->poll ? f->op->poll(f, q) : POLLIN | POLLOUT; }
static void ep_arm(struct epitem *e) { struct waitq *q[2]; for (int i = 0; i < 2; i++) wq_del(&e->w[i]); u32 m = fpoll(e->f, q); for (int i = 0; i < 2; i++) if (q[i]) { e->w[i].fn = ep_cb; e->w[i].arg = e; wq_add(q[i], &e->w[i]); } if (m & (e->ev | POLLERR | POLLHUP)) { rput(e); wq_wake_n(&e->ep->q, POLLIN, 1); } }
static void ep_del(struct epitem *e) {
    for (int i = 0; i < 2; i++) wq_del(&e->w[i]);
    rcut(e);
    struct epitem **q = &e->ep->items; while (*q != e) q = &(*q)->next; *q = e->next;
    q = &e->f->eps; while (*q != e) q = &(*q)->fnext; *q = e->fnext;
    kfree(e);
}
void ep_forget(struct file *f) { while (f->eps) ep_del(f->eps); }
static int ep_scan(struct ep *p, u8 *out, int max) {
    int n = 0; struct epitem *stop = p->rt, *e = p->rh, *x;
    while (e && n < max) {
        x = e->rn; int last = e == stop;
        struct waitq *q[2]; u32 m = e->off ? 0 : fpoll(e->f, q) & (e->ev | POLLERR | POLLHUP);
        rcut(e);
        if (m) {
            if (out) { *(u32 *)(out + n * 12) = m; memcpy(out + n * 12 + 4, &e->data, 8); if (e->ev & 1u << 30) e->off = 1; else if (!(e->ev & 1u << 31)) rput(e); } else rput(e);
            n++;
        }
        if (last) break;
        e = x;
    }
    return n;
}
static u32 ep_poll(struct file *f, struct waitq **q) { struct ep *p = f->priv; q[0] = &p->q; return p->rh && ep_scan(p, 0, 1) ? POLLIN : 0; }
static void ep_close(struct file *f) { struct ep *p = f->priv; while (p->items) ep_del(p->items); kfree(p); }
static const struct fops ep_fops = { .poll = ep_poll, .close = ep_close };
long sys_epoll_create1(int fl) { return fd_install(anon_file("anon_inode:[eventpoll]", &ep_fops, kzalloc(sizeof(struct ep)), O_RDWR), 0, !!(fl & O_CLOEXEC)); }
long sys_epoll_ctl(int efd, int op, int fd, u64 uev) {
    struct file *ef = fd_file(efd), *f = fd_file(fd); long r = -EBADF; u8 b[12];
    if (!ef || !f) goto out;
    r = -EINVAL; if (ef->op != &ep_fops || ef == f) goto out;
    r = -EPERM; if (!f->op->poll) goto out;
    r = -EFAULT; if (op != 2 && copy_in(b, uev, 12)) goto out;
    struct ep *p = ef->priv; struct epitem *e = 0;
    for (struct epitem *x = f->eps; x; x = x->fnext) if (x->ep == p && x->fd == fd) e = x;
    if (op == 1) {
        r = -EEXIST; if (e) goto out;
        e = kzalloc(sizeof *e); e->ep = p; e->f = f; e->fd = fd; e->next = p->items; p->items = e; e->fnext = f->eps; f->eps = e;
    } else { r = -ENOENT; if (!e) goto out; if (op == 2) { ep_del(e); r = 0; goto out; } }
    e->ev = *(u32 *)b; memcpy(&e->data, b + 4, 8); e->off = 0; rcut(e); ep_arm(e); r = 0;
out: file_put(ef); file_put(f); return r;
}
long ep_wait(int efd, u64 out, int max, u64 dl) {
    struct file *f = fd_file(efd); long r;
    if (!f) return -EBADF;
    if (f->op != &ep_fops || max <= 0) { file_put(f); return -EINVAL; }
    struct ep *p = f->priv; if (max > 256) max = 256;
    u8 *b = kmalloc((u64)max * 12);
    for (;;) {
        int n = ep_scan(p, b, max);
        if (n) { r = copy_out(out, b, (u64)n * 12) ? -EFAULT : n; break; }
        if (dl != FOREVER && now_ns() >= dl) { r = 0; break; }
        r = sleep_on(&p->q, dl);
        if (r == -ETIMEDOUT) continue;
        if (r) { r = -EINTR; break; }
    }
    kfree(b); file_put(f); return r;
}

// ---- poll and select
struct pfds { int fd; u16 ev, rev; };
long do_poll(struct pfds *v, int n, u64 dl) {
    cur->until = dl = cur->redo ? cur->redo : dl;
    struct file **f = kzalloc((u64)n * 8 + 8); struct wait *w = 0; long c;
    for (int i = 0; i < n; i++) f[i] = v[i].fd < 0 ? 0 : fd_file(v[i].fd);
    for (;;) {
        c = 0; struct waitq *q[2]; int k = 0;
        for (int i = 0; i < n; i++) {
            v[i].rev = 0;
            if (v[i].fd < 0) continue;
            v[i].rev = f[i] ? (u16)(fpoll(f[i], q) & (v[i].ev | POLLERR | POLLHUP)) : POLLNVAL;
            if (v[i].rev) c++;
        }
        if (c || (dl != FOREVER && now_ns() >= dl)) break;
        if (!w) w = kmalloc((u64)n * 2 * sizeof *w + 8);
        memset(w, 0, (u64)n * 2 * sizeof *w);
        for (int i = 0; i < n; i++) if (f[i]) { fpoll(f[i], q); for (int j = 0; j < 2; j++) if (q[j]) { w[k].t = cur; wq_add(q[j], &w[k++]); } }
        int r = sleep_on(0, dl);
        while (k) wq_del(&w[--k]);
        if (r == -ERESTART) { c = -EINTR; break; }
    }
    for (int i = 0; i < n; i++) if (f[i]) file_put(f[i]);
    kfree(f); kfree(w); return c;
}

// ---- inotify
struct watch { struct watch *inext, *next; struct inode *i; struct ino *o; int wd; u32 mask; };
struct inoev { struct inoev *next; int wd; u32 mask, cookie, len; char name[]; };
struct ino { struct watch *w; struct inoev *h, *t; struct waitq q; int nwd, n; };
static void in_push(struct ino *o, int wd, u32 m, u32 ck, const char *nm) {
    if (o->n > 4096) return;
    u32 l = nm ? (u32)((strlen(nm) + 1 + 15) & ~15ull) : 0; struct inoev *z = o->t;
    if (z && z->wd == wd && z->mask == m && z->cookie == ck && z->len == l && (!l || !strcmp(z->name, nm))) return;      // still unread, and nobody needs to hear it twice
    struct inoev *e = kzalloc(sizeof *e + l); e->wd = wd; e->mask = m; e->cookie = ck; e->len = l; if (nm) strcpy(e->name, nm);
    if (o->t) o->t->next = e; else o->h = e;
    o->t = e; o->n++; wq_wake(&o->q, POLLIN);
}
void notify_ev(struct inode *d, const char *nm, u32 m, struct inode *self) {
    static u32 moves; if (m & 0x40) moves++;    // "from" and "to" wear the same number, or a program can't tell that they're one move
    u32 ck = m & 0xC0 ? moves : 0;
    if (d) for (struct watch *w = d->watches; w; w = w->inext) if (w->mask & m & 0xFFF) in_push(w->o, w->wd, m, ck, nm);
    if (self && self != d) for (struct watch *w = self->watches; w; w = w->inext) if (w->mask & m & 0xFFF) in_push(w->o, w->wd, m, ck, 0);
}
void notify_at(struct dentry *x, u32 m) {       // for those who only have the thing itself
    struct dentry *p = x ? x->parent : 0; struct inode *d = p && p != x ? p->i : 0;
    if (x && x->i && ((d && d->watches) || x->i->watches)) notify_ev(d, x->name, m | (S_ISDIR(x->i->mode) ? 0x40000000 : 0), x->i);
}
static long in_rd(struct file *f, struct uio *u, u64 *pos) {
    struct ino *o = f->priv; long d = 0; (void)pos;
    while (!o->h) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&o->q, FOREVER); if (r) return r; }
    while (o->h && u->left >= 16 + o->h->len) { struct inoev *e = o->h; uio_put(u, &e->wd, 16); uio_put(u, e->name, e->len); d += 16 + e->len; o->h = e->next; if (!o->h) o->t = 0; o->n--; kfree(e); }
    return d ? d : -EINVAL;
}
static u32 in_poll(struct file *f, struct waitq **q) { struct ino *o = f->priv; q[0] = &o->q; return o->h ? POLLIN : 0; }
static void w_free(struct watch *w) { struct watch **q = &w->i->watches; while (*q != w) q = &(*q)->inext; *q = w->inext; q = &w->o->w; while (*q != w) q = &(*q)->next; *q = w->next; inode_put(w->i); kfree(w); }
void notify_gone(struct inode *i) {      // the last name went. Whoever watched it hears that and is done, the space isn't theirs to keep
    for (struct watch *w; (w = i->watches);) { if (w->mask & 0x400) in_push(w->o, w->wd, 0x400, 0, 0); in_push(w->o, w->wd, 0x8000, 0, 0); w_free(w); }
}
static void in_close(struct file *f) { struct ino *o = f->priv; while (o->w) w_free(o->w); while (o->h) { struct inoev *e = o->h; o->h = e->next; kfree(e); } kfree(o); }
static long in_ioctl(struct file *f, u32 c, u64 a) { struct ino *o = f->priv; int n = 0; if (c != 0x541B) return -ENOTTY; for (struct inoev *e = o->h; e; e = e->next) n += 16 + (int)e->len; return PUT(a, n); }
static const struct fops in_fops = { .read = in_rd, .poll = in_poll, .close = in_close, .ioctl = in_ioctl };
long sys_inotify_init1(int fl) { struct ino *o = kzalloc(sizeof *o); o->nwd = 1; return fd_install(anon_file("anon_inode:inotify", &in_fops, o, (u32)(fl & O_NONBLOCK)), 0, !!(fl & O_CLOEXEC)); }
long inotify_add(int fd, const char *path, u32 mask) {
    struct file *f = fd_file(fd); if (!f) return -EBADF;
    if (f->op != &in_fops) { file_put(f); return -EINVAL; }
    struct ino *o = f->priv; struct dentry *d = path_walk(0, path, mask & 0x02000000 ? LK_NOFOLLOW : 0, 0);
    if (IS_ERR(d)) { file_put(f); return PTR_ERR(d); }
    struct inode *i = d->i; long r;
    if ((mask & 0x01000000) && !S_ISDIR(i->mode)) r = -ENOTDIR;
    else {
        struct watch *w = 0; for (struct watch *x = i->watches; x; x = x->inext) if (x->o == o) w = x;
        if (!w) { w = kzalloc(sizeof *w); w->i = i; inode_get(i); w->o = o; w->wd = o->nwd++; w->inext = i->watches; i->watches = w; w->next = o->w; o->w = w; w->mask = mask; }
        else w->mask = mask & 0x20000000 ? w->mask | mask : mask;
        r = w->wd;
    }
    d_put(d); file_put(f); return r;
}
long sys_inotify_rm_watch(int fd, int wd) {
    struct file *f = fd_file(fd); if (!f) return -EBADF; long r = -EINVAL;
    if (f->op == &in_fops) { struct ino *o = f->priv; for (struct watch *w = o->w; w; w = w->next) if (w->wd == wd) { in_push(o, wd, 0x8000, 0, 0); w_free(w); r = 0; break; } }
    file_put(f); return r;
}

// ---- file locks: POSIX ranges, and flock on whole files
struct flk { struct flk *next; u64 a, b; int pid, wr; struct file *own; };
static struct flk *clash(struct inode *i, u64 a, u64 b, int wr, int pid, struct file *own) {
    for (struct flk *l = i->locks; l; l = l->next) if (l->a < b && a < l->b && (wr || l->wr) && !(own ? l->own == own : !l->own && l->pid == pid)) return l;
    return 0;
}
static void lk_clear(struct inode *i, u64 a, u64 b, int pid, struct file *own) {
    for (struct flk **q = (struct flk **)&i->locks; *q;) {
        struct flk *l = *q;
        if (!(own ? l->own == own : !l->own && l->pid == pid) || l->a >= b || a >= l->b) { q = &l->next; continue; }
        if (l->a < a && l->b > b) { struct flk *n = kmalloc(sizeof *n); *n = *l; n->a = b; l->b = a; l->next = n; q = &n->next; }
        else if (l->a < a) { l->b = a; q = &l->next; }
        else if (l->b > b) { l->a = b; q = &l->next; }
        else { *q = l->next; kfree(l); }
    }
    wq_wake(&i->lockq, 1);
}
void locks_drop_posix(struct inode *i, int pid) { lk_clear(i, 0, ~0ull, pid, 0); }
void locks_drop_file(struct file *f) { if (f->i->locks) lk_clear(f->i, 0, ~0ull, -1, f); if (f->fl || f->i->flk_own == f) { if (f->i->flk_own == f) { f->i->flk_ex = 0; f->i->flk_own = 0; } else if (f->fl) f->i->flk_sh--; f->fl = 0; wq_wake(&f->i->lockq, 1); } }
void locks_drop_proc(int pid) { (void)pid; }
long do_lock(struct file *f, int cmd, u64 uarg) {
    struct { i16 type, wh; i32 pad; i64 st, len; i32 pid, pad2; } k;
    if (GET(k, uarg)) return -EFAULT;
    struct inode *i = f->i; int ofd = cmd >= 36, get = cmd == 5 || cmd == 36, wait = cmd == 7 || cmd == 38, pid = cur->p->pid;
    i64 s = k.st + (k.wh == 1 ? (i64)f->pos : k.wh == 2 ? (i64)i->size : 0), e = k.len ? s + k.len : (i64)(~0ull >> 1);
    if (k.len < 0) { e = s; s += k.len; }
    if (s < 0) return -EINVAL;
    struct file *own = ofd ? f : 0;
    if (get) { struct flk *l = clash(i, (u64)s, (u64)e, k.type == 1, pid, own); if (!l) k.type = 2; else { k.type = l->wr ? 1 : 0; k.wh = 0; k.st = (i64)l->a; k.len = l->b == (~0ull >> 1) ? 0 : (i64)(l->b - l->a); k.pid = l->own ? -1 : ns_num(l->pid); } return PUT(uarg, k); }
    if (k.type == 2) { lk_clear(i, (u64)s, (u64)e, pid, own); return 0; }
    while (clash(i, (u64)s, (u64)e, k.type == 1, pid, own)) { if (!wait) return -EAGAIN; int r = sleep_on(&i->lockq, FOREVER); if (r) return r; }
    lk_clear(i, (u64)s, (u64)e, pid, own);
    struct flk *l = kzalloc(sizeof *l); l->a = (u64)s; l->b = (u64)e; l->pid = pid; l->wr = k.type == 1; l->own = own; l->next = i->locks; i->locks = l;
    return 0;
}
long do_flock(struct file *f, int op) {
    struct inode *i = f->i; int nb = op & 4; op &= ~4;
    if (op == 8) { if (f->fl || i->flk_own == f) { if (i->flk_own == f) { i->flk_own = 0; i->flk_ex = 0; } else i->flk_sh--; f->fl = 0; wq_wake(&i->lockq, 1); } return 0; }
    if (op != 1 && op != 2) return -EINVAL;
    for (;;) {
        int mine_sh = f->fl != 0, mine_ex = i->flk_own == f;
        if ((op == 1 && mine_sh) || (op == 2 && mine_ex)) return 0;
        if (op == 1 ? (!i->flk_ex || mine_ex) : ((!i->flk_ex || mine_ex) && i->flk_sh - mine_sh == 0)) break;
        if (nb) return -EAGAIN;
        int r = sleep_on(&i->lockq, FOREVER); if (r) return r;
    }
    if (i->flk_own == f) { i->flk_own = 0; i->flk_ex = 0; } else if (f->fl) { i->flk_sh--; f->fl = 0; }
    if (op == 1) { i->flk_sh++; f->fl = (struct flk *)1; wq_wake(&i->lockq, 1); } else { i->flk_ex = 1; i->flk_own = f; }
    return 0;
}
