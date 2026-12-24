// Names, inodes and the page cache.
#include "k.h"

// ---- inodes
static struct inode *in_free;
static void wipe(void *p, u64 n) { for (volatile u64 *q = p; n >= 8; n -= 8) *q++ = 0; }      // whole words, someone may be reading
_Static_assert(!(sizeof(struct inode) & 7), "inode");
struct inode *inode_new(struct sb *sb, u32 mode, const struct iops *op, const struct fops *fop) {
    static u64 ino = 1000;
    struct inode *i = in_free; if (i) in_free = i->hnext; else i = kmalloc(sizeof *i);      // an inode's memory is only ever used for inodes, see st_quick
    if (!i) return 0;
    wipe(i, sizeof *i);
    i->ref = 1; i->mode = mode; i->nlink = 1; i->sb = sb; i->op = op; i->fop = fop; i->ino = ino++;
    if (cur && cur->p) { i->uid = cur->p->euid; i->gid = cur->p->egid; }
    u64 t = wall_ns(); i->at = i->mt = i->ct = (tspec){ t / 1000000000, t % 1000000000 };
    return i;
}
void inode_get(struct inode *i) { i->ref++; }
static void undirty(struct inode *i) { struct sb *s = i->sb; if (i->dprev) i->dprev->dnext = i->dnext; else s->dl = i->dnext; if (i->dnext) i->dnext->dprev = i->dprev; else s->dt = i->dprev; i->dirty = 0; }
void inode_put(struct inode *i) {
    if (!i || --i->ref) return;
    if (i->dirty && !i->nlink) undirty(i);                          // deleted, so there's nothing to save. And whoever goes through that list mustn't pick it up again
    if (i->op && i->op->evict) { i->ref = 1; i->op->evict(i); if (--i->ref) return; }
    if (i->dirty) undirty(i);
    cache_drop(i, 0);
    i->hnext = in_free; in_free = i;
}
void inode_dirty(struct inode *i) {
    if (i->dirty) { i->dirty = 1; return; }           // written to again, even if somebody is halfway through flushing it
    if (!i->sb || !i->op || !i->op->store) return;
    struct sb *s = i->sb; i->dirty = 1; i->dgen = s->wbgen; i->dnext = 0; i->dprev = s->dt; if (s->dt) s->dt->dnext = i; else s->dl = i; s->dt = i;
}
void inode_stat(struct inode *i, struct kstat *s) {
    memset(s, 0, sizeof *s); if (i->op && i->op->look) i->op->look(i);
    s->dev = i->sb ? i->sb->dev : 1; s->ino = i->ino; s->nlink = i->nlink; s->mode = i->mode; s->uid = uid_in(i->uid); s->gid = gid_in(i->gid);
    s->rdev = i->rdev; s->size = (i64)i->size; s->blksize = 4096; s->blocks = i->blocks ? (i64)i->blocks : (i64)((i->size + 511) / 512);
    s->atime = i->at; s->mtime = i->mt; s->ctime = i->ct;
}
int may(struct inode *i, int m) {
    struct proc *p = cur->p;
    if (!p || !p->euid) return (m & 1) && !S_ISDIR(i->mode) && !(i->mode & 0111) ? -EACCES : 0;
    int sh = 0;
    if (i->uid == p->euid) sh = 6;
    else { int in = i->gid == p->egid; for (int k = 0; k < p->ngroups; k++) if (p->groups[k] == i->gid) in = 1; if (in) sh = 3; }
    return ((i->mode >> sh) & (u32)m) == (u32)m ? 0 : -EACCES;
}

// ---- page cache
static struct page **ph; static u64 phmask;
static struct waitq bq[64];                 // for pages that are on their way in, and files that are on their way out
static struct waitq *BQ(const void *p) { return &bq[((u64)p >> 4) * 0x9E3779B97F4A7C15ull >> 58]; }
static lk_t phl[1024];                      // one for every so many chains. Looking takes only that; adding and removing takes the big lock too
#define PHL(h) (&phl[(h) & 1023])
static inline u64 pk(struct inode *i, u64 x) { u64 h = ((u64)i >> 4) * 0x9E3779B97F4A7C15ull + x * 0xD6E8FEB86659FD93ull; return (h >> 20) & phmask; }
struct page *cache_peek(struct inode *i, u64 x) {
    u64 h = pk(i, x); struct page *p; lk(PHL(h));
    for (p = ph[h]; p; p = p->hnext) if (p->map == i && p->index == x) { if (p->flags & PGF_BUSY) p = 0; else { pgf_on(p, PGF_USED); pg_get(p); } break; }
    ulk(PHL(h)); return p;
}
static struct page *peek_any(struct inode *i, u64 x) { for (struct page *p = ph[pk(i, x)]; p; p = p->hnext) if (p->map == i && p->index == x) return p; return 0; }
int cache_has(struct inode *i, u64 x) { return peek_any(i, x) != 0; }
// A file's pages are on one of two lists: those the disk has as well, and the wet ones, in the order they got wet.
static void hang(struct inode *i, struct page *p) {
    if (p->flags & PGF_WET) { p->next = 0; p->prev = i->wetl; if (p->prev) p->prev->next = p; else i->wet = p; i->wetl = p; i->nwet++; }
    else { p->prev = 0; p->next = i->pages; if (p->next) p->next->prev = p; i->pages = p; }
}
static void unhang(struct inode *i, struct page *p) {
    int w = p->flags & PGF_WET; if (w) i->nwet--;
    if (p->prev) p->prev->next = p->next; else if (w) i->wet = p->next; else i->pages = p->next;
    if (p->next) p->next->prev = p->prev; else if (w) i->wetl = p->prev;
}
static void wet(struct page *p, int on) { if (!(p->flags & PGF_WET) == !on) return; struct inode *i = p->map; unhang(i, p); if (on) pgf_on(p, PGF_WET); else pgf_off(p, PGF_WET); hang(i, p); }
static struct page *cache_add(struct inode *i, u64 x, int zero, int fl) {
    struct page *p = alloc_pages(0, zero ? A_ZERO : 0);
    if (!p) return 0;
    if (peek_any(i, x)) { free_pages(p, 0); return ERR_PTR(-EEXIST); }      // somebody was quicker while we looked for memory
    p->map = i; p->index = x; pgf_on(p, (u16)(PGF_CACHE | PGF_USED | fl));
    u64 h = pk(i, x); lk(PHL(h)); p->hnext = ph[h]; ph[h] = p; ulk(PHL(h));
    hang(i, p); i->npages++; g_cache_pages++; if (x >= i->top) i->top = x + 1;
    return p;                               // one ref: the cache's own
}
struct page *cache_new(struct inode *i, u64 x, int zero) { return cache_add(i, x, zero, 0); }      // -EEXIST: there's one now
static void pin(struct page *p) { if (!(p->flags & PGF_PIN)) { pgf_on(p, PGF_PIN); g_pin_pages++; } }        // memory is the only place this exists
static int unlink_if(struct page *p, int idle) {      // idle: only if nobody else has it
    struct inode *i = p->map; u64 h = pk(i, p->index); lk(PHL(h));
    if (idle && __atomic_load_n(&p->ref, __ATOMIC_ACQUIRE) != 1) { ulk(PHL(h)); return 0; }
    struct page **q = &ph[h]; while (*q && *q != p) q = &(*q)->hnext;
    if (*q) *q = p->hnext;
    ulk(PHL(h));
    unhang(i, p); i->npages--; g_cache_pages--; if (p->flags & PGF_PIN) g_pin_pages--; cpu()->anon++;      // whoever still maps it owns it now
    p->map = 0; p->hnext = p->prev = p->next = 0; pgf_off(p, (u16)~PGF_RSVD);
    pg_put(p); return 1;
}
static void unlink_page(struct page *p) { unlink_if(p, 0); }
static void busy_done(struct page *p) { pgf_off(p, PGF_BUSY); wq_wake(BQ(p), 1); }
struct page *cache_get(struct inode *i, u64 x) {
    for (;;) {
        struct page *p = peek_any(i, x);
        if (p) {
            if (p->flags & PGF_BUSY) { sleep_hard(BQ(p)); continue; }
            pgf_on(p, PGF_USED); pg_get(p); return p;
        }
        if (!i->op || !i->op->fill) return ERR_PTR(-EIO);
        p = cache_add(i, x, 0, PGF_BUSY);      // busy from the start, others can see it already
        if (!p) return ERR_PTR(-ENOMEM);
        if (IS_ERR(p)) continue;
        pg_get(p); inode_get(i);
        long r = i->op->fill(i, x, pg_va(p));
        busy_done(p);
        if (r < 0) { if (p->map) unlink_page(p); pg_put(p); inode_put(i); return ERR_PTR(r); }
        inode_put(i);
        return p;
    }
}
void cache_ahead(struct inode *i, u64 x, int n) {
    if (!i->op || !i->op->ahead) return;
    u64 end = PG_UP(i->size) >> 12;
    while (n > 0 && x < end && peek_any(i, x)) { x++; n--; }
    if (x + (u64)n > end) n = x < end ? (int)(end - x) : 0;
    if (n > 16 && g_free_pages < g_memlow) n = 16;
    if (n > 1) { inode_get(i); i->op->ahead(i, x, n); inode_put(i); }
}
// For ->ahead: claim a page nobody has yet, and hand it over when it's full.
struct page *ahead_claim(struct inode *i, u64 x) { struct page *p = peek_any(i, x) ? 0 : cache_add(i, x, 0, PGF_BUSY); return IS_ERR(p) ? 0 : p; }
void ahead_done(struct page *p, int bad) {
    struct inode *i = p->map; busy_done(p); if (!bad || !i) return;
    if (p->index != i->sz) i->sa = p->index; i->sz = p->index + 1; unlink_page(p);
}
static int sore(struct inode *i, u64 x) { if (x < i->sa || x >= i->sz) return 0; if (x + 1 == i->sz) i->sz = 0; return 1; }      // something in here can't be read. No reason to lose what's around it
void ahead_told(void *arg, void **va, int n, long err) { (void)arg; for (int k = 0; k < n; k++) ahead_done(va_pg(va[k]), err < 0); }      // a disk brought them. See bd_send

