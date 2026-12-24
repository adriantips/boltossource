// ext2 and ext3 with 4 KiB blocks, read and write. Metadata lives in the disk's own page cache. With a journal (journal.c) every
// change is all or nothing, and a disk that has none gets checked before we write to it again.
// Order of the locks: ns (names) or ml (a file's block map) first, then the journal, then wl (file data on its way out).
#include "journal.h"
#include "keep.h"

#define WMAX 64
#define WSEG 64
struct wseg { struct e2sb *e; u32 at; int n, out; void *v[WMAX]; };          // file data that lies in a row on the disk. out: how much of it the disk still has to do
struct e2sb {
    struct bdev *b; struct sb *s; u32 nblk, nino, bpg, ipg, isz, ngr, first, freeb, freei, lastg;
    struct inode *h[4096]; struct slock wl, ns; int dirty, sick, root, big;
    struct wseg w[WSEG]; u32 wh, wt, nerr; struct waitq wq;         // wh is being filled, wt is the oldest one still on its way. nerr: how many didn't make it
    struct jnl *j; u32 jino, moved;                                 // moved: how often a name went away
    struct page **hold[2], *held[2]; u32 nheld[2];                  // freed in a change that isn't safe yet, so nobody gets them. By group, for this change and the one before
    struct inode *orph;                                             // deleted but still open, or halfway through getting shorter
};
struct e2i { u32 b[15]; u32 goal, flags, gen, acl, last, seq, nerr; int touched, orph, ghost; u64 dsz; struct slock ml; struct inode *on, *op; };      // dsz: how much of it the disk knows about. seq: the last change that moved its data around
#define E(i) ((struct e2i *)(i)->priv)
#define SBI(i) ((struct e2sb *)(i)->sb->priv)
static void in(struct e2sb *e) { if (e->j) j_begin(e->j); }
static void out(struct e2sb *e) { if (e->j) j_end(e->j); }

static void forget(struct e2sb *e, u32 b) { struct bdev *d = e->b; if (d->wn && b >= d->wb && b < d->wb + (u64)d->wn) d->in->op->sync(d->in); cache_forget(d->in, b); }
// Halfway through a change there's no way back, so these two wait for memory instead of giving up.
static struct page *meta(struct e2sb *e, u32 b) { struct page *p; if (b >= e->nblk) return ERR_PTR(-EIO); while ((p = cache_get(e->b->in, b)) == ERR_PTR(-ENOMEM)) sleep_for(10000000); return p; }
static void mdirty(struct e2sb *e, struct page *p) { if (e->j) j_dirty(e->j, p); else cache_dirty(p); }
static struct page *meta0(struct e2sb *e, u32 b) { struct page *p; for (;;) { forget(e, b); p = cache_new(e->b->in, b, 1); if (!p) sleep_for(10000000); else if (!IS_ERR(p)) break; } pg_get(p); mdirty(e, p); return p; }
static u32 *gd(struct e2sb *e, u32 g, struct page **pp) { struct page *p = meta(e, 1 + g / 128); if (IS_ERR(p)) return 0; *pp = p; return (u32 *)((u8 *)pg_va(p) + g % 128 * 32); }
static void put_super(struct e2sb *e, int clean) {                  // 1 done with it, 0 in use, -1 just the numbers
    struct page *p = meta(e, 0); if (IS_ERR(p)) return; u8 *s = (u8 *)pg_va(p) + 1024;
    *(u32 *)(s + 12) = e->freeb; *(u32 *)(s + 16) = e->freei; *(u32 *)(s + 48) = (u32)(wall_ns() / 1000000000);
    if (clean >= 0) *(u16 *)(s + 58) = (u16)((*(u16 *)(s + 58) & ~1) | clean);
    if (e->j) *(u32 *)(s + 232) = e->orph ? (u32)e->orph->ino : 0;
    if (e->big && *(u32 *)(s + 76)) *(u32 *)(s + 100) |= 2;
    mdirty(e, p); pg_put(p);
}
// Something on this disk makes no sense. Carry on, and have it looked at before next time.
static void odd(struct e2sb *e, const char *what, u32 n) {
    static int said; if (said++ < 20) kprintf("[ext2] %s: %s (%u)\n", e->s->src, what, n);
    struct page *p = meta(e, 0); if (IS_ERR(p)) return; u8 *s = (u8 *)pg_va(p) + 1024; if (!e->s->ro && !(*(u16 *)(s + 58) & 2)) { *(u16 *)(s + 58) |= 2; in(e); mdirty(e, p); out(e); } pg_put(p);
}

// ---- bitmaps
static u32 bm_take(struct e2sb *e, u32 bmblk, u32 from, u32 n, u32 g) {      // g: which group, for blocks. Those on hold are left alone
    struct page *p = meta(e, bmblk); if (IS_ERR(p)) return ~0u;
    u64 *w = pg_va(p); u32 r = ~0u; struct page *h0 = g != ~0u && e->j ? e->hold[0][g] : 0, *h1 = g != ~0u && e->j ? e->hold[1][g] : 0; u64 *a = h0 ? pg_va(h0) : 0, *b = h1 ? pg_va(h1) : 0;
    for (u32 pass = 0; pass < 2 && r == ~0u; pass++, from = 0)
        for (u32 i = from; i < n;) { u32 q = i / 64; u64 v = ~(w[q] | (a ? a[q] : 0) | (b ? b[q] : 0)) & (~0ull << (i & 63)); if (!v) { i = (i | 63) + 1; continue; } u32 k = (i & ~63u) + (u32)__builtin_ctzll(v); if (k < n) { r = k; break; } i = k + 1; }
    if (r != ~0u) { w[r / 64] |= 1ull << (r & 63); mdirty(e, p); }
    pg_put(p); return r;
}
static u32 blk_alloc(struct e2sb *e, u32 goal) {
    if (e->b->keep && keep_left(e->b) < 256) return 0;
    if (goal >= e->nblk) goal = 0;
    u32 g0 = goal / e->bpg;
    for (u32 k = 0; k < e->ngr; k++) {
        u32 g = (g0 + k) % e->ngr; struct page *p; u32 *d = gd(e, g, &p); if (!d) return 0;
        u16 *cnt = (u16 *)(d + 3);
        if (cnt[0]) {
            u32 n = g == e->ngr - 1 ? e->nblk - g * e->bpg : e->bpg, r = bm_take(e, d[0], k ? 0 : goal % e->bpg, n, g);
            if (r != ~0u) { cnt[0]--; e->freeb--; e->dirty = 1; mdirty(e, p); pg_put(p); return g * e->bpg + r; }
        }
        pg_put(p);
    }
    return 0;
}
static void hold(struct e2sb *e, u32 b) {
    int k = e->j->seq & 1; u32 g = b / e->bpg; struct page *h = e->hold[k][g];
    if (!h) { h = j_page(e->j); if (e->hold[k][g]) { j_unpage(e->j, h); h = e->hold[k][g]; } else { zero_page(pg_va(h)); h->index = g; h->hnext = e->held[k]; e->held[k] = h; e->hold[k][g] = h; } }
    b %= e->bpg; ((u64 *)pg_va(h))[b / 64] |= 1ull << (b & 63); e->nheld[k]++;
}
static void unhold(void *fs, u32 seq) {
    struct e2sb *e = fs; int k = seq & 1;
    if (e->b->keep) for (struct page *h = e->held[k]; h; h = h->hnext) { u64 *w = pg_va(h); for (u32 i = 0; i < e->bpg;) { if (!(i & 63) && !w[i / 64]) { i += 64; continue; } u32 a = i; while (i < e->bpg && w[i / 64] >> (i & 63) & 1) i++; if (i > a) keep_drop(e->b, h->index * e->bpg + a, i - a); else i++; } }      // room on the stick again
    for (struct page *h = e->held[k], *n; h; h = n) { n = h->hnext; e->hold[k][h->index] = 0; j_unpage(e->j, h); } e->held[k] = 0; e->nheld[k] = 0;
}
// ---- file data on its way out. Many stretches at once, straight from the pages the file has in memory
static void wtold(void *arg, void **va, int n, long err) {
    struct wseg *w = arg; struct e2sb *e = w->e; (void)va; if (err) e->nerr++;
    if (w->out -= n) return;
    for (int k = 0; k < w->n; k++) pg_put(va_pg(w->v[k]));          // all together, because until now somebody could have read them from here
    while (e->wt != e->wh && !e->w[e->wt % WSEG].out) e->wt++;
    wq_wake(&e->wq, 1);
}
static void ship(struct e2sb *e) {
    struct wseg *w = &e->w[e->wh % WSEG]; if (!w->n) return;
    u64 c = e->b->whole->cost; u32 most = c ? (u32)MIN(MAX(500000000 / (c * WMAX), 4ull), (u64)WSEG - 1) : WSEG - 1;      // half a second of work, or the next one who needs to be sure waits forever
    while (e->wh - e->wt >= most) sleep_hard(&e->wq);
    w->e = e; w->out = w->n; e->w[++e->wh % WSEG].n = 0; bd_send(e->b, w->at, w->v, w->n, 1, wtold, w);
}
static long push(void *fs) { struct e2sb *e = fs; slock(&e->wl); ship(e); u32 upto = e->wh; sunlock(&e->wl); while ((i32)(e->wt - upto) < 0) sleep_hard(&e->wq); return 0; }       // whoever cares how it went looks at nerr
static struct wseg *packed(struct e2sb *e, u32 b, int n) {          // on its way out, the disk may not have it yet
    for (u32 k = e->wh;; k--) { struct wseg *w = &e->w[k % WSEG]; if ((k == e->wh ? w->n : w->out) && b < w->at + (u32)w->n && b + (u32)n > w->at) return w; if (k == e->wt) return 0; }
}
static void blk_free(struct e2sb *e, u32 b, int md) {               // md: it held something of ours, not somebody's file
    if (!b) return; if (b >= e->nblk) { odd(e, "a file points at a block that can't be", b); return; }
    if (!e->j && packed(e, b, 1)) push(e);
    if (e->j && md) j_forget(e->j, b);
    forget(e, b);
    struct page *p, *q; u32 *d = gd(e, b / e->bpg, &p); if (!d) return;
    q = meta(e, d[0]); if (IS_ERR(q)) { pg_put(p); return; }
    u8 *m = pg_va(q); u32 k = b % e->bpg;
    if (m[k / 8] & 1 << (k & 7)) { m[k / 8] &= (u8)~(1 << (k & 7)); mdirty(e, q); ((u16 *)(d + 3))[0]++; e->freeb++; e->dirty = 1; mdirty(e, p); if (e->j) hold(e, b); } else odd(e, "block freed twice", b);
    pg_put(q); pg_put(p);
}
// n blocks to spare, not counting the ones on hold unless letting go of them is what it takes
static int room(struct e2sb *e, u64 n) {
    if (e->freeb >= n + e->nheld[0] + e->nheld[1]) return 1;
    if (!e->j || e->freeb < n || cur->jn) return 0;
    j_sync(e->j); return e->freeb >= n + e->nheld[0] + e->nheld[1];
}

