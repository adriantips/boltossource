// Mounts, and who gets to see which. Every mount keeps names of its own, so a name always knows which way is up,
// and two sandboxes can have the same folder in two places without stepping on each other.
#include "k.h"
#define CUR cur->p
enum { RO = 1, NOSUID = 2, NODEV = 4, NOEXEC = 8, KEEP = RO | NOSUID | NODEV | NOEXEC | 1024 | 2048 };
struct mns *g_mns; static struct mns *all; extern struct sb *g_sbs; void ext2_seal(struct sb *);

static int busy, stamp; static struct waitq bq;
static struct task *who; static struct mns *late; static void drop(struct mns *n);
static void grab(void) { while (busy) sleep_hard(&bq); busy = 1; who = cur; }
static long letgo(long r) { while (late) { struct mns *n = late; late = n->late; drop(n); } busy = 0; who = 0; wq_wake(&bq, 1); return r; }

static struct mnt *mnt_new(struct sb *s, struct inode *i, const char *src, const char *sub, int fl) {
    static int ids = 20; static u64 dev = 20; if (!s->dev) s->dev = dev++;
    struct mnt *m = kzalloc(sizeof *m); m->id = ids++; m->sb = s; m->fl = fl; m->sub = kstrdup(sub); strlcpy(m->src, src, sizeof m->src);
    if (!s->nm++) { struct sb **q = &g_sbs; while (*q) q = &(*q)->next; *q = s; s->next = 0; sb_watch(s); }
    inode_get(i); m->root = d_attach(0, "", i); m->root->sb = s; m->root->hash = 1; m->root->m = m; return m;
}
// The last name on it is gone.
void mnt_free(struct mnt *m) {
    struct sb *s = m->sb; kfree((void *)m->sub); kfree(m); if (--s->nm) return;
    sb_leave(s); if (s->sync) ext2_seal(s);
    slock(&g_sbl); for (struct sb **q = &g_sbs; *q; q = &(*q)->next) if (*q == s) { *q = s->next; break; } sunlock(&g_sbl);
    struct dentry *r = s->root; s->root = 0; if (r) { r->hash = 0; d_put(r); }
    if (s->bye) s->bye(s);
}
static void last(struct mnt *m, struct mns *n) {              // to the end of the list, with everything on it, so parents always come first
    struct mnt **q = &n->list; while (*q && *q != m) q = &(*q)->next;
    if (*q) *q = m->next;
    for (q = &n->list; *q; ) q = &(*q)->next;
    *q = m; m->next = 0; m->ord = ++stamp;
    for (struct mnt *c = n->list, *x; c; c = x) { x = c->next; if (c->up == m && c->ord < m->ord) { last(c, n); x = n->list; } }
}
static void hang(struct mnt *m, struct dentry *at, struct mns *n) {       // eats the hold on at
    m->ns = n; m->up = at ? at->m : 0; m->at = at;
    D_MOVE(); if (at) { at->mnt = m->root; m->root->covered = at; } else n->root = m->root; D_MOVE();
    last(m, n);
}
static void unhang(struct mnt *m) { struct dentry *a = m->at; if (!a) return; D_MOVE(); a->mnt = 0; m->root->covered = 0; D_MOVE(); m->at = 0; m->up = 0; d_put(a); }
static void doom(struct mnt *m) { m->dead = 1; for (struct mnt *c = m->ns->list; c; c = c->next) if (c->up == m && !c->dead) doom(c); }
static void gone(struct mnt *m) {
    struct mns *n = m->ns; struct mnt *k = 0; doom(m);
    for (struct mnt **q = &n->list, *c; (c = *q); ) if (c->dead) { *q = c->next; c->next = k; k = c; } else q = &c->next;
    for (struct mnt *c = k; c; c = c->next) { c->ns = 0; unhang(c); }
    vfs_forget(0);
    for (struct mnt *c = k, *x; c; c = x) { x = c->next; c->next = 0; d_put(c->root); }
}
static void drop(struct mns *n) {
    if (--n->ref) return;
    if (n->root) gone(n->root->m);
    for (struct mns **q = &all; *q; q = &(*q)->next) if (*q == n) { *q = n->next; break; }
    un_put(n->un); kfree(n);
}
void mns_put(struct mns *n) {
    if (!n) return; if (n->ref > 1) { n->ref--; return; }
    if (busy && who == cur) { n->late = late; late = n; return; }      // taking one box down let go of another
    grab(); drop(n); letgo(0);
}
static int under(struct dentry *d, struct dentry *top) { for (; d; d = d->parent) if (d == top) return 1; return 0; }
// How to get from top to d, both on the same mount. With a slash in front of every name.
static char *steps(struct dentry *d, struct dentry *top) {
    u64 n = 1; for (struct dentry *k = d; k && k != top; k = k->parent) n += strlen(k->name) + 1;
    char *b = kmalloc(n); b[--n] = 0; for (struct dentry *k = d; k && k != top; k = k->parent) { u64 l = strlen(k->name); n -= l; memcpy(b + n, k->name, l); b[--n] = '/'; }
    return b;
}
static struct dentry *twin(struct dentry *d, struct dentry *top, struct dentry *to) {       // the same spot in another copy, held. Or nothing
    if (!under(d, top)) return 0;
    char *b = steps(d, top), *p = b; d_get(to);
    while (*p) { char *e = ++p; while (*e && *e != '/') e++; char c = *e; *e = 0; struct dentry *x = d_lookup(to, p); *e = c; p = e; d_put(to); if (IS_ERR(x)) { to = 0; break; } if (!x->i) { d_put(x); to = 0; break; } to = x; }
    kfree(b); return to;
}
static struct dentry *down(struct dentry *d) { while (d->mnt) { struct dentry *m = d->mnt; d_get(m); d_put(d); d = m; } return d; }
static struct dentry *spot(const char *p, int fl) { struct dentry *d = path_walk(0, p, fl, 0); return IS_ERR(d) ? d : down(d); }
// Everything mounted below top goes onto the copy as well.
static void kids(struct mnt *m, struct dentry *top, struct mnt *copy, struct mns *n) {
    struct mns *o = m->ns; for (struct mnt *c = o->list; c; c = c->next) c->copy = 0;
    int lim = stamp; m->copy = copy;
    for (struct mnt *c = o->list; c; c = c->next) {
        if (c == m || c->ord > lim || !c->up || !c->up->copy || (c->up == m && !under(c->at, top))) continue;
        struct dentry *d = twin(c->at, c->up == m ? top : c->up->root, c->up->copy->root); if (!d) continue;
        struct mnt *k = mnt_new(c->sb, c->root->i, c->src, c->sub, c->fl); k->lock = c->lock; k->set = c->set; k->ty = c->ty; k->hid = c->hid; c->copy = k; hang(k, down(d), n);
    }
}
static struct dentry *moved(struct dentry *d, struct mns *n) {
    struct mnt *m = d->m; struct dentry *x = m && m->copy ? twin(d, m->root, m->copy->root) : 0; if (!x) { x = n->root; d_get(x); } d_put(d); return x;
}
void mns_copy(struct proc *p) {
    grab(); struct mns *o = p->mns, *n = kzalloc(sizeof *n); static int ids = 1; n->ref = 1; n->id = ids++; n->un = p->un; if (n->un) n->un->ref++; n->next = all; all = n;
    struct mnt *r = o->root->m, *c = mnt_new(r->sb, r->root->i, r->src, r->sub, r->fl); c->set = r->set; c->ty = r->ty; hang(c, 0, n); kids(r, r->root, c, n);
    if (n->un != o->un) for (struct mnt *k = n->list; k; k = k->next) { k->lock = k != c; k->set = k->fl & KEEP; }
    p->cwd = moved(p->cwd, n); p->root = moved(p->root, n); p->mns = n; drop(o); letgo(0);
}