// Whoever goes through a file from one end to the other gets the next stretch fetched while they're still busy with this one.
enum { RA = 256 };
static void ra_more(struct inode *i, struct ra *r) {
    u64 a = r->end, end = PG_UP(i->size) >> 12; if (a >= end) { r->mark = ~0ull; return; }
    r->n = MIN(r->n * 2, (u32)RA); r->mark = a; r->end = a + r->n; if (!peek_any(i, a) || !peek_any(i, MIN(r->end, end) - 1)) cache_ahead(i, a, (int)r->n);
}
static struct page *cache_next(struct inode *i, struct ra *r, u64 x, u64 want) {       // page x, for someone who's after this many
    if (!peek_any(i, x) && !sore(i, x)) {
        int on = (x == r->next || !x) && !r->any; want = MIN(MAX(want, r->any ? 1ull : 8ull), (u64)RA);
        r->n = on ? MIN(MAX(r->n * 2, (u32)want * 2), (u32)RA) : (u32)want; r->end = x + r->n; r->mark = on ? x + r->n / 2 : ~0ull; cache_ahead(i, x, (int)r->n);
    }
    return cache_get(i, x);
}
struct page *cache_near(struct inode *i, struct ra *r, u64 x) {        // what's in front of it is wanted just as often. Unless it's the next one again
    if (r->n && x >= r->mark) ra_more(i, r);
    if (!peek_any(i, x) && !sore(i, x)) {
        int on = r->n && x + 1 >= r->end && x < r->end + 16; u64 a = on ? x : x & ~31ull;
        r->n = on ? MIN(r->n * 2, (u32)RA) : 32; r->end = a + r->n; r->mark = on ? a + r->n / 2 : ~0ull; cache_ahead(i, a, (int)r->n);
    }
    return cache_get(i, x);
}

static u64 ndirty;                          // waiting for a disk; files that live in memory don't count
static int disky(struct inode *i) { return i->op && i->op->store; }
static void waits(struct inode *i, int n) { struct load *l = i->ld; if (!l) l = i->ld = load_of(i); l->n += (u64)n; ndirty += (u64)n; if (l->q.head && l->n < l->lim - l->lim / 8) wq_wake(&l->q, 1); }
u64 cache_waiting(void) { return ndirty; }
// They're done with this part. Whatever nobody else has their hands on can go.
static void letgo(struct page *p) { if (p && !(p->flags & (PGF_PIN | PGF_DIRTY | PGF_WMAP | PGF_BUSY))) unlink_if(p, 1); }
void cache_let(struct inode *i, u64 a, u64 z) { struct page *n; if (z - a < i->npages) { for (; a < z; a++) letgo(peek_any(i, a)); return; } for (struct page *p = i->pages; p; p = n) { n = p->next; if (p->index >= a && p->index < z) letgo(p); } }
// The block changed hands: whatever we remember about it is wrong now.
void cache_forget(struct inode *i, u64 x) { struct page *p; while ((p = peek_any(i, x)) && (p->flags & PGF_BUSY)) sleep_hard(BQ(p)); if (!p) return; if (p->flags & PGF_DIRTY && disky(i)) waits(i, -1); unlink_page(p); }
void cache_dirty(struct page *p) { if (!p->map || (p->flags & PGF_PIN)) return; if (!(p->flags & PGF_DIRTY)) { pgf_on(p, PGF_DIRTY); if (disky(p->map)) { waits(p->map, 1); wet(p, 1); } } inode_dirty(p->map); }
void cache_shared(struct page *p) { pgf_on(p, PGF_WMAP); if (p->map && !(p->flags & PGF_PIN) && disky(p->map)) wet(p, 1); cache_dirty(p); }
static void lose(struct inode *i, struct page *p) { if (p->flags & PGF_DIRTY && disky(i)) waits(i, -1); unlink_page(p); }
void cache_drop(struct inode *i, u64 from) {
    u64 z = i->top; if (!i->npages) { i->top = MIN(z, from); return; }
    if (z - MIN(from, z) <= (u64)i->npages * 2 + 64) {              // most of them are there, so go by number
        for (u64 x = from, k = 0; x < z && i->npages; x++) { struct page *p; while ((p = peek_any(i, x)) && p->flags & PGF_BUSY) sleep_hard(BQ(p)); if (p) lose(i, p); if (!(++k & 255)) bkl_breath(); }
        if (i->top == z) i->top = MIN(z, from); return;
    }
    for (int w = 0, k = 0; w < 2; w++) for (struct page *p = w ? i->pages : i->wet, *n; p; p = n) {       // a few, far apart
        n = p->next; if (p->index < from) continue;
        if (p->flags & PGF_BUSY) { sleep_hard(BQ(p)); w = 0; n = i->wet ? i->wet : (w = 1, i->pages); continue; }      // who knows what's still there after a nap
        lose(i, p); if (!(++k & 1023)) { bkl_breath(); w = 0; n = i->wet ? i->wet : (w = 1, i->pages); }
    }
}
static int by_index(const void *a, const void *b) { u64 x = (*(struct page *const *)a)->index, y = (*(struct page *const *)b)->index; return x < y ? -1 : x > y; }
void page_sort(struct page **a, int n) {
    int k = 1; while (k < n && a[k - 1]->index <= a[k]->index) k++;
    if (k >= n) return;                         // mostly somebody wrote them one after the other
    for (int s = n / 2 - 1, e = n; e > 1;) {
        int r; if (s >= 0) r = s--; else { e--; struct page *t = a[0]; a[0] = a[e]; a[e] = t; r = 0; }
        for (int c; (c = r * 2 + 1) < e; r = c) { if (c + 1 < e && by_index(&a[c], &a[c + 1]) < 0) c++; if (by_index(&a[r], &a[c]) >= 0) break; struct page *t = a[r]; a[r] = a[c]; a[c] = t; }
    }
}
// Everything that's wet right now goes to the disk. wait: and is there when this returns
static long flush(struct inode *i, int wait) {
    if (!i->op || !i->op->store) return 0;
    long e = 0; enum { MANY = 4096 }; struct page *few[16], **v = few;
    while (i->flushing) sleep_hard(BQ(i));           // one at a time, so whoever asked for a sync really gets one
    i->flushing = 1; if (i->dirty) i->dirty = 2;
    u32 todo = i->nwet, cap = ARRLEN(few); if (todo > cap) { v = kmalloc(MIN(todo, (u32)MANY) * 8); if (v) cap = MIN(todo, (u32)MANY); else v = few; }
    while (todo && i->wet) {
        int n = 0; for (struct page *p = i->wet; p && n < (int)MIN(cap, todo); p = p->next) { pg_get(p); v[n++] = p; }
        todo -= (u32)n; page_sort(v, n);
        for (int k = 0; k < n; k++) {
            struct page *p = v[k];
            if (p->map == i) {
                if (p->flags & PGF_DIRTY) { pgf_off(p, PGF_DIRTY); waits(i, -1); }
                if (!i->wmaps) pgf_off(p, PGF_WMAP);
                wet(p, 0); if (p->flags & PGF_WMAP) wet(p, 1);       // still open for scribbling, so to the back of the line
                if (p->index < PG_UP(i->size) >> 12) { long r = i->op->store(i, p->index, pg_va(p)); if (r < 0) e = r; if ((r == -ENOSPC || r == -ENOMEM) && p->map == i) cache_dirty(p); }      // no room now, maybe later
            }
            pg_put(p); if (!(k & 63)) bkl_breath();
        }
    }
    if (v != few) kfree(v);
    // Only off the list if nobody wrote to it while the disk was busy. Forgetting that loses their pages.
    if (i->dirty == 2 && i->wmaps) i->dirty = 1;
    if (i->dirty == 2) undirty(i);
    if (i->op->touch) i->op->touch(i);
    if (wait && i->op->sync) { long r = i->op->sync(i); if (r < 0 && !e) e = r; }
    if (e) i->werr = (int)e;
    i->flushing = 0; wq_wake(BQ(i), 1);
    return e;
}
long cache_flush(struct inode *i) { return flush(i, 1); }
struct sb *g_sbs; struct slock g_sbl;
// Each file that was dirty when this started gets exactly one turn. A mapped one stays on the list, since its pages can change behind our back.
void sb_writeback(struct sb *s, int maps) {
    slock(&s->wlk); u32 g = ++s->wbgen;
    for (struct inode *i = s->dl; i && (i32)(i->dgen - g) < 0;) {
        if ((i32)(i->syncgen - g) >= 0 || (i->wmaps && !maps)) { i = i->dnext; continue; }
        i->syncgen = g; inode_get(i); flush(i, !s->sync); inode_put(i);      // the wait comes at the end, for all of them together
        i = s->dl;                              // the list may have moved while we slept
    }
    if (s->sync) s->sync(s);
    sunlock(&s->wlk);
}
void vfs_writeback(int maps) { slock(&g_sbl); for (struct sb *s = g_sbs; s; s = s->next) sb_writeback(s, maps); sunlock(&g_sbl); sb_writeback(&g_bsb, maps); }
// Every disk with files on it gets somebody who carries things there. A slow stick then only keeps itself waiting.
static void carrier(void *a) { struct sb *s = a; for (int n = 1; !s->stop; n++) { sleep_on(&s->fq, now_ns() + 4000000000ull); if (!s->stop) sb_writeback(s, n % 8 == 0); } s->fl = 0; wq_wake(&s->fq, 1); }
void sb_watch(struct sb *s) { if (s->sync && !s->fl) { s->stop = 0; s->fl = task_new_kernel(carrier, s, "flush"); } }
void sb_leave(struct sb *s) { s->stop = 1; while (s->fl) { wq_wake(&s->fq, 1); sleep_hard(&s->fq); } if (s->sync) sb_writeback(s, 1); }
void bd_settle(void); void vfs_sync(void) { vfs_writeback(1); bd_settle(); }
long vfs_fsync(struct inode *i, int lazy) {
    if ((i->mode & S_IFMT) == S_IFBLK && i->rdev) { struct inode *blockdev_inode(u64); i = blockdev_inode(i->rdev); if (!i) return 0; }
    long r = i->sb && i->sb->fsync ? i->sb->fsync(i->sb, i, lazy) : cache_flush(i); if (!r) r = i->werr; i->werr = 0; return r;      // also what went wrong when nobody was asking
}
static void now_ts(tspec *t);
long vfs_trunc(struct inode *i, u64 n) {
    int l = disky(i); u64 was; if (l) slock(&i->wr);
    was = i->size; long r = i->op->trunc(i, n);
    if (!r) { now_ts(&i->mt); i->ct = i->mt; inode_dirty(i); if (l && was && !n) i->emptied = 1; }
    if (l) sunlock(&i->wr); return r;
}