// ---- inode table
static u8 *itab(struct e2sb *e, u64 ino, struct page **pp) {
    u32 g = (u32)(ino - 1) / e->ipg, k = (u32)(ino - 1) % e->ipg; struct page *p; u32 *d = gd(e, g, &p); if (!d) return 0;
    u32 t = d[2]; pg_put(p); p = meta(e, t + k * e->isz / 4096); if (IS_ERR(p)) return 0;
    *pp = p; return (u8 *)pg_va(p) + k * e->isz % 4096;
}
static const struct iops e2_dir, e2_reg, e2_lnk;
static void setops(struct inode *i) { int d = S_ISDIR(i->mode), l = S_ISLNK(i->mode); i->op = d ? &e2_dir : l ? &e2_lnk : &e2_reg; i->fop = d ? &dir_fops : S_ISREG(i->mode) ? &reg_fops : 0; }
static struct inode *iget(struct e2sb *e, u64 ino) {
    if (!ino || ino > e->nino) return ERR_PTR(-EIO);
    struct inode *i;
    for (i = e->h[ino & 4095]; i; i = i->hnext) if (i->ino == ino) { inode_get(i); return i; }
    // Everything that may sleep comes before the second look, or two of us could end up with a copy each.
    struct e2i *x = kzalloc(sizeof *x); i = x ? inode_new(e->s, 0, 0, 0) : 0; if (!i) { kfree(x); return ERR_PTR(-ENOMEM); } x->nerr = e->nerr;
    struct page *p; u8 *r = itab(e, ino, &p); if (!r) { inode_put(i); kfree(x); return ERR_PTR(-EIO); }
    for (struct inode *o = e->h[ino & 4095]; o; o = o->hnext) if (o->ino == ino) { pg_put(p); inode_put(i); kfree(x); inode_get(o); return o; }
    i->priv = x; i->ino = ino; i->mode = *(u16 *)r;
    i->uid = *(u16 *)(r + 2) | (u32)*(u16 *)(r + 120) << 16; i->gid = *(u16 *)(r + 24) | (u32)*(u16 *)(r + 122) << 16; i->nlink = *(u16 *)(r + 26);
    i->size = *(u32 *)(r + 4); if (S_ISREG(i->mode)) i->size |= (u64)*(u32 *)(r + 108) << 32;
    i->at.sec = *(u32 *)(r + 8); i->ct.sec = *(u32 *)(r + 12); i->mt.sec = *(u32 *)(r + 16); i->at.nsec = i->ct.nsec = i->mt.nsec = 0;
    if (e->isz >= 160 && *(u16 *)(r + 128) >= 28) { i->ct.nsec = *(u32 *)(r + 132) >> 2; i->mt.nsec = *(u32 *)(r + 136) >> 2; i->at.nsec = *(u32 *)(r + 140) >> 2; i->ct.sec += (u64)(*(u32 *)(r + 132) & 3) << 32; i->mt.sec += (u64)(*(u32 *)(r + 136) & 3) << 32; i->at.sec += (u64)(*(u32 *)(r + 140) & 3) << 32; }
    i->blocks = *(u32 *)(r + 28); x->flags = *(u32 *)(r + 32); memcpy(x->b, r + 40, 60); x->gen = *(u32 *)(r + 100); x->acl = *(u32 *)(r + 104);
    x->dsz = i->size; x->ghost = !i->nlink;                         // a ghost is somebody's memory of a file that's gone, there's nothing left to delete
    if ((i->mode & S_IFMT) == S_IFCHR || (i->mode & S_IFMT) == S_IFBLK) i->rdev = x->b[0] ? x->b[0] : x->b[1];
    pg_put(p); setops(i);
    i->hnext = e->h[ino & 4095]; e->h[ino & 4095] = i;
    return i;
}
static long e_touch(struct inode *i) {
    struct e2sb *e = SBI(i); struct e2i *x = E(i); struct page *p; u8 *r, was[160]; u32 n = MIN(e->isz, 160u); if (i->sb->ro) return -EROFS;
    in(e); r = itab(e, i->ino, &p); if (!r) { out(e); return -EIO; }
    memcpy(was, r, n); u64 sz = S_ISREG(i->mode) ? x->dsz : i->size;           // while it's being cut short the blocks are still there, and so is the length
    *(u16 *)r = (u16)i->mode; *(u16 *)(r + 2) = (u16)i->uid; *(u16 *)(r + 120) = (u16)(i->uid >> 16); *(u16 *)(r + 24) = (u16)i->gid; *(u16 *)(r + 122) = (u16)(i->gid >> 16); *(u16 *)(r + 26) = (u16)i->nlink;
    *(u32 *)(r + 4) = (u32)sz; if (S_ISREG(i->mode)) *(u32 *)(r + 108) = (u32)(sz >> 32);
    *(u32 *)(r + 8) = (u32)i->at.sec; *(u32 *)(r + 12) = (u32)i->ct.sec; *(u32 *)(r + 16) = (u32)i->mt.sec;
    *(u32 *)(r + 20) = x->orph ? x->on ? (u32)x->on->ino : 0 : i->nlink ? 0 : (u32)(wall_ns() / 1000000000);       // when it was deleted, or who's next in that line
    if (e->isz >= 160) { if (*(u16 *)(r + 128) < 28) *(u16 *)(r + 128) = 32; *(u32 *)(r + 132) = (u32)i->ct.nsec << 2 | (u32)(i->ct.sec >> 32 & 3); *(u32 *)(r + 136) = (u32)i->mt.nsec << 2 | (u32)(i->mt.sec >> 32 & 3); *(u32 *)(r + 140) = (u32)i->at.nsec << 2 | (u32)(i->at.sec >> 32 & 3); }
    *(u32 *)(r + 28) = (u32)i->blocks; *(u32 *)(r + 32) = x->flags; memcpy(r + 40, x->b, 60); *(u32 *)(r + 100) = x->gen; *(u32 *)(r + 104) = x->acl;
    if (memcmp(was, r, n)) mdirty(e, p);
    if (sz >> 31 && !e->big) { e->big = 1; put_super(e, -1); }        // the disk says so when it has files over 2 GB
    pg_put(p); x->touched = 0; out(e);
    return 0;
}
// What still has to go if the power does: files without a name, and ones being cut short. The next start walks this list.
static void oadd(struct inode *i) { struct e2sb *e = SBI(i); struct e2i *x = E(i); if (!e->j || x->orph) return; x->orph = 1; x->op = 0; x->on = e->orph; if (e->orph) E(e->orph)->op = i; e->orph = i; put_super(e, -1); }
static struct inode *unhook(struct inode *i) { struct e2sb *e = SBI(i); struct e2i *x = E(i); struct inode *op = x->op; x->orph = 0; if (x->on) E(x->on)->op = op; if (op) E(op)->on = x->on; else e->orph = x->on; x->on = x->op = 0; return op; }
static void odel(struct inode *i) { if (!E(i)->orph) return; struct inode *op = unhook(i); if (op) e_touch(op); else put_super(SBI(i), -1); }