// Root can, and so can whoever is in charge of the box these mounts belong to.
static int boss(void) {
    if (!CUR->un) return !CUR->euid;
    if (!ns_cap(21)) return 0;
    for (struct userns *u = CUR->mns->un; u; u = u->up) if (u == CUR->un) return 1;
    return 0;
}
void mns_enter(struct mns *n) {
    struct proc *p = CUR; struct mns *o = p->mns; struct dentry *r = n->root; while (r->mnt) r = r->mnt;
    n->ref++; d_get(r); d_get(r); d_put(p->cwd); d_put(p->root); p->cwd = p->root = r; p->mns = n; mns_put(o);
}
static int mine(struct mnt *m) { return m && m->ns == CUR->mns; }
int ns_pinnable(struct inode *i);
static long bind(const char *from, const char *to, int rec) {
    struct dentry *x = spot(from, 0); if (IS_ERR(x)) return PTR_ERR(x);
    struct dentry *y = spot(to, 0); if (IS_ERR(y)) { d_put(x); return PTR_ERR(y); }
    struct mnt *m = x->m; long r = 0;
    if (x->i->sb == &g_nsfs && !m) {        // a box can be pinned to a file, so it stays when nobody's in it
        if (!mine(y->m) || !ns_pinnable(x->i)) r = -EINVAL; else if (S_ISDIR(y->i->mode)) r = -ENOTDIR;
        if (r) d_put(y); else { struct mnt *k = mnt_new(&g_nsfs, x->i, "nsfs", x->name, 0); hang(k, y, y->m->ns); } d_put(x); return r;
    }
    if (!m || !m->ns || !mine(y->m)) r = -EINVAL; else if (!S_ISDIR(x->i->mode) != !S_ISDIR(y->i->mode)) r = -ENOTDIR;
    else if (!rec) { for (struct mnt *c = m->ns->list; c; c = c->next) if (c->up == m && c->lock && under(c->at, x)) r = -EINVAL; }     // that would show what's underneath
    if (r) { d_put(x); d_put(y); return r; }
    char *s = steps(x, m->root), *t = kmalloc(strlen(s) + strlen(m->sub) + 1); strcpy(t, m->sub[1] ? m->sub : ""); strcat(t, s); if (!*t) strcpy(t, "/");
    struct mnt *k = mnt_new(m->sb, x->i, m->src, t, m->fl); kfree(s); kfree(t); k->set = m->set; k->ty = m->ty;
    if (rec) kids(m, x, k, y->m->ns);
    hang(k, y, y->m->ns); d_put(x); return 0;
}
static u32 opt(const char *o, const char *k, u32 base, u32 v) { const char *p = o ? strstr(o, k) : 0; if (!p) return v; v = 0; for (p += strlen(k); *p >= '0' && *p <= '9'; p++) v = v * base + (u32)(*p - '0'); return v; }
struct inode *blockdev_inode(u64 rdev); extern struct sb *g_sysctl;
static long fresh(const char *s, const char *t, const char *ty, int fl, const char *op) {
    struct sb *n = 0; struct inode *top = 0; const char *as = 0; int boxed = CUR->un != 0;
    if (!strcmp(ty, "tmpfs") || !strcmp(ty, "ramfs") || !strcmp(ty, "mqueue")) {
        u32 u = opt(op, "uid=", 10, ~0u), g = opt(op, "gid=", 10, ~0u); n = tmpfs_new(opt(op, "mode=", 8, 01777) & 07777); struct inode *i = n->root->i;
        i->uid = CUR->euid; i->gid = CUR->egid; if (u != ~0u) { u = uid_out(u); if (u == ~0u) return -EINVAL; i->uid = u; } if (g != ~0u) { g = gid_out(g); if (g == ~0u) return -EINVAL; i->gid = g; }
    }
    else if (!strcmp(ty, "proc")) n = procfs_new(); else if (!strcmp(ty, "sysfs")) n = sysfs_new();
    else if (!strcmp(ty, "devpts")) { struct dentry *d = path_walk(g_root, "dev/pts", 0, 0); if (IS_ERR(d)) return PTR_ERR(d); n = d->sb; top = d->i; as = "devpts"; d_put(d); }
    else if (boxed) return -EPERM;
    else if (!strcmp(ty, "devtmpfs")) n = devfs_new();
    else if (!strcmp(ty, "ext2") || !strcmp(ty, "ext3") || !strcmp(ty, "ext4") || !strcmp(ty, "vfat") || !strcmp(ty, "msdos") || !strcmp(ty, "exfat") || !strcmp(ty, "auto") || !*ty) {
        struct dentry *x = path_walk(0, s, 0, 0); if (IS_ERR(x)) return PTR_ERR(x); struct inode *bi = (x->i->mode & S_IFMT) == S_IFBLK ? blockdev_inode(x->i->rdev) : 0; d_put(x); if (!bi) return -ENOTBLK;
        for (n = g_sbs; n && n->disk != bi->priv; n = n->next) ;      // a second place for a disk that's mounted already shows the very same thing. Not by its number: a stick that comes back has the old one's
        if (n && !n->nm) return -EBUSY; if (n) goto have;
        int fat = ty[0] == 'v' || ty[0] == 'm' || !strcmp(ty, "exfat"); n = fat ? ERR_PTR(-EINVAL) : ext2_mount(bi, (fl & RO) | (!strcmp(s, "/dev/keep0") ? 2 : 0)); struct sb *fat_mount(struct inode *, int, const char *); if (IS_ERR(n) && (fat || ty[0] != 'e')) n = fat_mount(bi, fl & RO, op); if (IS_ERR(n)) return PTR_ERR(n);
    have:;
    }
    else return -ENODEV;
    struct dentry *y = spot(t, 0); long r = IS_ERR(y) ? PTR_ERR(y) : !S_ISDIR(y->i->mode) ? -ENOTDIR : !mine(y->m) ? -EINVAL : 0;
    if (r) { if (!IS_ERR(y)) d_put(y); if (!n->nm) { ext2_seal(n); struct dentry *d = n->root; n->root = 0; d->hash = 0; d_put(d); if (n->bye) n->bye(n); } return r; }
    if (!n->nm) strlcpy(n->src, s, sizeof n->src);
    struct mnt *m = mnt_new(n, top ? top : n->root->i, s, "/", fl); m->ty = as; hang(m, y, y->m->ns);
    if (!strcmp(ty, "proc") && g_sysctl) { struct dentry *d = d_lookup(m->root, "sys"); if (!IS_ERR(d) && d->i) { struct mnt *k = mnt_new(g_sysctl, g_sysctl->root->i, "proc", "/", fl); k->hid = 1; k->lock = boxed; hang(k, d, m->ns); } else if (!IS_ERR(d)) d_put(d); }
    return 0;
}
static long move(const char *from, const char *to) {
    struct dentry *x = spot(from, 0); if (IS_ERR(x)) return PTR_ERR(x); struct dentry *y = spot(to, 0); if (IS_ERR(y)) { d_put(x); return PTR_ERR(y); }
    struct mnt *m = x->m; long r = !mine(m) || !mine(y->m) || m->root != x || !m->at || m->lock ? -EINVAL : !S_ISDIR(x->i->mode) != !S_ISDIR(y->i->mode) ? -ENOTDIR : 0;
    for (struct mnt *k = y->m; k && !r; k = k->up) if (k == m) r = -ELOOP;
    if (!r) { unhang(m); hang(m, y, y->m->ns); } else d_put(y);
    d_put(x); return r;
}
long do_mount(const char *s, const char *t, const char *ty, u32 d, const char *op) {
    if (!boss()) return -EPERM;
    int fl = (int)(d & KEEP); grab();
    if (d & 0x20) {
        struct dentry *x = spot(t, 0); if (IS_ERR(x)) return letgo(PTR_ERR(x)); struct mnt *m = x->m; long r = 0;
        if (!mine(m)) r = -EINVAL; else if ((m->set & KEEP) & ~fl) r = -EPERM;
        else if (d & 0x1000 || CUR->un) m->fl = fl; else { if ((d & RO) && !m->sb->ro) sb_writeback(m->sb, 1); if (m->sb->again) r = m->sb->again(m->sb, (int)(d & RO) | (op && strstr(op, "force") ? 2 : 0)); else m->sb->ro = d & RO; if (!r) m->fl = fl & ~RO; }
        d_put(x); return letgo(r);
    }
    if (d & 0x1000) return letgo(bind(s, t, !!(d & 0x4000)));
    if (d & 0x1E0000) { struct dentry *x = path_walk(0, t, 0, 0); if (!IS_ERR(x)) d_put(x); return letgo(IS_ERR(x) ? PTR_ERR(x) : 0); }        // changes never travel between boxes, so there's nothing to turn off
    if (d & 0x2000) return letgo(move(s, t));
    return letgo(fresh(s, t, ty, fl, op));
}
// Is anybody in there, besides those we know of? A processor may be halfway through letting go of a file it had put aside, and only waits for the big lock. That's not using it.
static int used(struct mnt *m, struct mns *n, int known) {
    int kids = 0; if (n) for (struct mnt *c = n->list; c; c = c->next) kids += c->up == m;
    for (u64 ns = 500000;; ns *= 2) { vfs_forget(m); if (m->root->ref <= known + kids) return 0; if (ns > 8000000) return 1; sleep_for(ns); }
}
long do_umount(const char *t, u32 fl) {
    if (!boss()) return -EPERM;
    grab(); struct dentry *x = spot(t, fl & 8 ? LK_NOFOLLOW : 0); if (IS_ERR(x)) return letgo(PTR_ERR(x));
    struct mnt *m = x->m; long r = !mine(m) || x != m->root || m->lock || !m->at ? -EINVAL : 0;
    if (!r && !(fl & 2)) {
        for (struct mnt *c = m->ns->list; c; c = c->next) if (c->up == m && !c->hid) r = -EBUSY;
        if (!r) { if (m->sb->sync) sb_writeback(m->sb, 1); if (used(m, m->ns, 2)) r = -EBUSY; }
        // A stick that's being pulled out leaves every box, unless one is still using it
        int here = 0; for (struct mnt *c = g_mns->list; c; c = c->next) here += c->sb == m->sb;
        if (!r && m->ns == g_mns && here == 1 && m->sb->sync && m->sb->nm > 1) for (int go = 0; go < 2 && !r; go++) for (struct mns *n = all; n; n = n->next) if (n != g_mns) for (struct mnt *c = n->list, *k; c; c = k) { k = c->next; if (c->sb != m->sb || !c->at) continue; if (go) { gone(c); k = n->list; } else if (used(c, 0, 1)) r = -EBUSY; }
    }
    d_put(x); if (!r) gone(m);
    return letgo(r);
}
long do_pivot(const char *a, const char *b) {
    if (!boss()) return -EPERM;
    grab(); struct dentry *x = spot(a, 0); if (IS_ERR(x)) return letgo(PTR_ERR(x)); struct dentry *y = spot(b, 0); if (IS_ERR(y)) { d_put(x); return letgo(PTR_ERR(y)); }
    struct dentry *o = CUR->root; struct mnt *n = x->m, *old = o->m; struct mns *ns = CUR->mns; long r = 0; int in = 0;
    if (!S_ISDIR(x->i->mode) || !S_ISDIR(y->i->mode)) r = -ENOTDIR; else if (!mine(n) || !mine(old) || !mine(y->m) || x != n->root || o != old->root || !n->at || n->lock) r = -EINVAL; else if (n == old) r = -EBUSY;
    else { for (struct mnt *k = y->m; k; k = k->up) if (k == n) in = 1; if (!in) r = -EINVAL; }
    if (r) { d_put(x); d_put(y); return letgo(r); }
    struct dentry *at = old->at; if (at) d_get(at);
    unhang(n); if (at) unhang(old); hang(n, at, ns); if (!at && ns == g_mns) g_root = x; n->lock = old->lock; old->lock = 0; hang(old, y, ns);
    for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p->mns == ns) { if (p->root == o) { d_get(x); p->root = x; d_put(o); } if (p->cwd == o) { d_get(x); p->cwd = x; d_put(o); } }
    d_put(x); return letgo(0);
}
long vfs_mount(struct sb *s, const char *at) {          // the kernel's own, before there's anybody to ask
    if (!g_mns) { g_mns = kzalloc(sizeof *g_mns); g_mns->ref = 1; g_mns->next = 0; all = g_mns; struct mnt *m = mnt_new(s, s->root->i, s->src, "/", 0); hang(m, 0, g_mns); g_root = m->root; return 0; }
    struct dentry *d = path_walk(g_root, at + 1, 0, 0); if (IS_ERR(d)) return PTR_ERR(d);
    struct mnt *m = mnt_new(s, s->root->i, s->src, "/", 0); m->hid = !strcmp(s->src, "hidden"); hang(m, down(d), g_mns); return 0;
}
// Where a disk shows up, the first place of several
int mnt_of(u64 rdev, char *path, int cap) { if (g_mns) for (struct mnt *m = g_mns->list; m; m = m->next) if (m->sb->dev == rdev && m->sb->fsync && m->at) { d_path(m->root, path, cap); return 1; } return 0; }