static void d_prune(int want);
u64 page_reclaim(u64 want) {
    static u64 hand, dry, seen; u64 got = 0, lim = want < 1024 ? 1 << 17 : g_npages * 2;       // all of it is a lot to look through, so only when it's urgent
    if (now_ns() < dry) return 0;
    for (u64 k = 0; k < lim && got < want; k++) {
        if (++seen > g_npages * 2) { seen = 0; dry = now_ns() + 50000000; break; }              // been everywhere twice and there's nothing
        if (++hand >= g_npages) { hand = 0; if (!cpu()->mheld && cur && !cur->kthread && !cur->held && !cur->jn) d_prune(2000); }      // that one can go to the disk, so not from inside one
        struct page *p = &g_pages[hand];
        if (!(p->flags & PGF_CACHE) || (p->flags & (PGF_PIN | PGF_DIRTY | PGF_WMAP | PGF_BUSY)) || p->ref != 1) continue;
        if (p->flags & PGF_USED) { pgf_off(p, PGF_USED); continue; }
        if (p->map->op == 0) continue;
        if (unlink_if(p, 1)) { got++; seen = 0; }
    }
    return got;
}

void cache_empty(void) {
    for (u64 k = 0; k < g_npages; k++) { struct page *p = &g_pages[k]; if (!(k & 1023)) bkl_breath(); if (p->flags & PGF_CACHE && !(p->flags & (PGF_PIN | PGF_DIRTY | PGF_WMAP | PGF_BUSY)) && p->map && p->map->op) unlink_if(p, 1); }
}

// ---- dentries
static struct dentry *dh[8192], *lru_h, *lru_t; static int nlru;
static u32 dhash(struct dentry *p, const char *n) { u32 h = (u32)((u64)p >> 5) * 2654435761u; while (*n) h = (h ^ (u8)*n++) * 16777619u; return h; }
static void lru_del(struct dentry *d) { if (d->lprev) d->lprev->lnext = d->lnext; else if (lru_h == d) lru_h = d->lnext; else return; if (d->lnext) d->lnext->lprev = d->lprev; else lru_t = d->lprev; d->lprev = d->lnext = 0; nlru--; }
static struct dentry *d_find(struct dentry *p, const char *n, u32 h) { for (struct dentry *d = dh[h & 8191]; d; d = d->hnext) if (d->hash == h && d->parent == p && !strcmp(d->name, n)) return d; return 0; }
volatile u64 d_seq; static struct dentry *d_pool[4]; static const u16 d_len[4] = { 24, 56, 120, 264 };
static void d_unhash(struct dentry *d) { D_MOVE(); struct dentry **q = &dh[d->hash & 8191]; while (*q && *q != d) q = &(*q)->hnext; if (*q) *q = d->hnext; d->hnext = 0; D_MOVE(); }
void d_get(struct dentry *d) { if (!d) return; if (!d->ref++) lru_del(d); }
static int rest(struct dentry *d) {         // nobody's using it. Worth remembering?
    if (d->hash == 0 || (d->sb && d->sb->nocache) || (d->m && d->m->dead)) return 0;
    if (d->parent && !d->parent->hash && d->parent->parent) return 0;      // the folder it's in was deleted in the meantime
    d->lprev = 0; d->lnext = lru_h; if (lru_h) lru_h->lprev = d; else lru_t = d; lru_h = d; nlru++; return 1;
}
static void d_free(struct dentry *d) {
    while (d) {
        struct dentry *p = d->parent; struct mnt *m = !p && d->m && d->m->root == d ? d->m : 0;
        d_unhash(d);
        if (p) { if (d->sibp) d->sibp->sib = d->sib; else if (p->kids == d) p->kids = d->sib; if (d->sib) d->sib->sibp = d->sibp; }
        struct inode *i = d->i; if (i) for (struct dentry **q = &i->al; *q; q = &(*q)->anext) if (*q == d) { *q = d->anext; break; }
        D_MOVE(); int k = d->cls; wipe(d, sizeof *d + d_len[k]); d->kids = d_pool[k]; d_pool[k] = d; D_MOVE();
        inode_put(i); if (m) mnt_free(m);
        if (!p || --p->ref || rest(p)) return;
        d = p;
    }
}
static void d_prune(int want) { while (want-- > 0 && lru_t) { struct dentry *d = lru_t; lru_del(d); d_free(d); } }
// Two mounts can show the same folder, and each remembers names by itself.
void d_stale(struct dentry *p, const char *n) {
    struct inode *i = p->i; if (!i->al || !i->al->anext) return;
    for (struct dentry *a = i->al, *x; a; a = x) { x = a->anext; struct dentry *c = a == p ? 0 : d_find(a, n, dhash(a, n) | 1); if (!c) continue; if (c->ref) d_drop(c); else { lru_del(c); d_free(c); } }
}
void d_name(struct dentry *d, struct inode *i) { d->i = i; if (S_ISDIR(i->mode)) { d->anext = i->al; i->al = d; } if (d->parent) d_stale(d->parent, d->name); }
// Before an unmount: every cached name on that filesystem goes. Letting go of children frees parents, so round and round.
static void unpark(struct dentry *d);
void vfs_forget(struct mnt *m) {          // 0: whatever has been taken down
    unpark(0);
    for (;;) {
        struct dentry *mine = 0, *n; for (struct dentry *d = lru_h; d; d = n) { n = d->lnext; if (!d->m || (m ? d->m != m : !d->m->dead)) continue; lru_del(d); d_unhash(d); d->lnext = mine; mine = d; }
        if (!mine) return;
        for (; mine; mine = n) { n = mine->lnext; mine->lnext = 0; d_free(mine); }
    }
}
void d_put(struct dentry *d) {
    if (!d || --d->ref) return;
    if (!rest(d)) d_free(d); else if (nlru > 40000) d_prune(4000);
}
struct dentry *d_attach(struct dentry *p, const char *n, struct inode *i) {
    int k = 0; while (k < 3 && strlen(n) >= d_len[k]) k++;
    struct dentry *d = d_pool[k]; if (d) d_pool[k] = d->kids; else { d = kmalloc(sizeof *d + d_len[k]); wipe(d, sizeof *d + d_len[k]); }
    d->kids = 0; d->cls = k; strlcpy(d->name, n, d_len[k]); d->ref = 1; d->i = i; d->parent = p; d->m = p ? p->m : 0; d->anext = 0; if (i && S_ISDIR(i->mode)) { d->anext = i->al; i->al = d; }
    if (p) { d_get(p); d->sb = p->sb; d->sib = p->kids; if (p->kids) p->kids->sibp = d; p->kids = d; d->hash = dhash(p, n) | 1; d->hnext = dh[d->hash & 8191]; __atomic_store_n(&dh[d->hash & 8191], d, __ATOMIC_RELEASE); }
    return d;
}
// The name no longer means this file: keep the dentry for whoever holds it, but nobody finds it again.
// Names remembered under it go too. One "there's no such file" is enough to keep a deleted folder's space.
static void unpark(struct dentry *d);
void d_drop(struct dentry *d) {
    d_unhash(d); d->hash = 0; unpark(d);
    for (struct dentry *k = d->kids, *n; k; k = n) { n = k->sib; if (!k->ref) { lru_del(k); d_free(k); } }
}
struct dentry *d_lookup(struct dentry *d, const char *n) {
    if (!d->i || !S_ISDIR(d->i->mode)) return ERR_PTR(-ENOTDIR);
    u32 h = dhash(d, n) | 1;
    struct dentry *c = d_find(d, n, h);
    if (c) { d_get(c); return c; }
    struct inode *i = 0;
    if (!d->i->op || !d->i->op->lookup) return ERR_PTR(-ENOENT);
    long r = d->i->op->lookup(d->i, n, &i);
    if (r && r != -ENOENT) return ERR_PTR(r);
    if ((c = d_find(d, n, h))) { d_get(c); if (i) inode_put(i); return c; }
    return d_attach(d, n, i);
}
static struct dentry *down(struct dentry *d) { while (d->mnt) { struct dentry *m = d->mnt; d_get(m); d_put(d); d = m; } return d; }
struct dentry *g_root;