// ---- which disk block holds page x of this file
static u32 nalloc(struct inode *i, int zero) {
    struct e2sb *e = SBI(i); struct e2i *x = E(i); u32 b = blk_alloc(e, x->goal ? x->goal + 1 : (u32)((i->ino - 1) / e->ipg) * e->bpg);
    if (!b) return 0;
    x->goal = b; i->blocks += 8; x->touched = 1;
    if (zero) { struct page *p = meta0(e, b); if (IS_ERR(p)) return 0; pg_put(p); } else forget(e, b);
    return b;
}
static long bmap(struct inode *i, u64 x, int mk, u32 *o, int *run) {
    struct e2sb *e = SBI(i); struct e2i *v = E(i); u32 *slot; int lv; u64 k = x; *o = 0; if (run) *run = 1;
    if (x < 12) { if (!v->b[x] && mk) { v->b[x] = nalloc(i, 0); if (!v->b[x]) return -ENOSPC; } *o = v->b[x]; if (run && *o) while (x + (u64)*run < 12 && v->b[x + (u64)*run] == *o + (u32)*run) ++*run; return *o < e->nblk ? 0 : -EIO; }
    k -= 12; if (k < 1024) { slot = &v->b[12]; lv = 1; } else if ((k -= 1024) < 1024 * 1024) { slot = &v->b[13]; lv = 2; } else if ((k -= 1024 * 1024) < 1024ull * 1024 * 1024) { slot = &v->b[14]; lv = 3; } else return -EFBIG;
    if (!*slot) { if (!mk) return 0; if (!(*slot = nalloc(i, 1))) return -ENOSPC; }
    u32 b = *slot;
    while (lv--) {
        struct page *p = meta(e, b); if (IS_ERR(p)) return PTR_ERR(p);
        u32 *t = pg_va(p), n = (u32)(k >> (lv * 10)) & 1023;
        if (!t[n]) { if (!mk) { pg_put(p); return 0; } u32 nb = nalloc(i, lv > 0); if (!nb) { pg_put(p); return -ENOSPC; } t[n] = nb; mdirty(e, p); }
        b = t[n];
        if (!lv && run) while (n + (u32)*run < 1024 && t[n + (u32)*run] == b + (u32)*run) ++*run;
        pg_put(p);
    }
    *o = b; return b < e->nblk ? 0 : -EIO;
}
// A long one takes breaks, so the journal can keep up. If the lights go out in one of those, the list above gets it finished.
static void breathe(struct inode *i) { struct e2sb *e = SBI(i); if (!e->j || !j_full(e->j)) return; oadd(i); e_touch(i); j_end(e->j); j_begin(e->j); }
static void tree_free(struct e2sb *e, struct inode *i, u32 *slot, int lv, u64 base, u64 from) {   // drop everything at index >= from
    if (!*slot) return;
    u64 span = 1ull << (lv * 10);
    if (base + span <= from) return;
    if (lv) {
        struct page *p = meta(e, *slot); if (IS_ERR(p)) { odd(e, "can't read a block map", *slot); return; }
        u32 *t = pg_va(p); int any = 0;
        for (u32 k = 0; k < 1024; k++) if (t[k]) { u32 was = t[k]; tree_free(e, i, &t[k], lv - 1, base + ((u64)k << ((lv - 1) * 10)), from); if (t[k] != was) { mdirty(e, p); breathe(i); } if (t[k]) any = 1; }
        pg_put(p); if (any) return;
    }
    if (base < from) return;
    blk_free(e, *slot, lv || !S_ISREG(i->mode)); *slot = 0; i->blocks -= MIN(i->blocks, 8ull);
}
static void cut(struct inode *i, u64 f) {                           // blocks f and up. Inside
    struct e2sb *e = SBI(i); struct e2i *x = E(i);
    for (u64 k = f; k < 12; k++) tree_free(e, i, &x->b[k], 0, k, f);
    tree_free(e, i, &x->b[12], 1, 12, f); tree_free(e, i, &x->b[13], 2, 12 + 1024, f); tree_free(e, i, &x->b[14], 3, 12 + 1024 + 1048576, f);
    if (!f) x->goal = 0;
}
static long e_trunc(struct inode *i, u64 n) {
    struct e2sb *e = SBI(i); struct e2i *x = E(i); if (i->sb->ro) return -EROFS; if (n >> 41) return -EFBIG;
    if (n >= i->size) { i->size = n; x->dsz = n; if (e->j) x->seq = e->j->seq; return e_touch(i); }
    if (n & 4095) { struct page *p = cache_get(i, n >> 12); if (IS_ERR(p)) return PTR_ERR(p); memset((char *)pg_va(p) + (n & 4095), 0, PG_SZ - (n & 4095)); cache_dirty(p); pg_put(p); }
    u64 f = PG_UP(n) >> 12; slock(&x->ml); i->size = n; sunlock(&x->ml); cache_drop(i, f);       // not while somebody is writing a page of it
    slock(&x->ml); in(e); x->dsz = MIN(x->dsz, n); cut(i, f); if (i->nlink) odel(i); if (e->j) x->seq = e->j->seq; long r = e_touch(i); out(e); sunlock(&x->ml);
    return r;
}

