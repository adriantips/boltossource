// Sandboxes: private process numbers, borrowed powers, and calls a program swears off for good.
// Browsers lock their own pages up with these.
#include "k.h"

#define CUR cur->p
#define NEWUSER 0x10000000ull
#define NEWPID  0x20000000ull
#define NEWNET  0x40000000ull
#define NEWIPC  0x08000000ull
#define NEWNS   0x00020000ull
#define NEWUTS  0x04000000ull
#define NEWCG   0x02000000ull           // there are no cgroups, so this only changes a number
#define NEWTIME 0x80ull                 // the one we don't have
#define BOXES   (NEWUSER | NEWPID | NEWNET | NEWIPC | NEWNS | NEWUTS | NEWCG | NEWTIME)
#define UNSHARE (1ull << 60)
#define ALLCAPS 0x1FFFFFFFFFFull
#define EUSERS 87

// ---- process numbers
void ns_hold(struct pidns *n) { if (n) n->ref++; }
void ns_put(struct pidns *n) { while (n && !--n->ref) { struct pidns *u = n->up; kfree(n); n = u; } }
static struct pidns *ns_new(struct pidns *up) { static int ids = 1; struct pidns *n = kzalloc(sizeof *n); n->ref = 1; n->up = up; n->lvl = up ? up->lvl + 1 : 1; n->next = 1; n->id = ids++; if (up) up->ref++; return n; }
static int inside(struct pidns *n, struct pidns *box) { if (!box) return 1; while (n && n->lvl > box->lvl) n = n->up; return n == box; }

int ns_pid_at(struct proc *p, struct pidns *n) { return !n ? p->pid : inside(p->ns, n) ? p->v[n->lvl] : 0; }
int ns_tid_at(struct task *t, struct pidns *n) { return !n ? t->tid : t->p && inside(t->p->ns, n) ? t->v[n->lvl] : 0; }
int ns_pid(struct proc *p) { return ns_pid_at(p, CUR ? CUR->ns : 0); }
int ns_tid(struct task *t) { return ns_tid_at(t, CUR ? CUR->ns : 0); }
int ns_num_at(int id, struct pidns *n) { if (!n || id <= 0) return id; struct proc *p = proc_find(id); return p ? ns_pid_at(p, n) : 0; }
struct proc *proc_at(int id, struct pidns *n) { if (!n) return proc_find(id); if (id > 0) for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (ns_pid_at(p, n) == id) return p; return 0; }
struct task *task_at(int id, struct pidns *n) { if (!n) return task_find(id); if (id > 0) for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (inside(p->ns, n)) for (struct task *t = p->threads; t; t = t->tnext) if (t->v[n->lvl] == id) return t; return 0; }
// A number as the kernel keeps it, the way the caller would write it. 0: not from around here.
int ns_num(int id) { if (!CUR || !CUR->ns || id <= 0) return id; struct proc *p = proc_find(id); return p ? ns_pid(p) : 0; }
int ns_glob(int id) { if (!CUR->ns || id <= 0) return id; struct proc *p = proc_see(id); return p ? p->pid : -1; }
struct proc *proc_see(int id) {
    if (!CUR->ns) return proc_find(id);
    if (id > 0) for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (ns_pid(p) == id) return p;
    return 0;
}
struct task *task_see(int id) {
    if (!CUR->ns) return task_find(id);
    for (struct task *t = CUR->threads; t; t = t->tnext) if (t->utid == id) return t;
    if (id > 0) for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (inside(p->ns, CUR->ns)) for (struct task *t = p->threads; t; t = t->tnext) if (t->v[CUR->ns->lvl] == id) return t;
    return 0;
}
void ns_number(struct task *t) {
    struct pidns *n = t->p->ns; t->v[0] = t->tid; t->utid = t->tid;
    for (struct pidns *x = n; x; x = x->up) { t->v[x->lvl] = x->next++; if (x->next > 4000000) x->next = 300; }
    if (n) t->utid = t->v[n->lvl];
    if (t->p->leader == t) { memcpy(t->p->v, t->v, sizeof t->v); t->p->upid = t->utid; }
}
int ns_is_init(struct proc *p) { return p->ns && p->ns->init == p; }
struct proc *ns_heir(struct proc *p) { return p->ns && !p->ns->dead && p->ns->init != p ? p->ns->init : g_init; }
void ns_leave(struct proc *p) {
    if (!ns_is_init(p)) return;
    p->ns->dead = 1;                        // the first one in turns the lights off
    for (struct proc *q = proc_next(0); q; q = proc_next(q->pid)) if (q != p && q->ns && inside(q->ns, p->ns)) sig_send_proc(q, SIGKILL, 0);
}
void un_put(struct userns *n) { while (n && !--n->ref) { struct userns *u = n->up; kfree(n); for (struct userns *k = u; k; k = k->up) k->cnt--; n = u; } }
void ns_free(struct proc *p) { if (p->ns && p->ns->init == p) p->ns->init = 0; ns_put(p->ns); ns_put(p->kidns); un_put(p->un); if (p->uts && !--p->uts->ref) kfree(p->uts); p->ns = p->kidns = 0; p->un = 0; p->uts = 0; }