static struct dentry *walk(struct dentry *at, const char *path, int fl, char *last, int depth) {
    struct proc *p = cur ? cur->p : 0;
    struct fence *z = cur ? cur->fence : 0; if (z && *path == '/' && z->how & 8) return ERR_PTR(-EXDEV);
    struct dentry *root = z && z->top ? z->top : p && p->root ? p->root : g_root;
    struct dentry *d = *path == '/' ? root : at ? at : p && p->cwd ? p->cwd : root;
    if (depth > 20) return ERR_PTR(-ELOOP);
    if (!*path) return ERR_PTR(-ENOENT);
    d_get(d);
    for (;;) {
        while (*path == '/') path++;
        if (!*path) { if (fl & LK_PARENT) { d_put(d); return ERR_PTR(-EEXIST); } return d; }
        const char *e = path; while (*e && *e != '/') e++;
        u64 n = (u64)(e - path);
        if (n > 255) { d_put(d); return ERR_PTR(-ENAMETOOLONG); }
        const char *rest = e; while (*rest == '/') rest++;
        char nm[256]; memcpy(nm, path, n); nm[n] = 0;
        if (!d->i || !S_ISDIR(d->i->mode)) { d_put(d); return ERR_PTR(-ENOTDIR); }
        if (may(d->i, 1)) { d_put(d); return ERR_PTR(-EACCES); }
        if (!*rest && (fl & LK_PARENT)) { if (!strcmp(nm, ".") || !strcmp(nm, "..")) { d_put(d); return ERR_PTR(-EEXIST); } strcpy(last, nm); if (*e == '/') strcat(last, "/"); return d; }
        path = e;
        if (!strcmp(nm, ".")) continue;
        struct dentry *c;
        if (!strcmp(nm, "..")) {
            if (z && z->how & 8 && d == root) { d_put(d); return ERR_PTR(-EXDEV); }
            while (d != root && !d->parent && d->covered) { c = d->covered; d_get(c); d_put(d); d = c; }
            if (d != root) { if (d->parent) { c = d->parent; d_get(c); d_put(d); d = c; } if (d != root) d = down(d); }
            if (z && z->how & 1 && d->m != z->m) { d_put(d); return ERR_PTR(-EXDEV); }
            continue;
        }
        c = d_lookup(d, nm);
        if (IS_ERR(c)) { d_put(d); return c; }
        c = down(c); if (z && z->how & 1 && c->m != z->m) { d_put(c); d_put(d); return ERR_PTR(-EXDEV); }
        if (!c->i) { d_put(c); d_put(d); return ERR_PTR(-ENOENT); }
        if (S_ISLNK(c->i->mode) && (*rest || *e == '/' || !(fl & LK_NOFOLLOW))) {
            struct dentry *t; int magic = c->i->op->follow != 0;
            if (z && (z->how & 4 || (magic && z->how & 26))) { d_put(c); d_put(d); return ERR_PTR(!(z->how & 6) ? -EXDEV : -ELOOP); }
            if (magic && (t = c->i->op->follow(c->i))) { if (IS_ERR(t)) { d_put(c); d_put(d); return t; } }
            else {
                char *b = kmalloc(4096); long r = c->i->op->readlink(c->i, b, 4095);
                if (r < 0) { kfree(b); d_put(c); d_put(d); return ERR_PTR(r); }
                b[r] = 0;
                t = walk(d, b, 0, 0, depth + 1);
                kfree(b);
            }
            d_put(c); d_put(d);
            if (IS_ERR(t)) return t;
            if (!t->i) { d_put(t); return ERR_PTR(-ENOENT); }
            d = t; continue;
        }
        d_put(d); d = c;
    }
}
struct dentry *path_walk(struct dentry *at, const char *path, int fl, char *last) { return walk(at, path, fl, last, 0); }
struct dentry *path_at(int dfd, const char *path, int fl, char *last) {
    if (*path == '/' || dfd == AT_FDCWD) return walk(0, path, fl, last, 0);
    struct file *f = fd_file(dfd);
    if (!f) return ERR_PTR(-EBADF);
    struct dentry *d = f->d; if (!d) { file_put(f); return ERR_PTR(-ENOTDIR); }
    d_get(d); file_put(f);
    struct dentry *r = *path ? walk(d, path, fl, last, 0) : ERR_PTR(-ENOENT);
    d_put(d);
    return r;
}
int d_path(struct dentry *d, char *out, int cap) { int n = d_path_in(d, cur && cur->p && cur->p->root ? cur->p->root : g_root, out, cap); return n < 0 ? (int)strlen(out) : n; }
int d_path_in(struct dentry *d, struct dentry *root, char *out, int cap) {
    char *b = kmalloc(4200); int at = 4199; b[at] = 0;
    int gone = d && !d->hash && d->parent, lost = 0;
    while (d && d != root) {
        if (!d->parent) { lost = !d->covered; if (d->covered) { d = d->covered; continue; } if (d->name[0] && at == 4199) { int n = (int)strlen(d->name); at -= n; memcpy(b + at, d->name, (u64)n); } break; }
        int n = (int)strlen(d->name); if (at - n - 1 < 0) break;
        at -= n; memcpy(b + at, d->name, (u64)n); b[--at] = '/'; d = d->parent;
    }
    if (at == 4199) b[--at] = '/';
    int n = 4199 - at;
    strlcpy(out, b + at, (u64)cap); kfree(b);
    if (gone && n + 11 < cap) { strcpy(out + n, " (deleted)"); n += 10; }
    return lost ? -1 : n < cap ? n : cap - 1;
}

// stat without any lock, as long as every name on the way is one we remember. Nothing is held: names and inodes can turn into other names and inodes under us, never into anything else.
// If d_seq hasn't moved by the end, what we saw was true. "No such file" counts too, that's what most of these are.
static long glance(const char *path, int nofollow, struct inode **out, struct dentry **od) {      // 1: ask properly
    struct proc *p = cur->p; struct dentry *root = p->root, *d = *path == '/' ? root : p->cwd;
    if (!root || !d || !*path) return 1;
    for (;;) {
        while (*path == '/') path++;
        struct inode *i = d->i; if (!i) return 1;
        if (!*path) { *out = i; *od = d; return 0; }
        if (!S_ISDIR(i->mode) || may(i, 1)) return 1;
        char nm[256]; u64 n = 0; while (path[n] && path[n] != '/') { nm[n] = path[n]; n++; }
        nm[n] = 0; path += n;
        if (nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2]))) { if (nm[1] && d != root && (!(d = d->parent) || d->mnt)) return 1; continue; }
        u32 h = dhash(d, nm) | 1; int lim = 1000; struct dentry *c = __atomic_load_n(&dh[h & 8191], __ATOMIC_ACQUIRE);
        while (c && --lim && !(c->hash == h && c->parent == d && !strcmp(c->name, nm))) c = c->hnext;
        if (!c || !lim) return 1;
        for (struct dentry *m; (m = c->mnt) && --lim > 0;) c = m;
        if (!(i = c->i)) return c->sb && c->sb->nocache ? 1 : -ENOENT;
        if (S_ISLNK(i->mode) && (*path || !nofollow)) return 1;
        d = c;
    }
}
int st_quick(struct registers *r, long *out) {
    int nr = (int)r->rax, at = nr == 262; u64 up = at ? r->rsi : r->rdi, to = at ? r->rdx : r->rsi; u32 fl = at ? (u32)r->r10 : nr == 6 ? 0x100 : 0; struct kstat s; char path[256];
    if (fl & ~0x1100u) return 0;
    if (nr != 5 && str_in(path, up, sizeof path) < 0) return 0;
    if (nr == 5 || (at && !path[0] && fl & 0x1000)) {
        struct file *f = fd_grab(cur->fd, (int)r->rdi); if (!f) return 0;
        struct inode *i = f->i; int ok = i && !(i->op && i->op->look);
        if (ok) inode_stat(i, &s);
        file_put(f); if (!ok) return 0;
        *out = PUT(to, s); return 1;
    }
    if (at && path[0] != '/' && (int)r->rdi != AT_FDCWD) return 0;
    u64 was = __atomic_load_n(&d_seq, __ATOMIC_ACQUIRE); struct inode *i = 0; if (was & 1) return 0;
    struct dentry *d; long e = glance(path, fl & 0x100, &i, &d); if (e == 1) return 0;
    if (!e) { const struct iops *op = i->op; if (op && op->look) return 0; inode_stat(i, &s); }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&d_seq, __ATOMIC_ACQUIRE) != was) return 0;
    *out = e ? e : PUT(to, s); return 1;
}