// ---- file data
static long e_fill(struct inode *i, u64 x, void *p) {
    struct e2sb *e = SBI(i); struct e2i *v = E(i); u32 b = 0; long r = 0;
    if (x < PG_UP(i->size) >> 12) { slock(&v->ml); r = bmap(i, x, 0, &b, 0); sunlock(&v->ml); if (r) return r; }
    if (!b) { zero_page(p); return 0; }
    struct wseg *w = packed(e, b, 1); if (w) { copy_page(p, w->v[b - w->at]); return 0; }
    return bd_rw(e->b, b, &p, 1, 0);
}
static void e_ahead(struct inode *i, u64 x, int n) {                // claim the pages first: whoever shortens the file has to wait for those before the blocks go
    struct e2sb *e = SBI(i); struct e2i *v = E(i);
    while (n > 0) {
        void *p[128]; int k = 0; while (k < 128 && k < n) { struct page *q = ahead_claim(i, x + (u64)k); if (!q) break; p[k++] = pg_va(q); }
        if (!k) { x++; n--; continue; }
        for (int at = 0; at < k;) {
            u32 b = 0; int run = 1, m; long r = 0; u64 y = x + (u64)at;
            if (y < PG_UP(i->size) >> 12) { slock(&v->ml); r = bmap(i, y, 0, &b, &run); sunlock(&v->ml); }
            m = b && !r ? MIN(run, k - at) : 1;
            if (b && !r) { if (packed(e, b, m)) push(e); bd_send(e->b, b, p + at, m, 0, ahead_told, 0); }
            else { if (!r) zero_page(p[at]); ahead_done(va_pg(p[at]), r < 0); }
            at += m;
        }
        x += (u64)k; n -= k;
    }
}
static long e_store(struct inode *i, u64 x, void *p) {
    struct e2sb *e = SBI(i); struct e2i *v = E(i); u32 b; long r; int again = 0; if (i->sb->ro) return -EROFS;
    slock(&v->ml);
more:
    if (x >= PG_UP(i->size) >> 12) { sunlock(&v->ml); return 0; }     // cut off while we waited
    in(e); r = bmap(i, x, 1, &b, 0);
    if (!r) {
        slock(&e->wl);
        struct wseg *w = &e->w[e->wh % WSEG]; if (w->n && (b != w->at + (u32)w->n || w->n == WMAX)) { ship(e); w = &e->w[e->wh % WSEG]; }
        if (!w->n) w->at = b;
        pg_get(va_pg(p)); w->v[w->n++] = p;
        sunlock(&e->wl);
        u64 end = MIN((x + 1) << 12, i->size); if (end > v->dsz) { v->dsz = end; v->touched = 1; }
    }
    if (v->touched) { if (e->j) v->seq = e->j->seq; e_touch(i); }
    out(e);
    if (r == -ENOSPC && e->b->gone) r = -EIO; if (r == -ENOSPC && !again++ && room(e, 8)) goto more;
    sunlock(&v->ml); if (r == -ENOSPC) { static u64 said; if (now_ns() - said > 10000000000ull) { said = now_ns(); kprintf("[ext2] %s is full\n", i->sb->src); } }
    return r;
}
static long e_isync(struct inode *i) { struct e2sb *e = SBI(i); struct e2i *v = E(i); push(e); if (v->nerr == e->nerr) return 0; v->nerr = e->nerr; return -EIO; }      // maybe it was somebody else's that got lost. Better to hear about it once too often

// ---- directories
struct de { u32 ino; u16 rec; u8 nl, ty; char name[]; };
static const u8 tyof[16] = { 0, 5, 3, 0, 2, 0, 4, 0, 1, 0, 7, 0, 6, 0, 0, 0 };
static const u32 modeof[8] = { 0, S_IFREG, S_IFDIR, S_IFCHR, S_IFBLK, S_IFIFO, S_IFSOCK, S_IFLNK };
static int torn(struct inode *d, struct de *e, u32 o) { if (e->rec >= 8 && !(e->rec & 3) && o + e->rec <= 4096 && 8u + e->nl <= e->rec) return 0; odd(SBI(d), "a folder is damaged", (u32)d->ino); return 1; }
static struct page *dblk(struct inode *d, u64 x) { u32 b; long r = bmap(d, x, 0, &b, 0); if (r) return ERR_PTR(r); return b ? meta(SBI(d), b) : ERR_PTR(-EIO); }
static struct de *dfind(struct inode *d, const char *n, struct page **pp, struct de **prev, u64 *at) {
    int l = (int)strlen(n);
    for (u64 x = 0; x < d->size >> 12; x++) {
        struct page *p = dblk(d, x); if (IS_ERR(p)) return (void *)p;
        u8 *b = pg_va(p); struct de *last = 0;
        for (u32 o = 0; o < 4096;) { struct de *e = (void *)(b + o); if (torn(d, e, o)) break; if (e->ino && e->nl == l && !memcmp(e->name, n, (u64)l)) { *pp = p; if (prev) *prev = last; if (at) *at = x; return e; } last = e; o += e->rec; }
        pg_put(p);
    }
    return 0;
}
static void nowd(struct inode *i) { u64 n = wall_ns(); i->mt = i->ct = (tspec){ n / 1000000000, n % 1000000000 }; }
static long dadd(struct inode *d, const char *n, u64 ino, u32 mode) {
    struct e2sb *s = SBI(d); u32 l = (u32)strlen(n), need = (8 + l + 3) & ~3u; u8 ty = tyof[mode >> 12 & 15]; struct page *p;
    if (l > 255) return -ENAMETOOLONG;
    for (u64 x = E(d)->last; x < d->size >> 12; x++) {
        p = dblk(d, x); if (IS_ERR(p)) return PTR_ERR(p);
        u8 *b = pg_va(p);
        for (u32 o = 0; o < 4096;) {
            struct de *e = (void *)(b + o); if (torn(d, e, o)) break;
            u32 use = e->ino ? (8u + e->nl + 3) & ~3u : 0;
            if (e->rec >= use + need) {
                if (use) { struct de *f = (void *)(b + o + use); f->rec = (u16)(e->rec - use); e->rec = (u16)use; e = f; }
                e->ino = (u32)ino; e->nl = (u8)l; e->ty = ty; memcpy(e->name, n, l); mdirty(s, p); pg_put(p); E(d)->last = (u32)x; goto done;
            }
            o += e->rec;
        }
        pg_put(p);
    }
    { u32 nb; long r = bmap(d, d->size >> 12, 1, &nb, 0); if (r) { if (E(d)->touched) e_touch(d); return r; }
      p = meta0(s, nb); if (IS_ERR(p)) return -EIO;
      struct de *e = pg_va(p); e->ino = (u32)ino; e->rec = 4096; e->nl = (u8)l; e->ty = ty; memcpy(e->name, n, l); pg_put(p); E(d)->last = (u32)(d->size >> 12); d->size += 4096; }
done:
    E(d)->flags &= ~0x1000u; nowd(d); return e_touch(d);
}
static long dcut(struct inode *d, const char *n) {
    struct page *p; u64 at; struct de *prev, *e = dfind(d, n, &p, &prev, &at); if (IS_ERR(e)) return PTR_ERR(e); if (!e) return -ENOENT;
    if (prev) prev->rec += e->rec; else e->ino = 0;
    mdirty(SBI(d), p); pg_put(p); if (at < E(d)->last) E(d)->last = (u32)at;
    E(d)->flags &= ~0x1000u; nowd(d); return e_touch(d);
}
// 1 if n in d is this very file, or if there's none and that's what was expected. Somebody may have been here since the name was looked up.
static int still(struct inode *d, const char *n, struct inode *i) { struct page *p; struct de *e = dfind(d, n, &p, 0, 0); if (IS_ERR(e)) return 0; if (!e) return !i; u32 k = e->ino; pg_put(p); return i && k == i->ino; }
static long e_lookup(struct inode *d, const char *n, struct inode **o) {
    struct e2sb *s = SBI(d);
    for (;;) {
        u32 was = s->moved; struct page *p; struct de *e = dfind(d, n, &p, 0, 0); if (IS_ERR(e)) return PTR_ERR(e); if (!e) return -ENOENT;
        u32 ino = e->ino; pg_put(p); struct inode *i = iget(s, ino);
        if (was != s->moved) { if (!IS_ERR(i)) inode_put(i); continue; }      // things were moving. Look again
        if (IS_ERR(i)) return PTR_ERR(i);
        *o = i; return 0;
    }
}
static long e_readdir(struct file *f, struct dirctx *c) {
    struct inode *d = f->i;
    while (f->pos < d->size) {
        struct page *p = dblk(d, f->pos >> 12); if (IS_ERR(p)) return PTR_ERR(p);
        u8 *b = pg_va(p); u32 want = (u32)f->pos & 4095, o = 0;
        while (o < 4096) {
            struct de *e = (void *)(b + o); if (torn(d, e, o)) break;
            if (o >= want && e->ino) { if (!dir_emit(c, e->name, e->nl, e->ino, (f->pos & ~4095ull) + o + e->rec, modeof[e->ty & 7])) { f->pos = (f->pos & ~4095ull) + o; pg_put(p); return 0; } }
            o += e->rec;
        }
        pg_put(p); f->pos = (f->pos & ~4095ull) + 4096;
    }
    return 0;
}

