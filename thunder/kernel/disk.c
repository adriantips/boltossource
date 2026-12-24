// Between the filesystems and the drivers: who goes when, who may pass whom, and what to do when a disk stops answering.
#include "disk.h"

static struct waitq helpq;
static int cross(struct trip *a, struct trip *b) { return (a->how == WRITE || b->how == WRITE) && a->lba < b->lba + b->secs && b->lba < a->lba + a->secs; }      // the same spot, and somebody writes
static void land(struct trip *t) { t->done = 1; if (t->fin) t->fin(t); else wq_wake(&t->q, 1); }
// How fast does it really write? Only stretches where it was busy the whole time count. What it manages in two seconds may pile up here, so nobody waits for minutes at the end.
static void clock_it(struct bdev *w, int n) {
    u64 now = now_ns(), d = now - w->wt; w->wpg += (u32)n; if (d < 300000000 && w->nw[0] + w->nw[1]) return;
    if (w->wpg >= 64) { u64 c = MAX(d / w->wpg, 1ull); w->cost = w->cost ? (w->cost * 3 + c) / 4 : c; w->ld.lim = MIN(MAX(2000000000 / w->cost, 2048ull), g_total_pages / 8); }
    w->wt = now; w->wpg = 0;
}
void trip_back(struct trip *t, int err) {
    struct bdev *w = t->w; static int said;
    if (t->prev) t->prev->next = t->next; else w->fly = t->next;
    if (t->next) t->next->prev = t->prev; else w->last = t->prev;
    w->nfly--; w->nback++; if (w->hold == t) w->hold = 0;
    if (t->how == WRITE) { w->nw[t->gen]--; w->nwr += t->secs; clock_it(w, t->n); } else w->nrd += t->secs;
    if (err && t->how != FLUSH && !w->gone && said++ < 200) kprintf("[disk] %s: %s error at sector %lu\n", t->b->name, t->how ? "write" : "read", t->lba);
    t->err = err ? -EIO : 0; land(t); if (w->room.head) wq_wake(&w->room, 1);
}

// ---- keeping an eye on the ones that are out there
static void tick(struct timer *tm);
static void watch(struct bdev *w) { if (w->ticking || !w->ops->go) return; w->ticking = 1; w->tick.fn = tick; timer_add(&w->tick, now_ns() + (w->poll ? 1000000 : 100000000)); }
static void tick(struct timer *tm) {
    struct bdev *w = container_of(tm, struct bdev, tick); w->ticking = 0; if (!w->fly) return;
    u32 n = w->nback; w->ops->look(w);
    if (w->nirq != w->sirq) w->poll = 0; else if (w->nback != n && !w->poll && !w->nirq && ++w->deaf == 3) { w->poll = 1; kprintf("[disk] %s never rings, so we go and ask\n", w->name); }      // one that rang before can ring again, it's just late
    w->sirq = w->nirq; if (!w->fly) return;
    if (!w->hurt && now_ns() - w->fly->at > (u64)w->ops->patience * 1000000000) disk_hurt(w);
    watch(w);
}
void disk_hurt(struct bdev *w) { if (w->hurt) return; w->hurt = 1; wq_wake(&helpq, 1); }
static void helper(void *a) {
    (void)a;
    for (;;) {
        int any = 0; for (int i = 0; i < g_nbdev; i++) { struct bdev *w = g_bdev[i]; if (w->whole != w || !w->hurt) continue; w->ops->help(w); u64 n = now_ns(); for (struct trip *t = w->fly; t; t = t->next) t->at = n; w->hurt = 0; wq_wake(&w->room, 1); any = 1; }
        if (!any) sleep_hard(&helpq);
    }
}