// ---- people have other numbers in there
static u32 in(struct idmap *m, u32 v) { for (int i = 0; i < m->n; i++) if (v - m->e[i].out < m->e[i].n) return m->e[i].in + (v - m->e[i].out); return 65534; }
static u32 out(struct idmap *m, u32 v) { for (int i = 0; i < m->n; i++) if (v - m->e[i].in < m->e[i].n) return m->e[i].out + (v - m->e[i].in); return ~0u; }
#define UN (cur && cur->p ? cur->p->un : 0)
u32 uid_in(u32 v) { struct userns *u = UN; return u ? in(&u->u, v) : v; }
u32 gid_in(u32 v) { struct userns *u = UN; return u ? in(&u->g, v) : v; }
u32 uid_out(u32 v) { struct userns *u = UN; return u ? out(&u->u, v) : v; }
u32 gid_out(u32 v) { struct userns *u = UN; return u ? out(&u->g, v) : v; }
// May we look inside q? Never out of our own box.
int can_peek(struct proc *q) {
    if (q == CUR) return 1;
    if (CUR->un != q->un) { for (struct userns *u = q->un; u; u = u->up) if (u->up == CUR->un) return CUR->un ? ns_cap(19) || u->uid == CUR->euid : !CUR->euid || u->uid == CUR->euid; return 0; }
    return (CUR->un ? ns_cap(19) : !CUR->euid) || (CUR->euid == q->uid && q->uid == q->euid && q->dumpable);
}