// ---- making and removing
static u64 ino_alloc(struct e2sb *e, u32 g0, int dir) {
    if (dir) { u32 best = g0, bf = 0; for (u32 k = 0; k < e->ngr; k++) { u32 g = (e->lastg + k) % e->ngr; struct page *p; u32 *d = gd(e, g, &p); if (!d) continue; u16 *c = (u16 *)(d + 3); if (c[1] > 200 && c[0] > bf) { bf = c[0]; best = g; } pg_put(p); if (k > 16 && bf) break; } g0 = best; e->lastg = best + 1; }
    for (u32 k = 0; k < e->ngr; k++) {
        u32 g = (g0 + k) % e->ngr; struct page *p; u32 *d = gd(e, g, &p); if (!d) return 0; u16 *c = (u16 *)(d + 3);
        if (c[1]) { u32 r = bm_take(e, d[1], g ? 0 : e->first - 1, e->ipg, ~0u); if (r != ~0u) { c[1]--; if (dir) c[2]++; e->freei--; e->dirty = 1; mdirty(e, p); pg_put(p); return (u64)g * e->ipg + r + 1; } }
        pg_put(p);
    }
    return 0;
}
static void ino_free(struct e2sb *e, u64 ino, int dir) {
    struct page *p, *q; u32 *d = gd(e, (u32)(ino - 1) / e->ipg, &p); if (!d) return; u32 k = (u32)(ino - 1) % e->ipg;
    q = meta(e, d[1]); if (IS_ERR(q)) { pg_put(p); return; }
    u8 *m = pg_va(q); u16 *c = (u16 *)(d + 3);
    if (m[k / 8] & 1 << (k & 7)) { m[k / 8] &= (u8)~(1 << (k & 7)); mdirty(e, q); c[1]++; if (dir) c[2]--; e->freei++; e->dirty = 1; mdirty(e, p); } else odd(e, "file freed twice", (u32)ino);
    pg_put(q); pg_put(p);
}
static void acl_free(struct inode *i) {                             // attributes in a block of their own, maybe shared with others
    struct e2sb *e = SBI(i); u32 b = E(i)->acl; E(i)->acl = 0; if (!b || b >= e->nblk) return;
    struct page *p = meta(e, b); if (IS_ERR(p)) return; u32 *h = pg_va(p); int more = h[0] == 0xEA020000 && h[1] > 1; if (more) { h[1]--; mdirty(e, p); } pg_put(p); if (!more) blk_free(e, b, 1);
}
static long create(struct inode *d, const char *n, u32 mode, u64 rdev, const char *l, struct inode **o) {
    struct e2sb *e = SBI(d); struct page *q; struct de *x = n ? dfind(d, n, &q, 0, 0) : 0; if (IS_ERR(x)) return PTR_ERR(x); if (x) { pg_put(q); return -EEXIST; }
    if (d->dead) return -ENOENT;
    if (S_ISDIR(mode) && d->nlink >= 32000) return -EMLINK;
    u64 ino = ino_alloc(e, (u32)(d->ino - 1) / e->ipg, S_ISDIR(mode)); if (!ino) return -ENOSPC;
    u8 *t = itab(e, ino, &q); if (!t) return -EIO; memset(t, 0, e->isz); mdirty(e, q); pg_put(q);      // whatever the last owner left in there
    struct inode *i; struct e2i *v; while (!(i = inode_new(e->s, mode, 0, 0))) sleep_for(10000000); while (!(v = kzalloc(sizeof *v))) sleep_for(10000000); i->priv = v; i->ino = ino; i->rdev = rdev; v->gen = krand(); setops(i);
    if (d->mode & 02000) { i->gid = d->gid; if (S_ISDIR(mode)) i->mode |= 02000; }
    i->hnext = e->h[ino & 4095]; e->h[ino & 4095] = i;
    if (rdev) { if ((rdev & 255) == rdev % 256 && rdev < 65536) v->b[0] = (u32)rdev; else v->b[1] = (u32)rdev; }
    long r = 0;
    if (l) { i->size = strlen(l); if (i->size < 60) memcpy(v->b, l, i->size); else { u32 b; r = bmap(i, 0, 1, &b, 0); if (!r) { struct page *p = meta0(e, b); if (IS_ERR(p)) r = -EIO; else { memcpy(pg_va(p), l, i->size); pg_put(p); } } } }
    if (S_ISDIR(mode) && !r) {
        u32 b; r = bmap(i, 0, 1, &b, 0);
        if (!r) { struct page *p = meta0(e, b); if (IS_ERR(p)) r = -EIO; else { struct de *a = pg_va(p), *c = (void *)((u8 *)pg_va(p) + 12); a->ino = (u32)ino; a->rec = 12; a->nl = 1; a->ty = 2; a->name[0] = '.'; c->ino = (u32)d->ino; c->rec = 4084; c->nl = 2; c->ty = 2; c->name[0] = c->name[1] = '.'; pg_put(p); i->size = 4096; i->nlink = 2; } }
    }
    if (!n) { i->nlink = 0; oadd(i); }                              // O_TMPFILE: no name yet, maybe never
    if (!r) r = e_touch(i);
    if (!r && n) { if (S_ISDIR(mode)) d->nlink++; r = dadd(d, n, ino, mode); if (r && S_ISDIR(mode)) { d->nlink--; e_touch(d); } }
    if (r) { i->nlink = 0; inode_put(i); return r; }
    *o = i; return 0;
}
static long e_create(struct inode *d, const char *n, u32 mode, u64 rdev, const char *l, struct inode **o) {
    struct e2sb *e = SBI(d); if (n && strlen(n) > 255) return -ENAMETOOLONG; if (l && strlen(l) > 4095) return -ENAMETOOLONG; if (!room(e, 64)) return -ENOSPC;
    slock(&e->ns); in(e); long r = e->s->ro ? -EROFS : create(d, n, mode, rdev, l, o); out(e); sunlock(&e->ns); return r;
}
static long e_link(struct inode *d, const char *n, struct inode *i) {
    struct e2sb *e = SBI(d); if (!room(e, 64)) return -ENOSPC; slock(&e->ns); in(e);
    long r = e->s->ro ? -EROFS : d->dead ? -ENOENT : !still(d, n, 0) ? -EEXIST : i->nlink >= 32000 ? -EMLINK : dadd(d, n, i->ino, i->mode);
    if (!r) { i->nlink++; odel(i); i->ct = d->ct; r = e_touch(i); }
    out(e); sunlock(&e->ns); return r;
}
static int dempty(struct inode *d) { for (u64 x = 0; x < d->size >> 12; x++) { struct page *p = dblk(d, x); if (IS_ERR(p)) return 0; u8 *b = pg_va(p); for (u32 o = 0; o < 4096;) { struct de *e = (void *)(b + o); if (torn(d, e, o)) break; if (e->ino && !(e->nl == 1 && e->name[0] == '.') && !(e->nl == 2 && e->name[0] == '.' && e->name[1] == '.')) { pg_put(p); return 0; } o += e->rec; } pg_put(p); } return 1; }
static void bury(struct inode *i, struct inode *d) { if (S_ISDIR(i->mode)) { i->nlink = 0; i->dead = 1; d->nlink--; } else i->nlink--; if (!i->nlink) oadd(i); i->ct = d->ct; e_touch(i); }
static long e_unlink(struct inode *d, const char *n, struct inode *i) {
    struct e2sb *e = SBI(d); slock(&e->ns); in(e); long r = e->s->ro ? -EROFS : !still(d, n, i) ? -ENOENT : S_ISDIR(i->mode) && !dempty(i) ? -ENOTEMPTY : dcut(d, n);
    if (!r) { bury(i, d); e_touch(d); e->moved++; }
    out(e); sunlock(&e->ns); return r;
}
static int inside(struct e2sb *e, struct inode *d, u64 top) {        // is d somewhere below top? Checked with the names locked, two moves at once could tie a knot
    u64 k = d->ino;
    for (int n = 0; n < 5000 && k != top; n++) {
        if (k == 2) return 0;
        struct inode *i = iget(e, k); if (IS_ERR(i)) return 1; struct page *p = S_ISDIR(i->mode) ? dblk(i, 0) : ERR_PTR(-EIO); if (IS_ERR(p)) { inode_put(i); return 1; }
        struct de *a = pg_va(p), *c = (void *)((u8 *)a + a->rec); k = a->rec <= 4084 ? c->ino : top; pg_put(p); inode_put(i);
    }
    return 1;
}
static long swap(struct inode *od, const char *on, struct inode *nd, const char *nn, struct inode *i, struct inode *v) {
    long r; struct page *p; struct de *e; int dir = S_ISDIR(i->mode); struct e2sb *s = SBI(od);
    if (!still(od, on, i) || !still(nd, nn, v) || nd->dead) return -ENOENT;
    if (dir && od != nd && inside(s, nd, i->ino)) return -EINVAL;
    if (v) {
        if (S_ISDIR(v->mode) && !dempty(v)) return -ENOTEMPTY;
        e = dfind(nd, nn, &p, 0, 0); if (IS_ERR(e) || !e) return -EIO;
        e->ino = (u32)i->ino; e->ty = tyof[i->mode >> 12 & 15]; mdirty(s, p); pg_put(p);     // swap in place: nobody sees a gap
        nowd(nd); bury(v, nd);
    } else { if (dir && od != nd && nd->nlink >= 32000) return -EMLINK; if ((r = dadd(nd, nn, i->ino, i->mode))) return r; }
    if ((r = dcut(od, on))) { odd(s, "a renamed file kept its old name", (u32)i->ino); return r; }
    if (dir && od != nd) {
        p = dblk(i, 0); if (!IS_ERR(p)) { struct de *a = pg_va(p), *c = (void *)((u8 *)a + a->rec); c->ino = (u32)nd->ino; mdirty(s, p); pg_put(p); }
        od->nlink--; nd->nlink++; e_touch(od);
    }
    i->ct = nd->ct; e_touch(nd); return e_touch(i);
}
static long e_rename(struct inode *od, const char *on, struct inode *nd, const char *nn, struct inode *i, struct inode *v) {
    struct e2sb *e = SBI(od); if (!room(e, 64)) return -ENOSPC;
    if (v && S_ISREG(i->mode) && i->dirty) cache_flush(i);          // the usual way to save a file. The new one has to be all there before the old one goes
    slock(&e->ns); in(e); long r = e->s->ro ? -EROFS : swap(od, on, nd, nn, i, v); e->moved++; out(e); sunlock(&e->ns); return r;
}
static long e_readlink(struct inode *i, char *b, u64 n) {
    n = MIN(n, i->size); if (i->size < 60) { memcpy(b, E(i)->b, n); return (long)n; }
    struct page *p = dblk(i, 0); if (IS_ERR(p)) return PTR_ERR(p); memcpy(b, pg_va(p), MIN(n, 4096ull)); pg_put(p); return (long)n;
}
static void lose(struct e2sb *e, struct inode *i) { struct inode **q = &e->h[i->ino & 4095]; while (*q && *q != i) q = &(*q)->hnext; if (*q) *q = i->hnext; }
static void e_evict(struct inode *i) {
    struct e2sb *e = SBI(i); struct e2i *x = E(i);
    if (!i->nlink && !i->sb->ro && !x->ghost) {
        cache_drop(i, 0); int m = S_ISREG(i->mode) || S_ISDIR(i->mode) || (S_ISLNK(i->mode) && i->size >= 60);
        in(e); i->size = x->dsz = 0; if (m) cut(i, 0); acl_free(i); i->blocks = 0; memset(x->b, 0, 60);
        odel(i); e_touch(i); lose(e, i); ino_free(e, i->ino, S_ISDIR(i->mode)); out(e);
    } else {
        while (i->dirty && !i->sb->ro && i->ref == 1) if (cache_flush(i) < 0 || i->wmaps) break;
        if (x->touched && !i->sb->ro) e_touch(i);
        if (i->ref > 1) return;
        if (x->orph) unhook(i);                                     // the disk gave up on us. The next start tidies up, but nobody here may trip over it
        lose(e, i);
    }
    kfree(x); i->priv = 0;
}
static const struct iops e2_dir = { .lookup = e_lookup, .create = e_create, .link = e_link, .unlink = e_unlink, .rename = e_rename, .readdir = e_readdir, .touch = e_touch, .evict = e_evict };
static const struct iops e2_reg = { .fill = e_fill, .store = e_store, .ahead = e_ahead, .sync = e_isync, .trunc = e_trunc, .touch = e_touch, .evict = e_evict };
static const struct iops e2_lnk = { .readlink = e_readlink, .touch = e_touch, .evict = e_evict };