// ---- disks that do one thing at a time. Whoever comes while it's free does the work, the rest is left to the disk's own thread
void disk_grab(struct bdev *w) { while (w->busy) sleep_hard(&w->room); w->busy = 1; }
void disk_let(struct bdev *w) { w->busy = 0; if (w->fly && w->work.head) wq_wake(&w->work, 1); if (w->room.head) wq_wake(&w->room, 1); }
// Somebody is waiting for a read, so those go first. But not forever, and on the way over take what's on the way.
// A slow stick gets less to write at once, or whoever wants to read has to wait forever.
static int most(struct bdev *w, int how) { int n = w->most ? w->most : w->ops->max; return how == WRITE && w->cost ? (int)MIN((u64)n, MAX(60000000 / w->cost, 30ull)) : n; }
static struct trip *pick(struct bdev *w) {
    struct trip *r = 0, *r0 = 0, *ro = 0, *s = 0, *s0 = 0, *so = 0; u64 now = now_ns();
    for (struct trip *t = w->fly; t; t = t->next) {
        if (t->out) continue; if (t->how == FLUSH) return t;
        struct trip **up = t->how ? &s : &r, **low = t->how ? &s0 : &r0, **old = t->how ? &so : &ro; if (!*old) *old = t;
        if (t->lba >= w->pos && (!*up || t->lba < (*up)->lba)) *up = t;
        if (!*low || t->lba < (*low)->lba) *low = t;
    }
    int wr = so && (!ro || w->row >= 16 || now - so->at > 400000000); w->row = wr ? 0 : w->row + 1;
    struct trip *o = wr ? so : ro; if (!o) return 0; if (now - o->at > 800000000) return o;
    return wr ? s ? s : s0 : r ? r : r0;
}
static int run(struct bdev *w, struct trip *t, u32 secs, void **va, int n) {
    if (w->gone || w->dead) return -EIO;
    if (!w->shy) IO_OPEN(); int e = t->how == FLUSH ? w->ops->flush ? w->ops->flush(w) : 0 : w->ops->rw(w, t->lba, secs, va, n, t->how); if (!w->shy) IO_CLOSE(); return e;
}
static void round_trip(struct bdev *w) {
    struct trip *t = pick(w), *g[32]; int k = 1, n, e; u32 secs; if (!t) return;
    g[0] = t; t->out = 1; n = t->n; secs = t->secs; void **v = t->va;
    if (t->how != FLUSH) for (struct trip *o = w->fly; o && k < 32 && !(secs & 7);) {      // whatever continues where this one ends comes along
        if (o->out || o->how != t->how || o->lba != t->lba + secs || n + o->n > most(w, t->how)) { o = o->next; continue; }
        if (k == 1) { memcpy(w->vv, t->va, (u64)n * 8); v = w->vv; }
        memcpy(v + n, o->va, (u64)o->n * 8); n += o->n; secs += o->secs; o->out = 1; g[k++] = o; o = w->fly;
    }
    w->pos = t->lba + secs; e = run(w, t, secs, v, n);
    for (int i = 0; i < k; i++) trip_back(g[i], e && k > 1 ? run(w, g[i], g[i]->secs, g[i]->va, g[i]->n) : e);      // together it didn't work. Then one by one, to see whose fault it was
}
static void hands(void *a) {
    struct bdev *w = a;
    for (;;) { if (w->fly && !w->busy) { w->busy = 1; round_trip(w); disk_let(w); } else if (w->gone && !w->fly) return; else sleep_hard(&w->work); }
}
static void kick(struct bdev *w, struct trip *t) {
    if (w->busy) return; if (t->fin) { wq_wake(&w->work, 1); return; }
    w->busy = 1; while (!t->done) round_trip(w); disk_let(w);
}