// ---- powers that only count inside
int ns_cap(int c) { return CUR->un ? CUR->cap[0] >> c & 1 : !CUR->euid; }
static long enter(struct proc *p, struct proc *from, u64 fl) {
    static int ids = 1;
    if (fl & NEWUSER) {
        int deep = 0; for (struct userns *u = from->un; u; u = u->up) deep++;
        if (deep > 30) return -ENOSPC;
        for (struct userns *u = from->un; u; u = u->up) if (u->cnt >= u->max) return -ENOSPC;
        for (struct userns *u = from->un; u; u = u->up) u->cnt++;
        struct userns *u = kzalloc(sizeof *u); u->ref = 1; u->max = 63000; u->up = p->un;      // p's hold on the old one passes to the new one
        u->uid = from->euid; u->gid = from->egid; u->id = ids++; p->un = u; p->cap[0] = p->cap[1] = ALLCAPS;
    }
    if (fl & NEWNET) p->net = ids++;
    if (fl & NEWIPC) p->ipc = ids++;
    if (fl & NEWCG) p->cgn = ids++;
    if (fl & NEWUTS) { extern char g_host[]; struct uts *o = p->uts, *n = kzalloc(sizeof *n); n->ref = 1; n->id = ids++; strcpy(n->n, o ? o->n : g_host); p->uts = n; if (o && !--o->ref) kfree(o); }
    if (fl & NEWNS) mns_copy(p);
    return 0;
}
static long allowed(u64 fl) {
    if (fl & NEWTIME || (fl & NEWNS && fl & 0x200 && !(fl & UNSHARE))) return -EINVAL;
    if (fl & (BOXES & ~NEWUSER) && !(fl & NEWUSER) && !ns_cap(21)) return -EPERM;
    struct pidns *n = CUR->kidns ? CUR->kidns : CUR->ns;
    if (fl & NEWPID && n && n->lvl + 1 >= NSDEEP) return -ENOSPC;
    return n && n->dead ? -ENOMEM : 0;
}
long ns_check(u64 fl) { return fl & BOXES || CUR->ns || CUR->kidns ? allowed(fl) : 0; }
// p is brand new and already looks like its parent in every other way.
long ns_clone(struct proc *p, struct proc *from, u64 fl) {
    p->net = from->net; p->ipc = from->ipc; p->un = from->un; if (p->un) p->un->ref++; p->cap[0] = from->cap[0]; p->cap[1] = from->cap[1];
    p->mns = from->mns; p->mns->ref++; p->cgn = from->cgn; p->uts = from->uts; if (p->uts) p->uts->ref++;
    struct pidns *n = from->kidns ? from->kidns : from->ns;
    if (fl & NEWPID) p->ns = ns_new(n); else if ((p->ns = n)) n->ref++;
    if (p->ns && !p->ns->init) p->ns->init = p;
    return enter(p, from, fl);
}
long do_unshare(u64 fl) {
    if (fl & ~(BOXES | 0x40600ull)) return -EINVAL;
    if (fl & NEWUSER && CUR->nthreads > 1) return -EINVAL;
    if (fl & NEWNS && CUR->fsg) CUR->fsg = 0;
    long r = ns_check(fl | UNSHARE); if (!r) r = enter(CUR, CUR, fl); if (r) return r;
    if (fl & NEWPID) { struct pidns *n = ns_new(CUR->kidns ? CUR->kidns : CUR->ns); ns_put(CUR->kidns); CUR->kidns = n; }
    if (fl & 0x200) CUR->fsg = 0;
    if (fl & 0x400 && cur->fd->ref > 1) { struct fdt *f = fdt_clone(cur->fd); fdt_put(cur->fd); cur->fd = f; }
    return 0;
}
// uid_map and friends: "in out how-many" per line, written once. Without powers outside, the only one you can bring along is you.
void ns_map_show(struct proc *p, int k, char *b, u64 n) {
    struct userns *u = p->un; b[0] = 0;
    if (k == 2) snprintf(b, n, "%s\n", u && u->nogrp ? "deny" : "allow");
    else if (!u) snprintf(b, n, "         0          0 4294967295\n");
    else { struct idmap *m = k ? &u->g : &u->u, *r = !UN ? 0 : k ? &UN->g : &UN->u; if (UN == u) r = !u->up ? 0 : k ? &u->up->g : &u->up->u; u64 at = 0; for (int i = 0; i < m->n && at + 40 < n; i++) at += (u64)snprintf(b + at, n - at, "%10u %10u %10u\n", m->e[i].in, r ? in(r, m->e[i].out) : m->e[i].out, m->e[i].n); }
}
long ns_map_set(struct proc *p, int k, const char *s) {
    struct userns *u = p->un, *me = CUR->un; if (!u || (me != u && me != u->up)) return -EPERM;
    int root = me == u->up && (me ? ns_cap(k ? 6 : 7) : !CUR->euid); if (!root && CUR->euid != u->uid) return -EPERM;
    if (k == 2) { if (!strncmp(s, "deny", 4)) u->nogrp = 1; else if (strncmp(s, "allow", 5)) return -EINVAL; else if (u->nogrp) return -EPERM; return 0; }
    struct idmap m = { 0 }, *dst = k ? &u->g : &u->u; if (dst->n) return -EPERM;
    while (*s) {
        u64 v[3] = { 0 }; if (m.n == 5) return -EINVAL;
        for (int i = 0; i < 3; i++) { while (*s == ' ' || *s == '\t') s++; if (*s < '0' || *s > '9') return -EINVAL; while (*s >= '0' && *s <= '9') v[i] = v[i] * 10 + (u64)(*s++ - '0'); if (v[i] >> 32) return -EINVAL; }
        while (*s == '\n' || *s == ' ') s++;
        if (!v[2] || v[0] + v[2] > ~0u || v[1] + v[2] > ~0u) return -EINVAL;
        u32 o = (u32)v[1]; struct idmap *up = !u->up ? 0 : k ? &u->up->g : &u->up->u; if (up) { o = out(up, o); if (o == ~0u || out(up, (u32)(v[1] + v[2] - 1)) != o + v[2] - 1) return -EPERM; }
        m.e[m.n].in = (u32)v[0]; m.e[m.n].out = o; m.e[m.n++].n = (u32)v[2];
    }
    if (!m.n) return -EINVAL;
    if (!root && (m.n != 1 || m.e[0].n != 1 || m.e[0].out != (k ? u->gid : u->uid))) return -EPERM;
    *dst = m; return 0;
}
int ns_id(struct proc *p, int k) { return k == 0 ? p->cgn : k == 2 ? p->mns ? p->mns->id : 0 : k == 6 ? p->uts ? p->uts->id : 0 : k == 1 ? p->ipc : k == 3 ? p->net : k == 4 ? p->ns ? p->ns->id : 0 : k == 5 ? p->un ? p->un->id : 0 : k == 9 ? p->kidns ? p->kidns->id : ns_id(p, 4) : 0; }