// ---- the whole disk
static void before(void *fs) { put_super(fs, -1); }
static void broke(void *fs) { struct e2sb *e = fs; if (!e->s->ro) kprintf("[ext2] %s: nothing gets written to it any more\n", e->s->src); e->s->ro = 1; }
static long e2_sync(struct sb *s) {
    struct e2sb *e = s->priv; long r = 0; if (s->ro) return 0;
    if (e->j) { r = j_sync(e->j); j_tidy(e->j); if (e->b->in->dirty) cache_flush(e->b->in); return r; }
    if (e->dirty) { e->dirty = 0; put_super(e, -1); }
    push(e); if (e->b->in->dirty) r = cache_flush(e->b->in);
    long k = bd_barrier(e->b); return r ? r : k;
}
static long super_now(struct e2sb *e) { struct page *p = meta(e, 0); if (IS_ERR(p)) return PTR_ERR(p); void *v = pg_va(p); long r = bd_rw(e->b, 0, &v, 1, 1); pg_put(p); return r ? r : bd_barrier(e->b); }
static void flag(struct e2sb *e, int on) { struct page *p = meta(e, 0); if (IS_ERR(p)) return; u8 *s = (u8 *)pg_va(p) + 1024; if (on) { *(u32 *)(s + 96) |= 4; *(u16 *)(s + 58) |= 1; } else *(u32 *)(s + 96) &= ~4u; pg_put(p); }      // "look in the journal first"
void ext2_seal(struct sb *s) {
    struct e2sb *e = s->priv; if (s->sync != e2_sync || s->ro) return;
    s->ro = 1;
    if (!e->j) { put_super(e, 1); push(e); cache_flush(e->b->in); bd_barrier(e->b); return; }
    if (j_stop(e->j)) return;
    put_super(e, -1); flag(e, 0); super_now(e);
}
static long e2_statfs(struct sb *s, u64 o[16]) { struct e2sb *e = s->priv; o[0] = 0xEF53; o[1] = 4096; o[2] = e->nblk; o[3] = e->freeb; if (e->b->keep) { u64 l = keep_left(e->b); l = l > 2048 ? l - 2048 : 0; if (l < o[3]) { o[2] -= o[3] - l; o[3] = l; } } o[4] = o[3]; o[5] = e->nino; o[6] = e->freei; o[8] = 255; o[9] = 4096; return 0; }
// Pages get their block when they're written out, so everything still waiting counts as taken.
long ext2_room(struct inode *i, u64 x) {
    if (!i->sb || i->sb->statfs != e2_statfs) return 0;
    struct e2sb *e = SBI(i); u64 w = cache_waiting() + 256;
    if (e->b->keep && keep_left(e->b) < w + 1792) { if (!cur->jn) sb_writeback(i->sb, 1); if (keep_left(e->b) < cache_waiting() + 1024) return -ENOSPC; }      // two disks share that stick, and it can fill up before either of them does
    if (e->freeb >= w + e->nheld[0] + e->nheld[1]) return 0;
    if (cur->jn) return e->freeb < 256 ? -ENOSPC : 0;
    if (e->freeb >= 256) sb_writeback(i->sb, 1);
    u32 b; return room(e, 256) ? 0 : !bmap(i, x, 0, &b, 0) && b ? 1 : -ENOSPC;      // a full disk still takes what goes over something old
}
// One file is safe. Lazy: written over in place, so only its times would be old, and those can wait.
static long e2_fsync(struct sb *s, struct inode *i, int lazy) {
    struct e2sb *e = s->priv; long r = S_ISREG(i->mode) ? cache_flush(i) : 0, k; if (s->ro) return r;
    if (!e->j) k = e2_sync(s); else if (lazy && (i32)(E(i)->seq - e->j->done) <= 0) { push(e); k = j_firm(e->j); } else k = j_sync(e->j);
    return r ? r : k;
}
static void numbers(struct e2sb *e, const u8 *s) {
    e->nino = *(u32 *)s; e->nblk = *(u32 *)(s + 4); e->bpg = *(u32 *)(s + 32); e->ipg = *(u32 *)(s + 40); e->first = *(u32 *)(s + 76) ? *(u32 *)(s + 84) : 11; e->isz = *(u32 *)(s + 76) ? *(u16 *)(s + 88) : 128;
    e->ngr = e->bpg ? (e->nblk + e->bpg - 1) / e->bpg : 0; e->jino = *(u32 *)(s + 92) & 4 && !*(u32 *)(s + 228) ? *(u32 *)(s + 224) : 0; e->sick = (*(u16 *)(s + 58) & 3) != 1;
}
static void count(struct e2sb *e) { e->freeb = e->freei = 0; for (u32 g = 0; g < e->ngr; g++) { struct page *p; u32 *d = gd(e, g, &p); if (!d) return; e->freeb += *(u16 *)(d + 3); e->freei += *((u16 *)(d + 3) + 1); pg_put(p); } }      // the groups are right even when the total isn't
static struct jnl *jload(struct e2sb *e, int *ran) {
    struct inode *i = iget(e, e->jino); if (IS_ERR(i)) return (void *)i; u32 n = (u32)(i->size >> 12), *map = 0; long r = -EINVAL;
    if (S_ISREG(i->mode) && n >= 1024 && n < 1 << 20 && !(E(i)->flags & 0x80000)) { map = kmalloc(n * 4); r = map ? 0 : -ENOMEM; for (u32 x = 0; x < n && !r; x++) { r = bmap(i, x, 0, &map[x], 0); if (!r && !map[x]) r = -EINVAL; } }
    inode_put(i); if (r) { kfree(map); return ERR_PTR(r); }
    struct jnl *j = j_open(e->b, map, n, ran); if (IS_ERR(j)) return j;
    j->fs = e; j->before = before; j->data = push; j->after = unhold; j->broke = broke; e->b->j = j; return j;
}
// An old disk learns the trick: 64 MB of it become the journal, as file number 8.
static long jmake(struct e2sb *e) {
    u32 n = e->nblk < 1 << 21 ? 4096 : 16384; if (e->freeb < n * 4) return -ENOSPC;
    struct inode *i = iget(e, 8); if (IS_ERR(i)) return PTR_ERR(i); struct e2i *x = E(i); long r = 0; u32 b, b0 = 0; void *z = kzalloc(4096); if (!z || i->size) { inode_put(i); kfree(z); return -EINVAL; }
    i->mode = S_IFREG | 0600; i->nlink = 1; i->size = x->dsz = (u64)n << 12; i->uid = i->gid = 0; x->ghost = 0; setops(i); void *v[32]; for (int k = 0; k < 32; k++) v[k] = z;
    u32 at = 0; int c = 0;
    for (u32 k = 0; k < n && !r; k++) { r = bmap(i, k, 1, &b, 0); if (!k) b0 = b; if (!r && c && (c == 32 || b != at + (u32)c)) { r = bd_rw(e->b, at, v, c, 1); c = 0; } if (!c) at = b; c++; }
    if (!r && c) r = bd_rw(e->b, at, v, c, 1);
    if (r) { cut(i, 0); i->size = x->dsz = 0; i->nlink = 0; x->ghost = 1; e_touch(i); inode_put(i); kfree(z); return r; }
    struct page *p = meta(e, 0); u8 *s = (u8 *)pg_va(p) + 1024; j_make(z, n, s + 104, krand() & 0x3FFFFFFF); void *w = z; r = bd_rw(e->b, b0, &w, 1, 1); e_touch(i);
    *(u32 *)(s + 224) = 8; *(u32 *)(s + 228) = 0; *(u32 *)(s + 92) |= 4; s[253] = 1; memcpy(s + 268, x->b, 60); *(u32 *)(s + 268 + 60) = 0; *(u32 *)(s + 268 + 64) = (u32)i->size;
    for (u32 g = 1; g < e->ngr; g++) {                              // the spare copies hear about it too
        u32 q = g; for (int k = 3; k < 9; k += 2) { u32 y = g; while (!(y % (u32)k)) y /= (u32)k; if (y == 1) q = 1; } if (q != 1 && *(u32 *)(s + 100) & 1) continue;
        struct page *o = meta(e, g * e->bpg); if (IS_ERR(o)) continue; u8 *t = pg_va(o); if (*(u16 *)(t + 56) == 0xEF53) { memcpy(t + 92, s + 92, 4); memcpy(t + 224, s + 224, 8); t[253] = 1; memcpy(t + 268, s + 268, 68); mdirty(e, o); } pg_put(o);
    }
    e->jino = 8; put_super(e, -1); pg_put(p); inode_put(i); kfree(z); push(e); cache_flush(e->b->in); long k = bd_barrier(e->b); kprintf("[ext2] %s has a journal now, %u MB\n", e->s->src, n >> 8); return r ? r : k;
}
static void leftovers(struct e2sb *e) {                             // files that were deleted while somebody had them open, and ones not quite cut to size
    struct page *p = meta(e, 0); if (IS_ERR(p)) return; u32 k = *(u32 *)((u8 *)pg_va(p) + 1024 + 232), n = 0; pg_put(p); struct inode *last = 0;
    while (k && n < 100000) {
        struct inode *i = iget(e, k); if (IS_ERR(i)) break; struct e2i *x = E(i); if (x->orph) { inode_put(i); break; }
        u8 *r = itab(e, k, &p); if (!r) break; k = *(u32 *)(r + 20); pg_put(p); if (k > e->nino) k = 0;
        x->ghost = 0; x->orph = 1; x->op = last; if (last) E(last)->on = i; else e->orph = i; last = i; n++;
    }
    for (struct inode *i; (i = e->orph);) { if (i->nlink) { struct e2i *x = E(i); slock(&x->ml); in(e); cut(i, PG_UP(i->size) >> 12); odel(i); e_touch(i); out(e); sunlock(&x->ml); } inode_put(i); if (e->orph == i) break; }
    if (n) kprintf("[ext2] %s: tidied up after %u files\n", e->s->src, n);
}
static long start(struct e2sb *e) {                                 // from here on it's ours to change
    if (!e->j) {
        put_super(e, 0); cache_flush(e->b->in); long r = bd_barrier(e->b); if (r || !e->root || e->b->ram || jmake(e)) return r;      // if the lights go out in there, it gets a check
        int ran; struct jnl *j = jload(e, &ran); if (IS_ERR(j)) return 0; e->j = j;
    }
    for (int k = 0; k < 2; k++) if (!e->hold[k]) { u64 z = (u64)e->ngr * 8; e->hold[k] = kzalloc(z); if (!e->hold[k]) return -ENOMEM; }
    flag(e, 1); long r = super_now(e); if (!r) r = j_start(e->j); if (!r) leftovers(e); return r;
}
static void reread(struct e2sb *e, struct inode *i) {
    struct e2i *x = E(i); struct page *p; u8 *r = itab(e, i->ino, &p); if (!r) return; u64 sz = *(u32 *)(r + 4) | (S_ISREG(i->mode) ? (u64)*(u32 *)(r + 108) << 32 : 0);
    if (memcmp(x->b, r + 40, 60) || sz != i->size) { memcpy(x->b, r + 40, 60); i->size = x->dsz = sz; cache_drop(i, 0); }
    i->nlink = *(u16 *)(r + 26); i->blocks = *(u32 *)(r + 28); x->flags = *(u32 *)(r + 32); x->acl = *(u32 *)(r + 104); x->last = x->goal = 0; x->ghost = !i->nlink; pg_put(p);
}
static long e2_again(struct sb *s, int how) {                       // remount. how: 1 only to read, 2 even if it's damaged
    struct e2sb *e = s->priv; int ro = how & 1; if (!!s->ro == ro) return 0;
    if (ro) { sb_writeback(s, 1); ext2_seal(s); return 0; }
    if (e->j) { if (e->j->bad) return -EROFS; slock(&e->j->lk); sunlock(&e->j->lk); struct jnl *o = e->j; e->b->j = e->j = 0; j_free(o); }
    // Somebody may have repaired it in the meantime, so nothing we remember counts.
    struct page *p = meta(e, 0); if (IS_ERR(p)) return PTR_ERR(p); numbers(e, (u8 *)pg_va(p) + 1024); pg_put(p); if (e->sick && !(how & 2)) return -EROFS;
    for (int h = 0; h < 4096; h++) for (struct inode *i = e->h[h]; i; i = i->hnext) reread(e, i);
    int ran; if (e->jino && !e->b->ram) { struct jnl *j = jload(e, &ran); if (IS_ERR(j)) return PTR_ERR(j); e->j = j; }
    count(e); s->ro = 0; long r = start(e); if (r) s->ro = 1; s->type = e->j ? "ext3" : "ext2"; return r;
}
static void bin(struct e2sb *e) {
    for (int k = 0; k < 2; k++) { for (struct page *h = e->held[k], *n; h; h = n) { n = h->hnext; free_pages(h, 0); } kfree(e->hold[k]); }
    if (e->j) { e->b->j = 0; j_free(e->j); } kfree(e);
}
static void e2_bye(struct sb *s) { struct e2sb *e = s->priv; e->b->users--; for (int h = 0; h < 4096; h++) if (e->h[h]) return; bin(e); kfree(s); }      // if somebody still has a file of ours, it can stay
struct sb *ext2_mount(struct inode *bi, int how) {                  // how: 1 only to read, 2 the disk we live on
    if (((struct bdev *)bi->priv)->excl) return ERR_PTR(-EBUSY); struct page *p = cache_get(bi, 0); if (IS_ERR(p)) return (void *)p;
    u8 *s = (u8 *)pg_va(p) + 1024; struct bdev *d = bi->priv; int ro = how & 1, ran = 0; u32 f = *(u32 *)(s + 96); long r = -EINVAL; struct e2sb *e = 0; struct sb *b = 0;
    if (*(u16 *)(s + 56) != 0xEF53) goto no;
    if (*(u32 *)(s + 24) != 2) { kprintf("[ext2] only 4 KiB blocks here\n"); goto no; }
    if (f & ~0x6u) { kprintf("[ext2] features %x are ext4's, not ours\n", f); goto no; }
    if (*(u32 *)(s + 100) & ~0x3u) ro = 1;
    e = kzalloc(sizeof *e); b = kzalloc(sizeof *b); r = -ENOMEM; if (!e || !b) goto no;
    e->b = d; e->s = b; e->root = how & 2; b->priv = e; snprintf(b->src, 64, "/dev/%s", d->name); b->dev = d->rdev; b->disk = d; b->ro = 1; b->sync = e2_sync; b->statfs = e2_statfs; b->fsync = e2_fsync; b->again = e2_again; b->bye = e2_bye;
    numbers(e, s); r = -EINVAL; if (!e->bpg || e->bpg > 32768 || !e->ipg || e->ipg > 32768 || e->isz < 128 || e->isz > 4096 || (u64)e->nblk > d->nsec / 8 || e->nino > (u64)e->ngr * e->ipg) goto no;
    if (e->jino && !d->ram) {
        struct jnl *j = jload(e, &ran);
        if (IS_ERR(j)) { kprintf("[ext2] %s: can't use its journal (%d)\n", b->src, (int)PTR_ERR(j)); r = PTR_ERR(j); if (f & 4 && !e->root) goto no; e->sick = ro = 1; } else e->j = j;
        if (ran) { if (ran > 0) kprintf("[ext2] %s: the power went, %d changes brought home\n", b->src, ran); cache_drop(bi, 0); pg_put(p); p = cache_get(bi, 0); if (IS_ERR(p)) { r = PTR_ERR(p); bin(e); kfree(b); return ERR_PTR(r); } s = (u8 *)pg_va(p) + 1024; numbers(e, s); if (ran < 0) e->sick = 1; }
        if (e->j && f & 4 && (ro || e->sick)) { flag(e, 0); super_now(e); }      // nothing left in there
    } else if (f & 4 && !d->ram) goto no;
    count(e);
    if (e->sick) { kprintf("[ext2] %s needs a check before it can be written to\n", b->src); if (!d->ram) ro = 1; }
    struct inode *i = iget(e, 2); if (IS_ERR(i) || !S_ISDIR(i->mode)) { r = IS_ERR(i) ? PTR_ERR(i) : -EINVAL; goto no; }
    b->root = d_attach(0, "", i); b->root->sb = b; b->root->hash = 1;
    if (!ro) { b->ro = 0; if ((r = start(e))) { kprintf("[ext2] %s: only to read (%d)\n", b->src, (int)r); b->ro = 1; } }
    if (e->root) { char t[80]; snprintf(t, 80, "%s %s %d\n", d->name, e->sick ? "check" : ran > 0 ? "saved" : "ok", ran); sys_add("/sys/kernel/thunder/root", t); }
    b->type = e->j ? "ext3" : "ext2"; d->users++; pg_put(p); return b;
no: pg_put(p); if (e) bin(e); kfree(b); return ERR_PTR(r);
}
int ext2_label(struct inode *bi, char o[17]) { struct page *p = cache_get(bi, 0); if (IS_ERR(p)) return 0; u8 *s = (u8 *)pg_va(p) + 1024; int ok = *(u16 *)(s + 56) == 0xEF53; if (ok) { memcpy(o, s + 120, 16); o[16] = 0; } pg_put(p); return ok; }