// ---- parking. A file that was only read stays around after close, one per CPU and name, still holding on to that name. Opening it again just hands it back, and nobody else has to hear about it.
static u32 lot(struct dentry *d) { return (u32)(((u64)d >> 6) * 2654435761u >> 16) & 63; }
static struct file *take(struct file **s) { return __atomic_load_n(s, __ATOMIC_RELAXED) ? __atomic_exchange_n(s, 0, __ATOMIC_ACQ_REL) : 0; }
static void tow(struct file *f) { if (f) { __atomic_store_n(&f->ref, 1, __ATOMIC_RELEASE); file_put(f); } }
static void unpark(struct dentry *d) {      // 0: all of them. The big lock is ours
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (int i = 0; i < g_ncpu; i++) for (u32 k = d ? lot(d) : 0; k < 64; k++) { struct file **s = &g_cpu[i].park[k]; if (!d || (*s && (*s)->d == d)) tow(take(s)); if (d) break; }
}
#define PLAIN(f) ((f)->op == &reg_fops && !((f)->flags & (O_ACC | O_PATH | O_NONBLOCK)) && !(f)->eps && !(f)->fl && (f)->d && (f)->d->hash && (f)->d->sb && !(f)->d->sb->nocache && (f)->i == (f)->d->i && !(f)->i->locks && (f)->i->flk_own != (f) && !(f)->i->op->open && !(f)->i->op->look)
int cl_quick(int fd, long *out) {
    struct fdt *t = cur->fd; lk(&t->l);
    struct file *f = fd >= 0 && fd < t->cap ? t->f[fd] : 0; int one = 1;
    if (!f || !PLAIN(f)) { ulk(&t->l); return 0; }
    __atomic_store_n(&t->f[fd], 0, __ATOMIC_SEQ_CST); ulk(&t->l); *out = 0;
    if (!__atomic_compare_exchange_n(&f->ref, &one, -(1 << 30), 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) { file_put(f); return 1; }      // someone's still reading
    struct dentry *d = f->d; struct file **s = &cpu()->park[lot(d)];
    tow(__atomic_exchange_n(s, f, __ATOMIC_SEQ_CST));
    if (!__atomic_load_n(&d->hash, __ATOMIC_SEQ_CST)) tow(take(s));      // the name went while we were at it
    return 1;
}
int op_quick(struct registers *r, long *out) {
    int at = r->rax == 257; u64 up = at ? r->rsi : r->rdi; u32 fl = (u32)(at ? r->rdx : r->rsi); char path[256];
    if (fl & ~(u32)(O_CLOEXEC | O_NOCTTY | 0100000) || str_in(path, up, sizeof path) < 0) return 0;
    if (at && path[0] != '/' && (int)r->rdi != AT_FDCWD) return 0;
    u64 was = __atomic_load_n(&d_seq, __ATOMIC_ACQUIRE); struct inode *i = 0; struct dentry *d = 0; if (was & 1) return 0;
    long e = glance(path, 0, &i, &d); if (e == 1) return 0;
    struct file *f = 0;
    if (!e) {
        if (!S_ISREG(i->mode) || may(i, 4)) return 0;
        struct file **s = &cpu()->park[lot(d)]; if (!*s || !(f = take(s))) return 0;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&d_seq, __ATOMIC_ACQUIRE) != was || (f && f->d != d)) { tow(f); return 0; }
    if (e) { *out = e; return 1; }
    const struct fops *op = f->op; i = f->i; memset((char *)f + sizeof f->ref, 0, sizeof *f - sizeof f->ref);
    f->i = i; f->d = d; f->op = op; f->flags = fl & ~(u32)O_NOCTTY; __atomic_store_n(&f->ref, 1, __ATOMIC_RELEASE);
    *out = fd_install(f, 0, !!(fl & O_CLOEXEC)); return 1;
}

// ---- open files
static struct file *fl_free; static lk_t fl_l;
struct file *file_new(struct inode *i, struct dentry *d, const struct fops *op, u32 fl) {
    // Closed files only ever become other files. That's what lets fd_grab look at one that may be closing.
    lk(&fl_l); struct file *f = fl_free; if (f) fl_free = f->priv; ulk(&fl_l);
    if (!f) f = kzalloc(sizeof *f);
    memset((char *)f + sizeof f->ref, 0, sizeof *f - sizeof f->ref);
    f->i = i; f->d = d; f->op = op; f->flags = fl;      // takes over the caller's refs
    __atomic_store_n(&f->ref, 1, __ATOMIC_RELEASE);
    return f;
}
void file_get(struct file *f) { __atomic_fetch_add(&f->ref, 1, __ATOMIC_RELAXED); }
void ep_forget(struct file *f);
void locks_drop_file(struct file *f);
void file_put(struct file *f) {
    if (!f || __atomic_sub_fetch(&f->ref, 1, __ATOMIC_ACQ_REL)) return;
    int big = bkl_mine(); if (!big) { bkl_lock(); cur->tail = 1; }
    f->ref = -(1 << 30);                    // closing: nobody gets hold of it now
    if (f->eps) ep_forget(f);
    if (f->fl || (f->i && f->i->flk_own == f) || (f->i && f->i->locks)) locks_drop_file(f);
    if (f->op && f->op->close) f->op->close(f);
    if (f->i && f->i->emptied && f->flags & O_ACC) { f->i->emptied = 0; if (f->i->dirty && f->i->nlink) cache_flush(f->i); }      // rewritten from scratch: don't sit on the new version
    if (f->flags & O_ACC && !(f->flags & O_PATH)) notify_at(f->d, 8);       // done writing
    if (f->d) d_put(f->d);
    if (f->i) inode_put(f->i);
    lk(&fl_l); f->priv = fl_free; f->ref = 0; fl_free = f; ulk(&fl_l);
    if (!big) bkl_unlock();
}
static void now_ts(tspec *t) { u64 n = wall_ns(); t->sec = n / 1000000000; t->nsec = n % 1000000000; }