// ---- off they go. May have to wait for room, or for someone who's writing to the same spot
static void trip_go(struct trip *t) {
    struct bdev *w = t->w;
    for (;; sleep_hard(&w->room)) {
        if (w->gone || w->dead) { if (w->hold == t) w->hold = 0; t->err = -EIO; land(t); return; }
        int most = w->deep ? w->deep : 64; if (w->hurt || (w->hold && w->hold != t) || w->nfly >= most || (t->how == WRITE && w->nw[0] + w->nw[1] >= MIN(w->slow ? 4 : 64, MAX(most * 3 / 4, 1)))) continue;      // always some room left for reading
        if (t->how == FLUSH && w->ops->alone) { w->hold = t; if (w->nfly) continue; }
        struct trip *o = w->fly; while (o && !cross(o, t)) o = o->next; if (!o) break;
    }
    t->at = now_ns(); t->gen = w->gen; t->next = 0; t->prev = w->last; if (w->last) w->last->next = t; else w->fly = t; w->last = t; w->nfly++; if (t->how == WRITE) { if (!(w->nw[0] + w->nw[1])) { w->wt = t->at; w->wpg = 0; } w->nw[t->gen]++; }
    if (!w->ops->go) { kick(w, t); return; }
    t->out = 1; w->ops->go(w, t); watch(w);
}
static long home(struct trip *t) {
    struct bdev *w = t->w;
    while (!t->done) {
        if (!w->poll) { sleep_hard(&t->q); continue; }
        IO_OPEN(); u64 end = now_ns() + 10000; while (now_ns() < end) cpu_pause(); IO_CLOSE(); if (!t->done) w->ops->look(w); if (!t->done && now_ns() - t->at > 100000) sleep_for(50000);
    }
    return t->err;
}
static u64 spot(struct bdev *b, u64 blk, int *k) { int a = 0, z = b->npc - 1; while (a < z) { int m = (a + z + 1) / 2; if (b->pc[m].at <= blk) a = m; else z = m - 1; } struct piece *p = &b->pc[a]; *k = (int)MIN((u64)*k, p->at + p->n - blk); return p->st + (blk - p->at) * 8; }
static int cut(struct trip *t, struct bdev *b, u64 blk, void **va, int n, int how) {      // as much of it as fits in one
    struct bdev *w = b->whole; int k = MIN(n, most(w, how)); memset(t, 0, sizeof *t); t->b = b; t->w = w; t->va = va; t->how = (u8)how;
    t->lba = b->start + (b->pc ? spot(b, blk, &k) : blk * 8); u64 left = b->nsec - blk * 8; t->n = k; t->secs = (u32)MIN((u64)k * 8, left);
    if (t->secs & 7 && !how) memset((u8 *)va[k - 1] + (t->secs & 7) * 512, 0, 4096 - (t->secs & 7) * 512);      // the disk ends in the middle of a page
    return k;
}
long disk_rw(struct bdev *b, u64 blk, void **va, int n, int wr) {
    struct trip t[8]; long r = 0; if (wr && b->whole->ro) return -EROFS;
    while (n > 0 && !r) {
        int k = 0; for (; k < 8 && n > 0; k++) { int m = cut(&t[k], b, blk, va, n, wr); trip_go(&t[k]); blk += (u64)m; va += m; n -= m; }
        for (int i = 0; i < k; i++) { long e = home(&t[i]); if (!r) r = e; }
    }
    return r;
}
static void sent(struct trip *t) { t->say(t->arg, t->va, t->n, t->err); kfree(t); }
void bd_send(struct bdev *b, u64 blk, void **va, int n, int how, void (*say)(void *arg, void **va, int n, long err), void *arg) {
    if (how == READ && (b->keep || b->ram) && n > 0 && bd_later(b, blk, va, n, say, arg)) return;
    while (n > 0) {
        struct bdev *w = b->whole; int k = w->ops ? MIN(n, most(w, how)) : n; int ok = !b->keep && !b->ram && blk + (u64)n <= (b->nsec + 7) / 8 && !(how && w->ro);
        struct trip *t = ok ? kmalloc(sizeof *t + (u64)k * 8) : 0; if (!t) { long r = bd_rw(b, blk, va, n, how); say(arg, va, n, r); return; }
        k = cut(t, b, blk, va, k, how); t->va = (void **)(t + 1); memcpy(t->va, va, (u64)k * 8); t->say = say; t->arg = arg; t->fin = sent; trip_go(t); blk += (u64)k; va += k; n -= k;
    }
}
long disk_barrier(struct bdev *b) {
    struct bdev *w = b->whole; long r = 0; if (b->gone) return -EIO;
    slock(&w->lk); int g = w->gen; w->gen ^= 1; while (w->nw[g]) sleep_hard(&w->room);      // everything sent before this has to be there first. What comes after doesn't
    u64 n = w->nwr;
    if (w->safe != n && w->d->flush && !w->gone) {
        struct trip f = { .b = b, .w = w, .how = FLUSH }; trip_go(&f); r = home(&f);
        if (!r) w->safe = n; else if (w->safe) kprintf("[disk] %s: it can't say whether it saved everything\n", w->name);
        else { w->d->flush = 0; r = 0; kprintf("[disk] %s doesn't know how to flush\n", w->name); }      // never has. Then it had better not keep things to itself
    }
    if (b->torn) { b->torn = 0; r = -EIO; }        // everybody on it gets to hear that once
    sunlock(&w->lk); return r;
}
void disk_torn(struct bdev *w) { if (w->nwr == w->safe) return; kprintf("[disk] %s lost its power before everything was saved\n", w->name); w->tears++; for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == w) g_bdev[i]->torn = 1; }
void disk_rest(struct bdev *w) { while (w->fly || w->busy) sleep_hard(&w->room); }

// ---- the older drivers: one at a time, through a buffer they can reach
static int old_rw(struct bdev *w, u64 lba, u32 secs, void **va, int n, int wr) {
    void *p = n == 1 && secs == 8 ? va[0] : w->bounce; if (wr && !w->d->write) return -1;
    if (wr && p != va[0]) for (int i = 0; i < n; i++) copy_page(w->bounce + i * 4096, va[i]);
    if (wr ? w->d->write(w->d, lba, secs, p) : w->d->read(w->d, lba, secs, p)) return -1;
    if (!wr && p != va[0]) for (int i = 0; i < n; i++) { if ((u32)i * 8 + 8 <= secs) copy_page(va[i], w->bounce + i * 4096); else memcpy(va[i], w->bounce + i * 4096, (secs - (u32)i * 8) * 512); }
    return 0;
}
static int old_flush(struct bdev *w) { return w->d->flush(w->d); }
const struct dops old_ops = { .max = 32, .rw = old_rw, .flush = old_flush };
void disk_open(struct bdev *w) {
    static int up; if (!up) { up = 1; task_new_kernel(helper, 0, "disks"); }
    if (w->ops->meet) w->ops->meet(w);
    if (w->ops->go) return;
    w->vv = kmalloc((u64)w->ops->max * 8); char nm[16]; snprintf(nm, 16, "%s", w->name); task_new_kernel(hands, w, nm);
}