// ---- /proc/PID/ns/*: a box as a file. It lives for as long as somebody has it open, or pinned to a name
struct nsr { int k, id; struct userns *own, *un; struct pidns *ns; struct mns *mns; struct uts *uts; };
void mns_enter(struct mns *n);
static void nr_gone(struct inode *i) { struct nsr *r = i->priv; un_put(r->own); un_put(r->un); ns_put(r->ns); mns_put(r->mns); if (r->uts && !--r->uts->ref) kfree(r->uts); kfree(r); }
static struct dentry *nr_new(int k, int id, struct userns *own, struct userns *un, struct pidns *ns, struct mns *mns, struct uts *uts, const char *name);
static const u64 kinds[8] = { NEWCG, NEWIPC, NEWNS, NEWNET, NEWPID, NEWUSER, NEWUTS, NEWTIME };      // there is only one time, everybody shares it
static long nr_ioctl(struct file *f, u32 c, u64 a) {
    struct nsr *r = f->i->priv; if (c == 0xB703) return (long)kinds[r->k]; if (c == 0xB704) return r->k != 5 ? -EINVAL : PUT(a, (u32){ uid_in(r->un ? r->un->uid : 0) });
    if (c != 0xB701 && c != 0xB702) return -ENOTTY; if (c == 0xB702 && r->k != 4 && r->k != 5) return -EINVAL;
    char b[32]; struct dentry *d;
    if (c == 0xB702 && r->k == 4) { struct pidns *n = r->ns ? r->ns->up : 0; if (!r->ns || !inside(n, CUR->ns)) return -EPERM; snprintf(b, 32, "pid:[%u]", 0xF0000004u + (n ? (u32)n->id : 0) * 8); d = nr_new(4, n ? n->id : 0, r->own, 0, n, 0, 0, b); }
    else { struct userns *n = r->k == 5 ? r->un ? r->un->up : 0 : r->own, *k = n; if (r->k == 5 && !r->un) return -EPERM; while (k && k != CUR->un) k = k->up; if (k != CUR->un) return -EPERM; snprintf(b, 32, "user:[%u]", 0xF0000005u + (n ? (u32)n->id : 0) * 8); d = nr_new(5, n ? n->id : 0, n, n, 0, 0, 0, b); }
    return fd_install(file_new(d->i, d, d->i->fop, 0), 0, 1);
}
static const struct fops nr_fops = { .ioctl = nr_ioctl }; static const struct iops nr_iops = { .evict = nr_gone };
static long nr_stat(struct sb *s, u64 o[16]) { (void)s; o[0] = 0x6E736673; o[1] = 4096; o[8] = 255; o[9] = 4096; return 0; }
struct sb g_nsfs = { .type = "nsfs", .src = "nsfs", .dev = 4, .nocache = 1, .statfs = nr_stat, .nm = 1 };
static struct dentry *nr_new(int k, int id, struct userns *own, struct userns *un, struct pidns *ns, struct mns *mns, struct uts *uts, const char *name) {
    struct nsr *r = kzalloc(sizeof *r); *r = (struct nsr){ k, id, own, un, ns, mns, uts }; if (own) own->ref++; if (un) un->ref++; ns_hold(ns); if (mns) mns->ref++; if (uts) uts->ref++;
    struct inode *x = inode_new(&g_nsfs, S_IFREG | 0444, &nr_iops, &nr_fops); x->uid = x->gid = 0; x->priv = r; x->ino = 0xF0000000u + (u32)k + (u32)id * 8; struct dentry *d = d_attach(0, name, x); d->sb = &g_nsfs; return d;
}
struct dentry *ns_file(struct proc *q, int k, const char *name) {
    if (k == 8) k = 7; if (k == 9) return nr_new(4, ns_id(q, 9), q->un, 0, q->kidns ? q->kidns : q->ns, 0, 0, name);
    return nr_new(k, ns_id(q, k), k == 5 && q->un ? q->un->up : k == 2 && q->mns ? q->mns->un : q->un, k == 5 ? q->un : 0, k == 4 ? q->ns : 0, k == 2 ? q->mns : 0, k == 6 ? q->uts : 0, name);
}
int ns_pinnable(struct inode *i) { struct nsr *r = i->priv; return r->k != 2 || (CUR->mns != r->mns && CUR->mns->id < r->mns->id); }      // a box can't hold itself, or one that could hold it
// Do we run things in o, or did we make it?
static int over(struct userns *o) {
    if (CUR->un == o) return ns_cap(21);
    for (struct userns *u = o; u; u = u->up) if (u->up == CUR->un) return ns_cap(21) || u->uid == CUR->euid;
    return 0;
}
static long join(struct nsr *r) {
    struct proc *p = CUR;
    if (r->k == 5) {
        if (r->un == p->un || p->nthreads > 1 || p->fsg) return -EINVAL; if (!r->un || !over(r->un)) return -EPERM;
        struct userns *o = p->un; r->un->ref++; p->un = r->un; p->cap[0] = p->cap[1] = ALLCAPS; un_put(o); return 0;
    }
    if (!over(r->own) || !ns_cap(21)) return -EPERM;
    if (r->k == 0) p->cgn = r->id; else if (r->k == 1) p->ipc = r->id; else if (r->k == 3) p->net = r->id;
    else if (r->k == 6) { struct uts *o = p->uts; if (r->uts) r->uts->ref++; p->uts = r->uts; if (o && !--o->ref) kfree(o); }
    else if (r->k == 4) { if (!inside(r->ns, p->ns)) return -EINVAL; ns_hold(r->ns); ns_put(p->kidns); p->kidns = r->ns; }
    else if (r->k == 7) return p->nthreads > 1 ? -EUSERS : 0;
    else { if (p->fsg || !ns_cap(18)) return p->fsg ? -EINVAL : -EPERM; mns_enter(r->mns); }
    return 0;
}
long do_setns(struct file *f, int fl) {
    int pidfd_pid(struct file *); static const u8 order[8] = { 5, 0, 1, 3, 6, 4, 7, 2 };
    if (f->op == &nr_fops) { struct nsr *r = f->i->priv; return fl && (u64)fl != kinds[r->k] ? -EINVAL : join(r); }
    int id = pidfd_pid(f); if (id < 0 || !fl || (u64)fl & ~BOXES) return -EINVAL;
    struct proc *q = proc_find(id); if (!q || !q->mns) return -ESRCH; if (!can_peek(q)) return -EPERM;
    struct dentry *d[8]; long e = 0; for (int i = 0; i < 8; i++) d[i] = (u64)fl & kinds[order[i]] ? ns_file(q, order[i], "") : 0;
    for (int i = 0; i < 8; i++) if (d[i]) { if (!e) e = join(d[i]->i->priv); d_put(d[i]); }
    return e;
}
// How many boxes may be made in here, counting the ones inside those
static long mx_rd(struct file *f, struct uio *u, u64 *pos) { (void)f; if (*pos) return 0; char b[16]; int n = snprintf(b, 16, "%d\n", CUR->un ? CUR->un->max : 63000); long r = uio_put(u, b, MIN((u64)n, u->left)); if (r > 0) *pos += (u64)r; return r; }
static long mx_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char b[16] = { 0 }; u64 n = MIN(u->left, 15ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; if (!CUR->un || !ns_cap(24)) return -EPERM;
    int v = 0; for (char *c = b; *c && *c != '\n'; c++) { if (*c < '0' || *c > '9' || v > 9999999) return -EINVAL; v = v * 10 + (*c - '0'); } CUR->un->max = v; *pos += n; return (long)n;
}
const struct fops maxun_fops = { .read = mx_rd, .write = mx_wr };