static struct file *open_dentry(struct dentry *d, u32 fl) {     // eats the dentry ref
    struct inode *i = d->i; long r;
    if (fl & O_PATH) { inode_get(i); static const struct fops none; return file_new(i, d, &none, fl); }
    int acc = fl & O_ACC, m = (acc != O_WRONLY ? 4 : 0) | (acc ? 2 : 0);
    if (S_ISDIR(i->mode) && acc) { d_put(d); return ERR_PTR(-EISDIR); }
    if ((r = may(i, m))) { d_put(d); return ERR_PTR(r); }
    if (acc && d_ro(d) && S_ISREG(i->mode)) { d_put(d); return ERR_PTR(-EROFS); }
    if ((fl & O_TRUNC) && S_ISREG(i->mode) && i->op->trunc && acc) { r = vfs_trunc(i, 0); if (r) { d_put(d); return ERR_PTR(r); } }
    void *priv = 0; const struct fops *op = i->fop;
    if ((i->mode & S_IFMT) == S_IFCHR || (i->mode & S_IFMT) == S_IFBLK) { if (d->m && d->m->fl & 4) { d_put(d); return ERR_PTR(-EACCES); } op = dev_fops(i->rdev, &priv, i->mode); if (!op) { d_put(d); return ERR_PTR(-ENXIO); } }
    if ((i->mode & S_IFMT) == S_IFIFO) { extern const struct fops fifo_fops; op = &fifo_fops; }
    if ((i->mode & S_IFMT) == S_IFSOCK) { d_put(d); return ERR_PTR(-ENXIO); }
    if (!op) { d_put(d); return ERR_PTR(-ENXIO); }
    inode_get(i);
    struct file *f = file_new(i, d, op, fl & ~(u32)(O_CREAT | O_EXCL | O_NOCTTY | O_TRUNC));
    f->priv = priv;
    long dev_opened(struct file *f), bd_claim(struct file *f);
    if ((i->mode & S_IFMT) == S_IFBLK && fl & O_EXCL && (r = bd_claim(f))) { file_put(f); return ERR_PTR(r); }
    if ((i->mode & S_IFMT) == S_IFCHR && (r = dev_opened(f))) { static const struct fops none; f->op = &none; file_put(f); return ERR_PTR(r); }
    if (i->op && i->op->open && (r = i->op->open(i, f))) { static const struct fops none; f->op = &none; file_put(f); return ERR_PTR(r); }
    return f;
}
struct file *file_open(struct dentry *at, const char *path, u32 fl, u32 mode) {
    char last[260]; struct dentry *d; long r;
    if (!(fl & O_CREAT)) {
        d = walk(at, path, fl & O_NOFOLLOW ? LK_NOFOLLOW : 0, 0, 0);
        if (IS_ERR(d)) return (void *)d;
        if (S_ISLNK(d->i->mode) && !(fl & O_PATH)) { d_put(d); return ERR_PTR(-ELOOP); }
        if ((fl & O_DIRECTORY) && !S_ISDIR(d->i->mode)) { d_put(d); return ERR_PTR(-ENOTDIR); }
        return open_dentry(d, fl);
    }
    for (int go = 0; go < 20; go++) {
        struct dentry *p = walk(at, path, LK_PARENT, last, 0);
        if (IS_ERR(p)) { if (PTR_ERR(p) == -EEXIST) return ERR_PTR(-EISDIR); return (void *)p; }
        if (last[strlen(last) - 1] == '/') { d_put(p); return ERR_PTR(-EISDIR); }
        d = d_lookup(p, last);
        if (IS_ERR(d)) { d_put(p); return (void *)d; }
        d = down(d);
        if (d->i) {
            d_put(p);
            if (fl & O_EXCL) { d_put(d); return ERR_PTR(-EEXIST); }
            if (S_ISLNK(d->i->mode)) {
                if (fl & O_NOFOLLOW) { d_put(d); return ERR_PTR(-ELOOP); }
                struct dentry *t = walk(at, path, 0, 0, 0);
                if (!IS_ERR(t)) { d_put(d); return open_dentry(t, fl); }
                char *b = kmalloc(4096); r = d->i->op->readlink(d->i, b, 4095); d_put(d);
                if (r < 0) { kfree(b); return ERR_PTR(r); }
                b[r] = 0; struct file *f = file_open(at, b, fl, mode); kfree(b); return f;
            }
            if (S_ISDIR(d->i->mode)) { d_put(d); return ERR_PTR(-EISDIR); }
            return open_dentry(d, fl);
        }
        if (d_ro(p)) { d_put(d); d_put(p); return ERR_PTR(-EROFS); }
        if ((r = may(p->i, 3)) || !p->i->op->create) { d_put(d); d_put(p); return ERR_PTR(r ? r : -EPERM); }
        struct inode *i = 0;
        r = p->i->op->create(p->i, last, S_IFREG | (mode & 07777 & ~(cur->p ? cur->p->umask : 0)), 0, 0, &i);
        if (r == -EEXIST) { d_drop(d); d_put(d); d_put(p); continue; }
        if (r) { d_put(d); d_put(p); return ERR_PTR(r); }
        d_name(d, i);
        notify_ev(p->i, last, 0x100, i);
        d_put(p);
        inode_get(i);
        struct file *f = file_new(i, d, i->fop, fl & ~(u32)(O_CREAT | O_EXCL | O_NOCTTY | O_TRUNC));
        return f;
    }
    return ERR_PTR(-EEXIST);
}
long vfs_mknod(struct dentry *at, const char *path, u32 mode, u64 rdev, const char *link) {
    char last[260];
    struct dentry *p = walk(at, path, LK_PARENT, last, 0);
    if (IS_ERR(p)) return PTR_ERR(p);
    u64 n = strlen(last); int sl = last[n - 1] == '/'; if (sl) last[n - 1] = 0;
    struct dentry *d = d_lookup(p, last); long r;
    if (IS_ERR(d)) { d_put(p); return PTR_ERR(d); }
    if (d->i) r = -EEXIST;
    else if (sl && !S_ISDIR(mode)) r = -ENOENT;
    else if (d_ro(p)) r = -EROFS;
    else if ((r = may(p->i, 3))) ;
    else if (!p->i->op->create) r = -EPERM;
    else { struct inode *i = 0; r = p->i->op->create(p->i, last, mode, rdev, link, &i); if (!r) { d_name(d, i); notify_ev(p->i, last, 0x100 | (S_ISDIR(mode) ? 0x40000000 : 0), i); } }
    if (r == -EEXIST && !d->i) d_drop(d);
    d_put(d); d_put(p);
    return r;
}
// ---- reading and writing through the cache
long gen_read(struct file *f, struct uio *u, u64 *pos) {
    struct inode *i = f->i; long done = 0;
    if (S_ISDIR(i->mode)) return -EISDIR;
    u64 first = *pos >> 12; struct ra *a = &f->ra; if (first != a->next && (first < a->next || first >= a->end)) { a->n = 0; a->next = ~0ull; }      // jumped
    while (u->left && *pos < i->size) {
        // Gather a handful of pages, then copy them out while others get on with their lives.
        struct page *pp[16]; int k = 0; u64 at = *pos, n = 0, lim = MIN(u->left, i->size - at);
        while (k < 16 && n < lim) {
            u64 x = (at + n) >> 12; struct page *p = cache_peek(i, x);
            if (!p && k) break;
            if (a->n && x >= a->mark) ra_more(i, a);
            if (!p) p = cache_next(i, a, x, (lim - n + 4095) >> 12);
            if (IS_ERR(p)) return done ? done : PTR_ERR(p);
            pp[k++] = p; n += MIN(PG_SZ - ((at + n) & 4095), lim - n);
        }
        *pos = at + n;
        int open = !u->kern && n >= 1024; if (open) bkl_unlock();
        u64 got = 0; long r = 0;
        for (int j = 0; j < k; j++) { u64 o = (at + got) & 4095, w = MIN(PG_SZ - o, n - got); r = uio_put(u, (char *)pg_va(pp[j]) + o, w); if (r > 0) got += (u64)r; if (r != (long)w) break; }
        if (open) bkl_lock();
        for (int j = 0; j < k; j++) pg_put(pp[j]);
        done += (long)got; a->next = (at + got) >> 12;
        if (got < n) { *pos = at + got; return done ? done : r ? r : -EFAULT; }
    }
    return done;
}
// More to do than this disk manages in a while? Then whoever keeps adding to it waits a little as well.
static void hold_back(struct inode *i) {
    struct load *l = i->ld; struct sb *s = i->sb; if (!l) return;
    if (s->fl && l->n > l->lim / 8) wq_wake(&s->fq, 1);
    if (l->n > l->lim && s->fl) { u32 g = s->wbgen; while (l->n > l->lim && s->fl && (i32)(s->wbgen - g) < 2) { wq_wake(&s->fq, 1); sleep_till(&l->q, now_ns() + 100000000); } }
    else if (l->n > l->lim || ndirty > g_total_pages / 8) cache_flush(i);
}
static long wr(struct file *f, struct uio *u, u64 *pos) {
    struct inode *i = f->i; long done = 0; u32 k = 0;
    if (S_ISDIR(i->mode)) return -EISDIR;
    if (f->flags & O_APPEND) *pos = i->size;
    if (i->seals & 24 || (i->seals & 4 && *pos + u->left > i->size)) return -EPERM;
    int mem = !i->op->store; long ext2_room(struct inode *, u64);
    if (!mem && u->left) { long fat_room(struct inode *, u64); long e = fat_room(i, *pos + u->left); if (e) return e; }
    while (u->left) {
        if (mem && !(k++ & 15) && g_pin_pages > g_total_pages / 2) return done ? done : -ENOSPC;        // half of it is plenty
        if (!mem && !(k++ & 63)) { if (k > 1) hold_back(i); long e = ext2_room(i, *pos >> 12); if (e < 0) { if (!done) return e; break; } if (e) k = 0; }      // tight: ask again for the next page
        u64 x = *pos >> 12, o = *pos & 4095, n = MIN(PG_SZ - o, u->left);
        struct page *p = cache_peek(i, x);
        if (!p) {
            if (x >= PG_UP(i->size) >> 12 || (o == 0 && n == PG_SZ && !peek_any(i, x))) {
                p = peek_any(i, x) ? cache_get(i, x) : cache_new(i, x, 1);
                if (p == ERR_PTR(-EEXIST)) { k--; continue; }
                if (!p) return done ? done : -ENOMEM;
                if (!IS_ERR(p) && p->ref == 1) { if (mem) pin(p); pg_get(p); }
            } else p = cache_get(i, x);
        }
        if (IS_ERR(p)) return done ? done : PTR_ERR(p);
        u64 at = *pos; *pos = at + n;
        int open = !u->kern && n >= 1024 && !(f->flags & O_APPEND); if (open) bkl_unlock();
        long r = uio_get(u, (char *)pg_va(p) + o, n);
        if (open) bkl_lock();
        if (r < (long)n) *pos = at + (r > 0 ? (u64)r : 0);
        if (r > 0) {
            if (p->map == i) cache_dirty(p);
            done += r;
            if (at + (u64)r > i->size) i->size = at + (u64)r;
        }
        pg_put(p);
        if (r <= 0) return done ? done : r;
        if ((u64)r < n) break;
    }
    if (done) { now_ts(&i->mt); i->ct = i->mt; inode_dirty(i); }
    if (!mem) hold_back(i);
    return done;
}
long gen_write(struct file *f, struct uio *u, u64 *pos) {
    struct inode *i = f->i; int l = disky(i); if (g_free_pages < g_memmin && !u->kern) mem_wait();
    if (l) slock(&i->wr);
    long r = wr(f, u, pos); if (l) sunlock(&i->wr);
    if (r > 0 && l && f->flags & 010000) { long e = vfs_fsync(i, !(f->flags & 04000000)); if (e < 0) return e; }      // O_DSYNC, and O_SYNC on top
    return r;
}
const struct fops reg_fops = { .read = gen_read, .write = gen_write };
long file_kread(struct file *f, u64 off, void *b, u64 n) { struct iov v; struct uio u; uio_one(&u, &v, b, n, 1); return f->op->read ? f->op->read(f, &u, &off) : -EINVAL; }
long file_kwrite(struct file *f, u64 off, const void *b, u64 n) { struct iov v; struct uio u; uio_one(&u, &v, (void *)b, n, 1); return f->op->write ? f->op->write(f, &u, &off) : -EINVAL; }