// Two processes can share one idea of where they are.
void fs_shared(void) {
    struct proc *me = CUR; if (!me->fsg) return;
    for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p != me && p->fsg == me->fsg && p->cwd) {
        d_get(me->cwd); d_get(me->root); d_put(p->cwd); d_put(p->root); p->cwd = me->cwd; p->root = me->root; p->umask = me->umask;
    }
}

// ---- seccomp: little programs that look at every call and say yes or no
struct bpf { u16 op; u8 jt, jf; u32 k; };
struct filter { int ref, n; struct filter *up; struct desk *l; struct bpf b[]; };
struct secdata { int nr; u32 arch; u64 ip, a[6]; };
enum { R_KILLP = 0x80000000u, R_KILL = 0, R_TRAP = 0x30000, R_ERRNO = 0x50000, R_NOTIF = 0x7FC00000, R_TRACE = 0x7FF00000, R_LOG = 0x7FFC0000, R_ALLOW = 0x7FFF0000 };

static int sane(struct bpf *b, int n) {
    for (int i = 0; i < n; i++) {
        u32 k = b[i].k; int left = n - i - 1;
        switch (b[i].op) {
        case 0x20: if (k & 3 || k >= sizeof(struct secdata)) return 0; break;
        case 0x34: case 0x94: if (!k) return 0; break;
        case 0x64: case 0x74: if (k > 31) return 0; break;
        case 0x60: case 0x61: case 0x02: case 0x03: if (k > 15) return 0; break;
        case 0x05: if (k >= (u32)left) return 0; break;
        case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: case 0x45: case 0x4D: if (b[i].jt >= left || b[i].jf >= left) return 0; break;
        case 0x80: case 0x81: case 0x00: case 0x01: case 0x07: case 0x87: case 0x06: case 0x16: case 0x84:
        case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x3C: case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x6C: case 0x7C: case 0xA4: case 0xAC: break;
        default: return 0;
        }
    }
    return n > 0 && (b[n - 1].op == 0x06 || b[n - 1].op == 0x16);
}
static u32 judge(struct filter *f, struct secdata *d) {
    u32 a = 0, x = 0, m[16] = { 0 };
    for (struct bpf *p = f->b;; p++) {
        u32 k = p->k; int y;
        switch (p->op) {
        case 0x20: a = *(u32 *)((u8 *)d + k); break;
        case 0x80: a = sizeof *d; break; case 0x81: x = sizeof *d; break;
        case 0x00: a = k; break; case 0x01: x = k; break; case 0x60: a = m[k]; break; case 0x61: x = m[k]; break; case 0x02: m[k] = a; break; case 0x03: m[k] = x; break;
        case 0x04: a += k; break; case 0x0C: a += x; break; case 0x14: a -= k; break; case 0x1C: a -= x; break; case 0x24: a *= k; break; case 0x2C: a *= x; break;
        case 0x34: a /= k; break; case 0x3C: if (!x) return 0; a /= x; break; case 0x94: a %= k; break;
        case 0x44: a |= k; break; case 0x4C: a |= x; break; case 0x54: a &= k; break; case 0x5C: a &= x; break; case 0xA4: a ^= k; break; case 0xAC: a ^= x; break;
        case 0x64: a <<= k; break; case 0x6C: a = x > 31 ? 0 : a << x; break; case 0x74: a >>= k; break; case 0x7C: a = x > 31 ? 0 : a >> x; break; case 0x84: a = -a; break;
        case 0x05: p += k; break;
        case 0x15: y = a == k; goto j; case 0x1D: y = a == x; goto j; case 0x25: y = a > k; goto j; case 0x2D: y = a > x; goto j;
        case 0x35: y = a >= k; goto j; case 0x3D: y = a >= x; goto j; case 0x45: y = (a & k) != 0; goto j; case 0x4D: y = (a & x) != 0;
        j: p += y ? p->jt : p->jf; break;
        case 0x06: return k; case 0x16: return a; case 0x07: x = a; break; case 0x87: a = x; break;
        default: return 0;
        }
    }
}
static u32 verdict(struct registers *r, struct filter **who) {
    struct secdata d = { (int)r->rax, 0xC000003E, r->rip, { r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9 } };
    u32 best = R_ALLOW;
    for (struct filter *f = cur->sec; f; f = f->up) { u32 v = judge(f, &d); if ((i32)(v & 0xFFFF0000u) < (i32)(best & 0xFFFF0000u)) { best = v; if (who) *who = f; } }
    return best;
}
int sec_ok(struct registers *r) { u32 v = verdict(r, 0) & 0xFFFF0000u; return v == R_ALLOW || v == R_LOG; }
// The help desk: a filter can send a call to another program, which answers it for the one who asked. That one waits here meanwhile.
struct file *anon_file(const char *name, const struct fops *op, void *priv, u32 fl);
struct ask { struct ask *next; struct desk *l; struct task *t; u64 id; int st, err, at, *got; u32 fl, cx; long val; struct secdata d; struct file *give; struct waitq q; };      // st: 0 nobody has read it, 1 somebody has, 2 answered
struct desk { struct filter *f; struct ask *first; struct waitq q, done; }; static u64 askid;
static struct ask *find(struct desk *l, u64 id) { for (struct ask *a = l->first; a; a = a->next) if (a->id == id && a->st == 1) return a; return 0; }
static void unask(struct ask *a) {
    if (!a->l) return;
    for (struct ask **p = &a->l->first; *p; p = &(*p)->next) if (*p == a) { *p = a->next; break; }
    if (a->give) file_put(a->give); a->give = 0; wq_wake(&a->l->done, POLLIN); a->l = 0;
}
static int asked(struct registers *r, struct filter *f) {
    if (!f || !f->l) { r->rax = (u64)-ENOSYS; return 1; }
    struct ask a = { .l = f->l, .t = cur, .id = ++askid, .d = { (int)r->rax, 0xC000003E, r->rip, { r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9 } } }, **p = &f->l->first;
    while (*p) p = &(*p)->next; *p = &a; wq_wake(&f->l->q, POLLIN); long e = 0;
    while (a.st < 2 && !e) {
        if (a.give) { struct file *g = a.give; a.give = 0; int n = a.at >= 0 ? (int)fd_swap(g, a.at, (int)a.cx) : fd_install(g, 0, (int)a.cx); if (a.got) *a.got = n; a.got = 0; if (a.fl & 2 && n >= 0) { a.st = 2; a.val = n; a.err = 0; a.fl = 0; } if (a.l) wq_wake(&a.l->done, POLLIN); continue; }
        e = sleep_on(&a.q, FOREVER);
    }
    unask(&a); if (a.st == 2 && a.fl & 1) return 0;          // "go ahead, do it yourself"
    r->rax = (u64)(a.st < 2 ? e : a.err ? a.err : a.val); return 1;
}
static long dk_ioctl(struct file *g, u32 cmd, u64 at) {
    struct desk *l = g->priv; struct ask *a; u64 id;
    if (cmd == 0xC0502100) {        // the next question, please
        struct { u64 id; u32 pid, fl; struct secdata d; } n; u8 *z = (u8 *)&n; if (GET(n, at)) return -EFAULT;
        for (u32 i = 0; i < sizeof n; i++) if (z[i]) return -EINVAL;
        for (;;) { a = l->first; while (a && a->st) a = a->next; if (a) break; if (!l->f) return -ENOENT; int e = sleep_on(&l->q, FOREVER); if (e) return e; }
        n.id = a->id; n.pid = (u32)ns_tid(a->t); n.d = a->d; a->st = 1; if (PUT(at, n)) { a->st = 0; return -EFAULT; } wq_wake(&l->q, POLLOUT); return 0;
    }
    if (cmd == 0xC0182101) {        // the answer
        struct { u64 id; long val; int err; u32 fl; } n; if (GET(n, at)) return -EFAULT;
        if (n.fl & ~1u || (n.fl && (n.err || n.val))) return -EINVAL;
        if (!(a = find(l, n.id))) return -ENOENT;
        a->st = 2; a->val = n.val; a->err = n.err; a->fl = n.fl; wq_wake(&a->q, 1); return 0;
    }
    if (cmd == 0x40082102 || cmd == 0x80082102) return GET(id, at) ? -EFAULT : find(l, id) ? 0 : -ENOENT;      // still waiting?
    if (cmd == 0x40182103) {        // an open file for the one who asked. They put it away themselves, it's their table
        struct { u64 id; u32 fl, src, at, cx; } n; if (GET(n, at)) return -EFAULT;
        if (n.fl & ~3u || n.cx & ~(u32)O_CLOEXEC || (n.at && !(n.fl & 1)) || (n.fl & 1 && n.at > 0x7FFFFFFF)) return -EINVAL;
        struct file *s = fd_file((int)n.src); if (!s) return -EBADF;
        if (!(a = find(l, n.id))) { file_put(s); return -ENOENT; } if (a->give) { file_put(s); return -EBUSY; }
        a->give = s; a->at = n.fl & 1 ? (int)n.at : -1; a->cx = !!n.cx; a->fl = n.fl & 2; int got = 1 << 31; a->got = &got; wq_wake(&a->q, 1);
        for (int e = 0; got == 1 << 31;) {
            for (a = l->first; a && a->id != n.id; a = a->next);
            if (!a) return -ENOENT;
            if (e) { a->got = 0; if (a->give == s) { a->give = 0; file_put(s); } return e; }
            e = sleep_on(&l->done, FOREVER);
        }
        return got;
    }
    return -EINVAL;
}
static u32 dk_poll(struct file *g, struct waitq **q) { struct desk *l = g->priv; u32 e = l->f ? 0 : POLLHUP; q[0] = &l->q; for (struct ask *a = l->first; a; a = a->next) e |= !a->st ? POLLIN : a->st == 1 ? POLLOUT : 0; return e; }
static void dk_close(struct file *g) { struct desk *l = g->priv; if (l->f) l->f->l = 0; while (l->first) { struct ask *a = l->first; unask(a); if (a->st < 2) { a->st = 2; a->err = -ENOSYS; a->fl = 0; } wq_wake(&a->q, 1); } kfree(l); }
static const struct fops dk_fops = { .ioctl = dk_ioctl, .poll = dk_poll, .close = dk_close };