// ---- directories
int dir_emit(struct dirctx *c, const char *n, int len, u64 ino, u64 next, u32 mode) {
    len = MIN(len, 255); u64 sz = (19 + (u64)len + 1 + 7) & ~7ull;
    if (sz > c->cap) { c->full = 1; return 0; }
    char b[300]; memset(b, 0, sz);
    *(u64 *)b = ino ? ino : 1; *(u64 *)(b + 8) = next; *(u16 *)(b + 16) = (u16)sz; b[18] = (char)((mode & S_IFMT) >> 12);
    memcpy(b + 19, n, (u64)len);
    if (uio_put(c->u, b, sz) != (long)sz) { c->full = 1; return 0; }
    c->cap -= sz; c->any = 1;
    return 1;
}
static long dir_rd(struct file *f, struct dirctx *c) { return f->i->op->readdir ? f->i->op->readdir(f, c) : -ENOTDIR; }
const struct fops dir_fops = { .readdir = dir_rd };

// ---- fd tables
struct file *fd_file(int fd) { return fd_grab(cur->fd, fd); }
// The same without the big lock. The file may be closing under our nose, but it's still a file: take a ref only if it has one, then look again.
struct file *fd_grab(struct fdt *t, int fd) {
    for (;;) {
        if (fd < 0 || fd >= __atomic_load_n(&t->cap, __ATOMIC_ACQUIRE)) return 0;
        struct file **v = __atomic_load_n(&t->f, __ATOMIC_ACQUIRE), *f = __atomic_load_n(&v[fd = (int)below((u64)fd, (u64)t->cap)], __ATOMIC_ACQUIRE);
        if (!f) return 0;
        int n = __atomic_load_n(&f->ref, __ATOMIC_RELAXED); while (n > 0 && !__atomic_compare_exchange_n(&f->ref, &n, n + 1, 1, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) { }
        if (n <= 0) { flush_poll(cpu()); cpu_pause(); continue; }
        if (__atomic_load_n(&__atomic_load_n(&t->f, __ATOMIC_ACQUIRE)[fd], __ATOMIC_ACQUIRE) == f) return f;
        file_put(f);
    }
}
// read and pread of a file that's in memory. Hands over to gen_read where the disk comes in.
int rd_quick(struct registers *r, long *out) {
    struct fdt *t = cur->fd; int fd = (int)r->rdi, mine = t->ref == 1, pr = r->rax == 17; u64 to = r->rsi, n = r->rdx, at, done = 0;
    if ((long)n < 0 || !uok(to, n) || (pr && (long)r->r10 < 0)) return 0;
    // With one thread nobody can close it behind our back, so don't even count.
    struct file *f = mine ? (fd >= 0 && fd < t->cap ? t->f[below((u64)fd, (u64)t->cap)] : 0) : fd_grab(t, fd);
    if (!f) return 0;
    struct inode *i = f->i; int ok = 0;
    if (f->op->read != gen_read || !i || S_ISDIR(i->mode) || f->flags & O_PATH || (f->flags & O_ACC) == O_WRONLY) goto out;
    at = pr ? r->r10 : __atomic_load_n(&f->pos, __ATOMIC_RELAXED); u64 sz = __atomic_load_n(&i->size, __ATOMIC_ACQUIRE);
    if (at >= sz || !n) { ok = 1; *out = 0; goto out; }
    n = MIN(n, sz - at);
    if (f->ra.n && (at + n) >> 12 >= f->ra.mark) goto out;        // time to get more
    struct page *p = cache_peek(i, at >> 12);
    if (!p) goto out;
    if (!pr) { u64 was = at; if (!__atomic_compare_exchange_n(&f->pos, &was, at + n, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) { pg_put(p); goto out; } }
    if (f->ra.next == at >> 12) f->ra.next = (at + n) >> 12;
    ok = 1;
    while (p) {
        u64 o = (at + done) & 4095, k = MIN(PG_SZ - o, n - done); extern u64 raw_copy(void *, const void *, u64);
        u64 left = raw_copy((void *)(to + done), (char *)pg_va(p) + o, k);
        pg_put(p); done += k - left;
        if (left || done == n) break;
        p = cache_peek(i, (at + done) >> 12);
    }
    *out = (long)done;
    if (done < n && !p) {
        struct iov v; struct uio u; u64 pos = at + done; uio_one(&u, &v, (void *)(to + done), n - done, 0);
        bkl_lock(); cur->tail = 1; long e = gen_read(f, &u, &pos); bkl_unlock();
        if (e > 0) done += (u64)e; *out = done ? (long)done : e;
    } else if (!done) *out = -EFAULT;
    if (!pr && done < n) { u64 e = at + n; __atomic_compare_exchange_n(&f->pos, &e, at + done, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); }
out:
    if (!mine) file_put(f);
    return ok;
}
void locks_drop_posix(struct inode *i, int pid);
int fd_install(struct file *f, int from, int cx) {
    struct fdt *t = cur->fd; int i = from;
    if (IS_ERR(f)) return (int)PTR_ERR(f);
    struct file **f2 = 0; u8 *c2 = 0; int n = 0;
    for (;;) {
        lk(&t->l); for (i = from; i < t->cap && t->f[i];) i++;
        if (i < t->cap || i < n || (u64)i >= (cur->p ? cur->p->rlim[7][0] : 1024)) break;
        ulk(&t->l); kfree(f2); kfree(c2);      // too small. Memory comes from outside the lock, then see if it's still true
        n = MAX(MAX(64, t->cap * 2), i + 1); f2 = kzalloc((u64)n * 8 + 8); c2 = kzalloc((u64)n);
    }
    if ((u64)i >= (cur->p ? cur->p->rlim[7][0] : 1024)) { ulk(&t->l); kfree(f2); kfree(c2); file_put(f); return -EMFILE; }
    if (i >= t->cap) {
        // Another thread may be reading the old table this very moment, so it stays around until the whole thing goes.
        memcpy(f2 + 1, t->f, (u64)t->cap * 8); f2[0] = t->old; t->old = f2;
        memcpy(c2, t->cx, (u64)t->cap); u8 *was = t->cx; t->cx = c2; c2 = was; f2 = f2 + 1;
        __atomic_store_n(&t->f, f2, __ATOMIC_RELEASE); __atomic_store_n(&t->cap, n, __ATOMIC_RELEASE); f2 = 0;
    }
    t->cx[i] = (u8)cx; __atomic_store_n(&t->f[i], f, __ATOMIC_RELEASE); ulk(&t->l); kfree(f2); kfree(c2);
    return i;
}
// dup2: whatever was there goes, in one move, so nobody can grab the number in between.
int fd_swap(struct file *f, int n, int cx) {
    struct fdt *t = cur->fd; lk(&t->l); struct file *o = n < t->cap ? t->f[n] : 0;
    if (!o) { ulk(&t->l); return fd_install(f, n, cx); }
    t->cx[n] = (u8)cx; __atomic_store_n(&t->f[n], f, __ATOMIC_SEQ_CST); ulk(&t->l);
    if (o->i && o->i->locks) locks_drop_posix(o->i, cur->p->pid);
    file_put(o); return n;
}
void locks_drop_posix(struct inode *i, int pid);
long fd_close(int fd) {
    struct fdt *t = cur->fd;
    lk(&t->l); struct file *f = fd >= 0 && fd < t->cap ? t->f[fd] : 0; if (f) __atomic_store_n(&t->f[fd], 0, __ATOMIC_SEQ_CST); ulk(&t->l);
    if (!f) return -EBADF;
    if (f->i && f->i->locks) locks_drop_posix(f->i, cur->p->pid);
    file_put(f);
    return 0;
}
struct fdt *fdt_clone(struct fdt *o) {
    struct fdt *t = kzalloc(sizeof *t); t->ref = 1; void *f3 = 0; u8 *c3 = 0;
    for (;;) { int n = o->cap; f3 = kzalloc((u64)n * 8 + 8); c3 = kmalloc((u64)n + 1); lk(&o->l); if (n == o->cap) break; ulk(&o->l); kfree(f3); kfree(c3); }
    t->cap = o->cap; { struct file **f2 = f3; t->old = f2; t->f = f2 + 1; t->cx = c3; memcpy(t->f, o->f, (u64)o->cap * 8); memcpy(t->cx, o->cx, (u64)o->cap); }
    for (int i = 0; i < t->cap; i++) if (t->f[i]) file_get(t->f[i]);
    ulk(&o->l); return t;
}
void fdt_put(struct fdt *t) { if (--t->ref) return; for (int i = 0; i < t->cap; i++) if (t->f[i]) { struct file *f = t->f[i]; t->f[i] = 0; if (f->i && f->i->locks && cur->p) locks_drop_posix(f->i, cur->p->pid); file_put(f); } for (void **o = t->old, **n; o; o = n) { n = *o; kfree(o); } kfree(t->cx); kfree(t); }
void fdt_cloexec(struct fdt *t) { for (int i = 0; i < t->cap; i++) if (t->f[i] && t->cx[i]) { struct file *f = t->f[i]; t->f[i] = 0; file_put(f); } }

static struct task *flusht; void vfs_flush_soon(void) { for (struct sb *s = g_sbs; s; s = s->next) if (s->fl) wq_wake(&s->fq, 1); if (flusht && flusht->state == T_SLEEP) sched_wake(flusht); }
static void flusher(void *a) { (void)a; for (int n = 1;; n++) { sleep_on(0, now_ns() + 4000000000ull); sb_writeback(&g_bsb, n % 8 == 0); for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p->threads && p->threads->mm) mm_tidy(p->threads->mm); } }
void vfs_init(void) {
    u64 n = 1; while (n < g_npages / 2) n <<= 1;
    if (n > 1 << 19) n = 1 << 19;
    int o = 0; while ((PG_SZ << o) < n * 8) o++;
    ph = pg_va(alloc_pages(o, A_ZERO)); phmask = n - 1;
    flusht = task_new_kernel(flusher, 0, "flush");
}

// ---- tmpfs
struct tent { struct tent *next; struct inode *i; u64 pos; char name[]; };
struct tdir { struct tent *head, *tail; u64 next; struct inode *up; };
static const struct iops tmp_dir, tmp_reg, tmp_lnk;
static struct inode *tmp_inode(struct sb *s, u32 mode, u64 rdev) {
    struct inode *i = inode_new(s, mode, S_ISDIR(mode) ? &tmp_dir : S_ISLNK(mode) ? &tmp_lnk : &tmp_reg, S_ISDIR(mode) ? &dir_fops : &reg_fops);
    i->rdev = rdev;
    if (S_ISDIR(mode)) { struct tdir *t = kzalloc(sizeof *t); t->next = 3; i->priv = t; i->nlink = 2; }
    return i;
}
static struct tent *tfind(struct inode *d, const char *n) { for (struct tent *e = ((struct tdir *)d->priv)->head; e; e = e->next) if (!strcmp(e->name, n)) return e; return 0; }
static void tput(struct inode *d, const char *n, struct inode *i) {
    struct tdir *t = d->priv; struct tent *e = kmalloc(sizeof *e + strlen(n) + 1);
    strcpy(e->name, n); e->i = i; e->next = 0; e->pos = t->next++;
    if (t->tail) t->tail->next = e; else t->head = e;
    t->tail = e; now_ts(&d->mt); d->ct = d->mt; d->size += 32;
}
static void tcut(struct inode *d, struct tent *x) {
    struct tdir *t = d->priv; struct tent **q = &t->head, *last = 0;
    while (*q != x) { last = *q; q = &(*q)->next; }
    *q = x->next; if (t->tail == x) t->tail = last;
    kfree(x); now_ts(&d->mt); d->ct = d->mt; d->size -= 32;
}
static long t_lookup(struct inode *d, const char *n, struct inode **o) { struct tent *e = tfind(d, n); if (!e) return -ENOENT; inode_get(e->i); *o = e->i; return 0; }
static long t_create(struct inode *d, const char *n, u32 mode, u64 rdev, const char *l, struct inode **o) {
    if (n && tfind(d, n)) return -EEXIST;
    if (d->dead) return -ENOENT;
    struct inode *i = tmp_inode(d->sb, mode, rdev);
    if (d->mode & 02000) { i->gid = d->gid; if (S_ISDIR(mode)) i->mode |= 02000; }
    if (l) { i->priv = kstrdup(l); i->size = strlen(l); }
    if (!n) { i->nlink = 0; *o = i; return 0; }
    if (S_ISDIR(mode)) d->nlink++;
    tput(d, n, i); inode_get(i); *o = i;
    return 0;
}
static long t_link(struct inode *d, const char *n, struct inode *i) { if (tfind(d, n)) return -EEXIST; inode_get(i); i->nlink++; tput(d, n, i); return 0; }
static long t_unlink(struct inode *d, const char *n, struct inode *i) {
    struct tent *e = tfind(d, n); if (!e) return -ENOENT;
    if (S_ISDIR(i->mode)) { if (((struct tdir *)i->priv)->head) return -ENOTEMPTY; i->nlink = 0; i->dead = 1; d->nlink--; } else i->nlink--;
    tcut(d, e); inode_put(i);
    return 0;
}
static long t_rename(struct inode *od, const char *on, struct inode *nd, const char *nn, struct inode *i, struct inode *v) {
    struct tent *e = tfind(od, on); if (!e) return -ENOENT;
    if (v) { long r = t_unlink(nd, nn, v); if (r) return r; }
    tput(nd, nn, i); tcut(od, tfind(od, on));
    if (S_ISDIR(i->mode) && od != nd) { od->nlink--; nd->nlink++; }
    return 0;
}
static long t_readlink(struct inode *i, char *b, u64 n) { u64 l = MIN(strlen(i->priv), n); memcpy(b, i->priv, l); return (long)l; }
static long t_readdir(struct file *f, struct dirctx *c) {
    struct tdir *t = f->i->priv;
    if (f->pos == 0) { if (!dir_emit(c, ".", 1, f->i->ino, 1, S_IFDIR)) return 0; f->pos = 1; }
    if (f->pos == 1) { if (!dir_emit(c, "..", 2, f->i->ino, 2, S_IFDIR)) return 0; f->pos = 2; }
    for (struct tent *e = t->head; e; e = e->next) if (e->pos >= f->pos) { if (!dir_emit(c, e->name, (int)strlen(e->name), e->i->ino, e->pos + 1, e->i->mode)) return 0; f->pos = e->pos + 1; }
    return 0;
}
static long t_fill(struct inode *i, u64 x, void *p) { struct page *g = va_pg(p); (void)i; (void)x; zero_page(p); pin(g); return 0; }
static long t_trunc(struct inode *i, u64 n) {
    if (n < i->size) { cache_drop(i, PG_UP(n) >> 12); if (n & 4095) { struct page *p = cache_peek(i, n >> 12); if (p) { memset((char *)pg_va(p) + (n & 4095), 0, PG_SZ - (n & 4095)); pg_put(p); } } }
    i->size = n; return 0;
}
static void t_evict(struct inode *i) {
    if (S_ISDIR(i->mode)) {
        struct tdir *t = i->priv;
        while (t->head) {                   // a folder in a folder in a folder goes flat, there's only so much stack
            struct tent *e = t->head; t->head = e->next; struct tdir *k = S_ISDIR(e->i->mode) && e->i->ref == 1 ? e->i->priv : 0;
            if (k && k->head) { k->tail->next = t->head; t->head = k->head; k->head = k->tail = 0; }
            inode_put(e->i); kfree(e);
        }
        kfree(t);
    }
    else if (S_ISLNK(i->mode)) kfree(i->priv);
}
static const struct iops tmp_dir = { .lookup = t_lookup, .create = t_create, .link = t_link, .unlink = t_unlink, .rename = t_rename, .readdir = t_readdir, .evict = t_evict };
static const struct iops tmp_reg = { .fill = t_fill, .trunc = t_trunc };
static const struct iops tmp_lnk = { .readlink = t_readlink, .evict = t_evict };
static long t_statfs(struct sb *s, u64 o[16]) { (void)s; o[0] = 0x01021994; o[1] = 4096; o[2] = g_total_pages / 2; o[3] = o[4] = MIN(g_free_pages + g_cache_pages - g_pin_pages, o[2] - MIN(o[2], g_pin_pages)); o[5] = 1000000; o[6] = 900000; o[8] = 255; o[9] = 4096; return 0; }
struct sb *tmpfs_new(u32 mode) {
    struct sb *s = kzalloc(sizeof *s);
    s->type = "tmpfs"; strcpy(s->src, "tmpfs"); s->statfs = t_statfs;
    s->root = d_attach(0, "", tmp_inode(s, S_IFDIR | mode, 0)); s->root->sb = s; s->root->hash = 1;
    s->root->i->uid = s->root->i->gid = 0;
    return s;
}
struct inode *tmpfs_file(const char *n, u64 size) {
    static struct sb anon = { .type = "anon", .dev = 5 }; (void)n;
    struct inode *i = tmp_inode(&anon, S_IFREG | 0777, 0);
    if (i) { i->size = size; i->nlink = 0; }
    return i;
}
// A renamed directory brings its cached children along.
void d_reparent(struct dentry *k, struct dentry *np) {
    D_MOVE();
    struct dentry *op = k->parent; int live = k->hash != 0;
    if (live) d_unhash(k);
    k->parent = np; d_get(np); k->sib = np->kids; k->sibp = 0; if (np->kids) np->kids->sibp = k; np->kids = k;
    if (live) { k->hash = dhash(np, k->name) | 1; k->hnext = dh[k->hash & 8191]; dh[k->hash & 8191] = k; }
    d_put(op);
    D_MOVE();
}