// The one who's watching gets to see the call first, and may change it or answer it
static int shown(struct registers *r, u32 v) {
    struct task *t = cur; if (!t->trp || !(t->topt & 0x80)) { r->rax = (u64)-ENOSYS; return 1; }
    r->rax = (u64)-ENOSYS; t->tmsg = v & 0xFFFF; t->tsys = 3; pt_stop(SIGTRAP, 7, 0); t->tsys = 0;
    if ((long)r->err_code < 0) return 1;
    r->rax = r->err_code; return 0;
}
// 1: the call has been dealt with, whatever is in rax is the answer.
int sec_enter(struct registers *r) {
    struct filter *who = 0; u32 v = verdict(r, &who), act = v & 0xFFFF0000u; int nr = (int)r->rax; void sig_force(int, struct siginfo *);
    if (act == R_TRACE) { if (shown(r, v)) return 1; v = verdict(r, &who); act = v & 0xFFFF0000u; nr = (int)r->rax; if (act == R_TRACE) return 0; }       // it may be a different call by now, so once more
    if (act == R_ALLOW || act == R_LOG) return 0;
    if (g_trace) kprintf("[%d %s] filter says %x to call %d\n", cur->tid, cur->comm, v, nr);
    if (act == R_ERRNO) { r->rax = (u64)-(long)MIN(v & 0xFFFF, 4095u); return 1; }
    if (act == R_NOTIF) return asked(r, who);
    if (act == R_TRAP) {
        struct siginfo si = { .signo = SIGSYS, .err = (int)(v & 0xFFFF), .code = 1 }; si.f.addr = r->rip; *(int *)(si.raw + 8) = nr; *(u32 *)(si.raw + 12) = 0xC000003E;
        sig_force(SIGSYS, &si); return 1;                 // rax still holds the number, the handler wants it there
    }
    kprintf("[%d %s] made call %d after promising not to\n", cur->tid, cur->comm, nr);
    if (act == R_KILL && CUR->nthreads > 1) task_exit(SIGSYS);
    proc_exit(SIGSYS);
}
void sec_get(struct filter *f) { if (f) f->ref++; }
int sec_count(struct filter *f) { int n = 0; for (; f; f = f->up) n++; return n; }
void sec_put(struct filter *f) { while (f && !--f->ref) { struct filter *u = f->up; if (f->l) { f->l->f = 0; wq_wake(&f->l->q, POLLHUP); } kfree(f); f = u; } }
static int under(struct filter *low, struct filter *f) { if (!low) return 1; for (; f; f = f->up) if (f == low) return 1; return 0; }

static long install(u64 up, u32 fl) {
    struct { u16 n, p[3]; u64 b; } h;
    if (GET(h, up)) return -EFAULT;
    if (!h.n || h.n > 4096) return -EINVAL;
    if (!CUR->nnp && !ns_cap(21)) return -EACCES;
    int all = h.n; for (struct filter *f = cur->sec; f; f = f->up) { all += f->n + 4; if (fl & 8 && f->l) return -EBUSY; }
    if (all > 32768) return -ENOMEM;
    struct filter *f = kmalloc(sizeof *f + h.n * 8ull); f->ref = 1; f->n = h.n; f->up = 0; f->l = 0;
    if (copy_in(f->b, h.b, h.n * 8ull)) { kfree(f); return -EFAULT; }
    if (!sane(f->b, h.n)) { kfree(f); return -EINVAL; }
    if (fl & 1) for (struct task *t = CUR->threads; t; t = t->tnext) if (t != cur && !under(t->sec, cur->sec)) { kfree(f); return fl & 16 ? -ESRCH : t->utid; }
    int fd = 0; if (fl & 8) { struct desk *l = kzalloc(sizeof *l); fd = fd_install(anon_file("anon_inode:seccomp notify", &dk_fops, l, O_RDWR), 0, 1); if (fd < 0) { kfree(f); return fd; } l->f = f; f->l = l; }
    f->up = cur->sec; cur->sec = f; cur->seccomp = 2;
    if (fl & 1) for (struct task *t = CUR->threads; t; t = t->tnext) if (t != cur) { struct filter *o = t->sec; f->ref++; __atomic_store_n(&t->sec, f, __ATOMIC_RELEASE); t->seccomp = 2; sec_put(o); }
    return fd;
}
long do_seccomp(u32 op, u32 fl, u64 arg) {
    static const struct bpf strict[] = { { 0x20, 0, 0, 0 }, { 0x15, 4, 0, 0 }, { 0x15, 3, 0, 1 }, { 0x15, 2, 0, 60 }, { 0x15, 1, 0, 15 }, { 0x06, 0, 0, R_KILL }, { 0x06, 0, 0, R_ALLOW } };
    if (op == 0) { if (fl || arg || cur->sec) return -EINVAL; struct filter *f = kmalloc(sizeof *f + sizeof strict); f->ref = 1; f->n = ARRLEN(strict); f->up = 0; f->l = 0; memcpy(f->b, strict, sizeof strict); cur->sec = f; cur->seccomp = 1; return 0; }
    if (op == 1) return fl & ~0x1Fu || (fl & 0x19) == 9 ? -EINVAL : install(arg, fl);
    if (op == 2) { u32 a; if (fl) return -EINVAL; if (GET(a, arg)) return -EFAULT; return a == R_KILLP || a == R_KILL || a == R_TRAP || a == R_ERRNO || a == R_NOTIF || a == R_TRACE || a == R_LOG || a == R_ALLOW ? 0 : -EOPNOTSUPP; }
    if (op == 3) { u16 z[3] = { 80, 24, sizeof(struct secdata) }; return fl ? -EINVAL : PUT(arg, z) ? -EFAULT : 0; }
    return -EINVAL;
}
