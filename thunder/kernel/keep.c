// How the USB edition remembers. The system stays the packed image it came as. Whatever changes is written one behind the other into a long log on the
// rest of the stick, because cheap sticks are quick at that and terrible at everything else.
// The log is cut into pieces of 1 MB. In them are notes: a block that says what comes next, and then that. A map in memory knows where the newest version
// of every block is. It gets written down now and then too, with a mark of how far the log was, so starting doesn't mean reading all of it.
// Lights out? Take the last mark, read on from there for as long as the notes make sense, and it's the moment before.
#include "k.h"
#include "block.h"
#include "keep.h"
#define SEG 256u                                                    // blocks in a piece
#define PER 1024u                                                   // map entries in a block
#define NOTE 0x45544F4Eu
#define MOST 500u
#define UN 1024u                                                    // 4 MB, then it has to be saved
enum { GONE = 1 };                                                  // in the map: 0 never written, 1 nothing but zeros, otherwise where it is
enum { DATA = 0, ZERO = 1u << 30, MAPB = 2u << 30, KIND = 3u << 30 };
struct sup { char magic[8]; u32 ver, sum; u64 id, base; u32 nblk, ck[2], ckn, seg0, nseg, at[2], n[2], nmap, cap, ok; };       // ok: 1 the system in there is all set up, 2 home is too
struct mark { char magic[8]; u32 sum, epoch; u64 id, seq, gen; u32 seg, off, next, used; };          // then the map's own map, and how much of each piece is still good
struct note { u32 magic, sum, epoch, id; u64 seq, safe; u32 next; u16 n, nd; struct { u32 v, x; } e[]; };       // x: a checksum, or how many zeros
struct keep {
    u32 sys; struct bdev *d, *base, *dev[2]; struct slock lk; struct sup s;
    u32 **map, *mloc; u8 *mdirt; u16 *live, *rd; u8 *st; u32 nfree, ndirt; struct waitq rq;      // st: 1 can't be written to yet. rd: how many are reading from it right now
    u8 *buf, *old, *area; struct note *r; u16 ent[SEG]; u32 seg, rec, next, n, nd, have, hand;      // buf: the piece being written, from block "have" on
    u64 seq, safe, gen, last, moved; u32 epoch, used, since;             // epoch: a new number for every start, so notes from before can't pass for new ones
    int which, bad, quiet, news; struct task *t;
    struct page *un[UN]; u32 unat[UN], nun, pool, blinks, redo;      // what the stick may still only have in its head, in case that gets pulled out
};
static u32 sum(const void *pg) { const u64 *p = pg; u64 a = 0x9E3779B97F4A7C15ull; for (int i = 0; i < 512; i++) a = (a ^ p[i]) * 0x9FB21C651E98DF25ull, a ^= a >> 29; return (u32)(a ^ a >> 32); }
static u32 seal(void *pg, u32 *at) { *at = 0; return *at = sum(pg); }
static int sealed(void *pg, u32 *at) { u32 was = *at; *at = 0; int ok = sum(pg) == was; *at = was; return ok; }
static int blank(const u64 *p) { if (p[0] | p[200] | p[511]) return 0; for (int i = 0; i < 512; i += 8) if (p[i] | p[i + 1] | p[i + 2] | p[i + 3] | p[i + 4] | p[i + 5] | p[i + 6] | p[i + 7]) return 0; return 1; }
static u32 piece(struct keep *k, u32 loc) { return (loc - k->s.seg0) / SEG; }
static long io(struct bdev *d, u32 at, void *p, u32 n, int wr) { struct bunch g = { .b = d, .how = wr }; for (u32 i = 0; i < n; i++) bunch_add(&g, at + i, (u8 *)p + i * 4096ull); return bunch_end(&g); }
// While starting, one bad moment of the stick mustn't look like the end of the log. An error that stays is a block that was only half written, and that is the end.
static long sure(struct bdev *d, u32 at, void *p, u32 n) { long e = 0; for (int go = 0; go < 5; go++) { if (!(e = io(d, at, p, n, 0)) || d->gone) break; sleep_for(50000000ull << go); } return e; }

// ---- the map
static u32 *mapb(struct keep *k, u32 i) {
    if (k->map[i]) return k->map[i];
    struct page *p; while (!(p = alloc_pages(0, A_ZERO))) sleep_for(10000000);
    if (k->mloc[i] && io(k->d, k->mloc[i], pg_va(p), 1, 0)) { free_pages(p, 0); return 0; }
    return k->map[i] = pg_va(p);
}
static void moves(struct keep *k, u32 was, u32 now) { if (was > GONE) k->live[piece(k, was)]--; if (now > GONE) k->live[piece(k, now)]++; }
static void mark_map(struct keep *k, u32 i) { if (!k->mdirt[i]) { k->mdirt[i] = 1; k->ndirt++; } }
static long set(struct keep *k, u32 v, u32 loc) {
    u32 *m = mapb(k, v / PER); if (!m) return -EIO;
    u32 o = m[v % PER]; if (o == loc) return 0;
    moves(k, o, loc); k->used += (u32)(loc > GONE) - (u32)(o > GONE); m[v % PER] = loc; mark_map(k, v / PER); return 0;
}

// ---- the log
static u32 blinks(struct keep *k) { return k->d->whole->blinks; }
// Everything up to here is really there, not just on its way. If the stick was without power in between, it gets all of it once more.
static long land(struct keep *k) {
    long e = 0;
    for (int go = 0; go < 6 && !k->d->gone; go++) {
        if (go || k->blinks != blinks(k)) { k->blinks = blinks(k); k->redo++; struct bunch g = { .b = k->d, .how = 1 }; for (u32 i = 0; i < k->nun; i++) bunch_add(&g, k->unat[i], pg_va(k->un[i])); if ((e = bunch_end(&g))) continue; }
        if (!(e = bd_barrier(k->d)) && k->blinks == blinks(k)) { k->safe = k->seq; k->nun = 0; return 0; }
    }
    return e ? e : -EIO;
}
static int shaky(struct keep *k) { return k->nun && k->blinks != blinks(k); }        // reading it now could bring back something old
static long hold(struct keep *k, u32 at, u8 *p, u32 n) { for (u32 i = 0; i < n; i++) { copy_page(pg_va(k->un[k->nun]), p + i * 4096ull); k->unat[k->nun++] = at + i; } return io(k->d, at, p, n, 1); }
static long hold_room(struct keep *k, u32 n) {
    long e; if (k->nun + n > UN && (e = land(k))) return e;
    while (k->pool < k->nun + n) { struct page *p = alloc_pages(0, 0); if (p) k->un[k->pool++] = p; else if (!k->nun) sleep_for(10000000); else if ((e = land(k))) return e; }
    return 0;
}
static long nail(struct keep *k, u32 at, void *p, u32 n) {          // something that has its own place, and has to be there before anything else happens
    long e = 0; for (int go = 0; go < 6 && !k->d->gone; go++) { u32 was = blinks(k); if (!(e = io(k->d, at, p, n, 1)) && !(e = bd_barrier(k->d)) && was == blinks(k)) return 0; }
    return e ? e : -EIO;
}
static long turn(struct keep *k) {                                  // this piece is full, on to the next
    k->seg = k->next; k->rec = k->have = 0;
    for (int late = 1; late; ) {
        late = 0; for (u32 i = 0; i < k->s.nseg; i++) { if (++k->hand >= k->s.nseg) k->hand = 0; if (k->st[k->hand]) continue; if (k->rd[k->hand]) { late = 1; continue; } k->next = k->hand; k->st[k->hand] = 1; k->nfree--; return 0; }
        if (late) sleep_hard(&k->rq);
    }
    kprintf("[keep] the log ran into its own tail\n"); return -ENOSPC;
}
static long note_out(struct keep *k) {                              // what's been collected goes to the stick
    if (!k->n) return 0;
    long e = hold_room(k, 1 + k->nd); if (e) goto no;
    struct note *r = k->r; r->magic = NOTE; r->id = (u32)k->s.id; r->epoch = k->epoch; r->seq = ++k->seq; r->safe = k->safe; r->next = k->next; r->n = (u16)k->n; r->nd = (u16)k->nd; seal(r, &r->sum);
    e = hold(k, k->s.seg0 + k->seg * SEG + k->rec, (void *)r, 1 + k->nd);
    k->rec += 1 + k->nd; k->since += 1 + k->nd; k->n = k->nd = 0; if (!e && k->rec > SEG - 2) e = turn(k);
    k->r = (void *)(k->buf + k->rec * 4096);
no: if (e) { if (!k->bad) kprintf("[keep] the stick won't take it (%d)\n", (int)e); k->bad = 1; } else zero_page(k->r);
    return e;
}
static long put(struct keep *k, u32 v, const void *p, u32 *loc) {   // one block, with what it is
    long e; if ((k->n == MOST || k->rec + 1 + k->nd >= SEG) && (e = note_out(k))) return e;
    u32 at = k->rec + 1 + k->nd++; copy_page(k->buf + at * 4096, p); k->ent[at] = (u16)k->n; k->r->e[k->n].v = v; k->r->e[k->n++].x = sum(k->buf + at * 4096); *loc = k->s.seg0 + k->seg * SEG + at; return 0;
}
static long zeros(struct keep *k, u32 v, u32 n) {                   // nothing in there. That fits in a line
    long e; if (k->n && (k->r->e[k->n - 1].v & KIND) == ZERO && (k->r->e[k->n - 1].v & ~KIND) + k->r->e[k->n - 1].x == v) k->r->e[k->n - 1].x += n;
    else { if (k->n == MOST && (e = note_out(k))) return e; k->r->e[k->n].v = v | ZERO; k->r->e[k->n++].x = n; }
    for (; n; n--, v++) if ((e = set(k, v, GONE))) return e;
    return 0;
}
static long firm(struct keep *k) { long e = note_out(k); if (e || k->safe == k->seq) return e; if ((e = land(k)) && !k->bad) { kprintf("[keep] the stick can't save any more (%d)\n", (int)e); k->bad = 1; } return e; }
// Write down where everything is. Only after that may pieces nobody needs be used again: before, the way back leads through them.
static long mark(struct keep *k) {
    long e = note_out(k); u32 loc;
    for (u32 i = 0; i < k->s.nmap && k->ndirt && !e; i++) if (k->mdirt[i]) { if ((e = put(k, i | MAPB, k->map[i], &loc))) break; moves(k, k->mloc[i], loc); k->mloc[i] = loc; k->mdirt[i] = 0; k->ndirt--; }
    if (!e) e = firm(k); if (e) return e;
    u32 z = k->s.ckn; u8 *b = k->area; memset(b, 0, z * 4096ull);
    struct mark *m = (void *)b; memcpy(m->magic, "THUNMARK", 8); m->id = k->s.id; m->epoch = k->epoch; m->seq = k->seq; m->gen = ++k->gen; m->seg = k->seg; m->off = k->rec; m->next = k->next; m->used = k->used;
    memcpy(b + 4096, k->mloc, k->s.nmap * 4ull); memcpy(b + 4096 + k->s.nmap * 4ull, k->live, k->s.nseg * 2ull);
    u32 all = 0; for (u32 i = 1; i < z; i++) all = (all << 5 | all >> 27) ^ sum(b + i * 4096); m[1].sum = all; seal(b, &m->sum);
    if ((e = nail(k, k->s.ck[k->which], b, z))) { k->bad = 1; return e; }
    k->which ^= 1; k->since = 0; k->nfree = 0; k->last = now_ns();
    for (u32 i = 0; i < k->s.nseg; i++) if (k->st[i] < 2) { k->st[i] = k->live[i] || i == k->seg || i == k->next; k->nfree += !k->st[i]; }
    return 0;
}
// Pieces that are mostly out of date: what's still good in them moves to the front, and after the next mark they're empty.
static long clean(struct keep *k, u32 n) {                          // n: not if more than that is still good
    u32 best = ~0u; for (u32 i = 0; i < k->s.nseg; i++) if (k->st[i] == 1 && i != k->seg && i != k->next && k->live[i] && k->live[i] < n) { n = k->live[i]; best = i; }
    if (best == ~0u) return 0;
    u32 b0 = k->s.seg0 + best * SEG; long e; do e = io(k->d, b0, k->old, SEG, 0); while (!e && shaky(k) && !(e = land(k))); if (e) return e;
    for (u32 at = 0; at < SEG - 1 && k->live[best];) {
        struct note *r = (void *)(k->old + at * 4096); if (r->magic != NOTE || r->id != (u32)k->s.id || r->n > MOST || at + 1 + r->nd > SEG || !sealed(r, &r->sum)) break;
        for (u32 i = 0, d = at + 1; i < r->n; i++) {
            u32 v = r->e[i].v & ~KIND, kind = r->e[i].v & KIND, loc; if (kind == ZERO) continue;
            u32 was = b0 + d; void *p = k->old + d++ * 4096;
            if (kind == MAPB) { if (v < k->s.nmap && k->mloc[v] == was) { if (!mapb(k, v)) return -EIO; mark_map(k, v); moves(k, was, 0); k->mloc[v] = 0; } continue; }
            u32 *m = v / PER < k->s.nmap ? mapb(k, v / PER) : 0; if (!m) return -EIO; if (m[v % PER] != was) continue;
            if (sum(p) != r->e[i].x) kprintf("[keep] block %u isn't what it was, the stick may be wearing out\n", v);
            if ((e = put(k, v, p, &loc)) || (e = set(k, v, loc))) return e; k->moved++;
        }
        at += 1 + r->nd;
    }
    if (k->live[best]) { kprintf("[keep] piece %u makes no sense, leaving it alone\n", best); k->st[best] = 2; }
    return (long)(SEG - n);
}
static u32 spare(struct keep *k) { return k->s.nmap / (SEG - 1) + 12; }         // enough to write the whole map down, and then some
static long room(struct keep *k) {
    if (k->bad) return -EIO; long e;
    if (k->since > 32768 && (e = mark(k))) return e;
    for (int go = 0; k->nfree < spare(k) && go < 64; go++) {
        u32 empty = 0; for (u32 i = 0; i < k->s.nseg; i++) empty += k->st[i] == 1 && !k->live[i] && i != k->seg && i != k->next;
        for (long got; empty < spare(k) && k->nfree > spare(k) / 2; empty++) { if ((got = clean(k, SEG)) < 0) return got; if (!got) break; }
        if ((e = mark(k))) return e;
    }
    return 0;
}

// ---- as a disk
long keep_rw(struct bdev *b, u64 blk, void **va, int n, int wr) {
    struct keep *k = b->keep; u32 v = k->s.at[b->knum] + (u32)blk, sys = b->knum ? 0 : k->sys, loc; long e = 0; slock(&k->lk); k->quiet = 0;
    if (wr) {
        for (int i = 0; i < n && !e; i++, v++) {
            if (!(i & 31) && (e = room(k))) break;
            if (blank(va[i])) { u32 *m = mapb(k, v / PER); if (!m) e = -EIO; else if (m[v % PER] != GONE && (m[v % PER] || v < sys)) e = zeros(k, v, 1); continue; }
            u32 *m = mapb(k, v / PER), o = m ? m[v % PER] : 0; if (!m) { e = -EIO; break; }
            if (o > GONE && piece(k, o) == k->seg && (o - k->s.seg0) % SEG > k->rec) { u32 at = (o - k->s.seg0) % SEG; copy_page(k->buf + at * 4096, va[i]); k->r->e[k->ent[at]].x = sum(k->buf + at * 4096); continue; }       // hasn't left yet, so it can still be changed
            if (!(e = put(k, v, va[i], &loc))) e = set(k, v, loc);
        }
        sunlock(&k->lk); return e;
    }
    // Find out where it all is, and let go. Nobody writes to those pieces as long as we're reading from them
    for (;;) {
        u32 at[128], r0 = k->redo; int c = MIN(n, 128), m; long e2; for (int i = 0; i < c; i++) at[i] = GONE;
        for (int i = 0; i < c; i++, v++) {
            u32 *t = mapb(k, v / PER); if (!t) { e = -EIO; break; } loc = t[v % PER];
            if (loc == GONE || (!loc && v >= sys)) zero_page(va[i]);
            else if (loc && piece(k, loc) == k->seg && (loc - k->s.seg0) % SEG >= k->have) copy_page(va[i], k->buf + (loc - k->s.seg0) % SEG * 4096);
            else { at[i] = loc; if (loc) k->rd[piece(k, loc)]++; }
        }
        sunlock(&k->lk); struct bunch g = { .b = k->d }; for (int i = 0; i < c; i++) if (at[i] > GONE) bunch_add(&g, at[i], va[i]);
        for (int i = 0; i < c && !e; i = m) { m = i; while (m < c && !at[m]) m++; if (m > i) e = bd_rw(k->base, blk + (u64)i, va + i, m - i, 0); else m++; }
        e2 = bunch_end(&g); if (!e) e = e2; for (int i = 0; i < c; i++) if (at[i] > GONE) k->rd[piece(k, at[i])]--; if (k->rq.head) wq_wake(&k->rq, 1);
        if (!e && (r0 != k->redo || shaky(k))) { slock(&k->lk); if (shaky(k)) e = k->bad ? -EIO : land(k); if (e) { sunlock(&k->lk); return e; } v -= (u32)c; continue; }        // it lost its memory just now, so look again
        blk += (u64)c; va += c; n -= c; if (n <= 0 || e) return e; slock(&k->lk);
    }
}
long keep_barrier(struct bdev *b) { struct keep *k = b->keep; slock(&k->lk); long e = k->bad ? -EIO : firm(k); sunlock(&k->lk); return e; }
void keep_drop(struct bdev *b, u64 blk, u64 n) {                    // nobody needs these any more
    struct keep *k = b->keep; u32 v = k->s.at[b->knum] + (u32)blk, sys = b->knum ? 0 : k->sys; slock(&k->lk);
    for (; n && !k->bad; n--, v++) { u32 *m = mapb(k, v / PER); if (!m) break; if (m[v % PER] != GONE && (m[v % PER] || v < sys) && (room(k) || zeros(k, v, 1))) break; }
    sunlock(&k->lk);
}
u64 keep_left(struct bdev *b) { struct keep *k = b->keep; return k->used < k->s.cap ? k->s.cap - k->used : 0; }
static void helper(void *a) {                                       // tidies up while nobody is looking
    struct keep *k = a;
    for (;;) {
        sleep_for(2000000000ull); slock(&k->lk); int idle = k->quiet++ > 1;
        if (!k->bad && idle) {
            if (k->since > 256 && now_ns() - k->last > 20000000000ull) mark(k);
            else if (k->nfree < k->s.nseg / 8 && k->nfree > spare(k) && clean(k, SEG / 2) > 0) { k->quiet = 2; if (k->since > 4096) mark(k); }
        }
        sunlock(&k->lk);
    }
}

// ---- starting
static struct keep *the;
static struct keep *fresh(struct bdev *d, struct bdev *base, struct sup *s) {
    struct keep *k = kzalloc(sizeof *k); if (!k) return 0; k->d = d; k->base = base; k->sys = (u32)(base->nsec / 8); k->blinks = d->whole->blinks; k->s = *s; int o = 0; while (1u << o < s->ckn) o++; struct page *a = alloc_pages(8, 0), *b = alloc_pages(8, 0), *c = alloc_pages(o, 0);
    k->map = kzalloc(s->nmap * 8ull); k->mloc = kzalloc(s->nmap * 4ull); k->mdirt = kzalloc(s->nmap); k->live = kzalloc(s->nseg * 2ull); k->rd = kzalloc(s->nseg * 2ull); k->st = kzalloc(s->nseg);
    if (!a || !b || !c || !k->map || !k->mloc || !k->mdirt || !k->live || !k->rd || !k->st) return 0;       // it's early, there's always enough
    k->buf = pg_va(a); k->old = pg_va(b); k->area = pg_va(c); return k;
}
static void away(struct keep *k) { for (u32 i = 0; i < k->pool; i++) free_pages(k->un[i], 0); int o = 0; while (1u << o < k->s.ckn) o++; for (u32 i = 0; i < k->s.nmap; i++) if (k->map[i]) free_pages(va_pg(k->map[i]), 0); free_pages(va_pg(k->buf), 8); free_pages(va_pg(k->old), 8); free_pages(va_pg(k->area), o); kfree(k->map); kfree(k->mloc); kfree(k->mdirt); kfree(k->live); kfree(k->rd); kfree(k->st); kfree(k); }
static u64 who(struct bdev *base) { u8 *b = pg_va(alloc_pages(0, 0)); void *v = b; u64 id = base->nsec; for (int i = 0; i < 2; i++) { long e = 1; for (int go = 0; go < 5 && e; go++) { if (go) sleep_for(50000000ull << go); e = bd_rw(base, (u64)i, &v, 1, 0); } if (e) { id = 0; break; } id = (id << 7 | id >> 57) * 0x9FB21C651E98DF25ull ^ sum(b); } free_pages(va_pg(b), 0); return id; }
static long say(struct keep *k) { struct page *p = alloc_pages(0, A_ZERO); if (!p) return -ENOMEM; struct sup *s = pg_va(p); *s = k->s; seal(s, &s->sum); k->s.sum = s->sum; long e = 0; for (u32 i = 0; i < 2 && !e; i++) e = nail(k, i, s, 1); free_pages(p, 0); return e; }
static int there(struct bdev *d, struct sup *s) {                   // is this one of ours?
    struct page *p = alloc_pages(0, 0); if (!p) return 0; struct sup *t = pg_va(p); int ok = 0;
    for (u32 i = 0; i < 2 && !ok; i++) if (!sure(d, i, t, 1) && !memcmp(t->magic, "THUNKEEP", 8) && t->ver == 1 && sealed(t, &t->sum) && t->nblk <= d->nsec / 8) { *s = *t; ok = 1; }
    free_pages(p, 0); return ok;
}
long keep_make(struct bdev *d, struct bdev *base) {
    struct sup s = { .ver = 1, .nblk = (u32)MIN(d->nsec / 8, 1ull << 29) }; memcpy(s.magic, "THUNKEEP", 8); for (int i = 0; i < 2; i++) s.id = s.id << 32 | krand();
    s.base = who(base); u32 sys = (u32)(base->nsec / 8); if (s.nblk < 1 << 13 || !s.base) return -ENOSPC;
    u32 guess = s.nblk / 10 * 9; s.at[0] = 0; s.n[0] = MAX(MIN(guess, 1u << 24), sys); s.at[1] = (s.n[0] + PER - 1) / PER * PER; s.n[1] = guess; s.nmap = (s.at[1] + s.n[1] + PER - 1) / PER;
    s.ckn = 1 + (s.nmap * 4 + s.nblk / SEG * 2 + 4095) / 4096; s.ck[0] = 16; s.ck[1] = 16 + s.ckn; s.seg0 = (s.ck[1] + s.ckn + 1023) & ~1023u; s.nseg = (s.nblk - s.seg0) / SEG;
    struct keep *k = fresh(d, base, &s); if (!k) return -ENOMEM; k->s.cap = (s.nseg - spare(k) - 4) * (SEG - 4) / 10 * 9;
    k->epoch = krand() | 1; k->seg = 0; k->next = k->hand = 1; k->r = (void *)k->buf; zero_page(k->r); struct page *z = alloc_pages(0, A_ZERO); long e = z ? io(d, 0, pg_va(z), 1, 1) : -ENOMEM; if (!e) e = io(d, 1, pg_va(z), 1, 1);
    for (u32 i = 0; i < 2 && !e; i++) e = io(d, k->s.ck[i], pg_va(z), 1, 1);
    if (!e) e = mark(k); if (!e) e = say(k); if (z) free_pages(z, 0);      // the name goes on last. Until then it's nothing
    away(k); return e;
}
static int good(struct keep *k, struct note *r, u64 seq) { return r->magic == NOTE && r->id == (u32)k->s.id && r->epoch == k->epoch && r->seq == seq && r->n <= MOST && r->nd < SEG && r->next < k->s.nseg && sealed(r, &r->sum); }
static long load(struct keep *k) {                                  // the newer of the two marks that's in one piece
    u32 z = k->s.ckn; u8 *b = k->area; struct mark best = { 0 };
    for (int go = 0; go < 3; go++) {
        int i = go < 2 ? go : !k->which; if (go == 2 && !best.gen) return -EINVAL;
        if (sure(k->d, k->s.ck[i], b, z)) { if (k->d->gone) return -EIO; continue; }
        struct mark *m = (void *)b; u32 all = 0, was = m[1].sum; if (memcmp(m->magic, "THUNMARK", 8) || m->id != k->s.id || !sealed(b, &m->sum)) continue;
        for (u32 j = 1; j < z; j++) all = (all << 5 | all >> 27) ^ sum(b + j * 4096);
        if (all != was || (go < 2 && m->gen < best.gen)) continue;
        best = *m; k->which = !i; if (go < 2) continue;
        memcpy(k->mloc, b + 4096, k->s.nmap * 4ull); memcpy(k->live, b + 4096 + k->s.nmap * 4ull, k->s.nseg * 2ull);
        k->epoch = m->epoch; k->gen = m->gen; k->seq = k->safe = m->seq; k->seg = m->seg; k->rec = m->off; k->next = m->next; k->used = m->used;
        for (u32 j = 0; j < k->s.nseg; j++) k->st[j] = k->live[j] != 0; k->st[k->seg] = k->st[k->next] = 1; return 0;
    }
    return -EIO;
}
static long follow(struct keep *k) {                                // from the mark to the end of the log. How many notes that were
    u32 seg = k->seg, off = k->rec, next = k->next, n = 0; u64 safe = k->safe, seq = k->seq; struct note *r = (void *)k->old; long e = 0;
    for (;; n++) {                                                  // how far do they make sense, and how far does the stick say it's sure
        if (off > SEG - 2) { seg = next; off = 0; }
        if (sure(k->d, k->s.seg0 + seg * SEG + off, r, 1) || !good(k, r, seq + 1) || off + 1 + r->nd > SEG) break;
        seq++; if (r->safe > safe) safe = r->safe; off += 1 + r->nd; next = r->next;
    }
    for (u32 i = 0; i < n; i++) {
        if (k->rec > SEG - 2) { k->seg = k->next; k->rec = 0; k->st[k->seg] = 1; }
        u32 b0 = k->s.seg0 + k->seg * SEG; if (sure(k->d, b0 + k->rec, r, 1) || !good(k, r, k->seq + 1)) break;
        if (r->seq > safe) {                                        // maybe only half of this one made it
            if (sure(k->d, b0 + k->rec + 1, k->old + 4096, r->nd)) break; u32 d = 1, bad = 0;
            for (u32 j = 0; j < r->n; j++) if ((r->e[j].v & KIND) != ZERO && sum(k->old + d++ * 4096) != r->e[j].x) bad = 1;
            if (bad) break;
        }
        u32 d = b0 + k->rec + 1;
        for (u32 j = 0; j < r->n && !e; j++) {
            u32 v = r->e[j].v & ~KIND, kind = r->e[j].v & KIND;
            if (kind == MAPB) { if (v < k->s.nmap) { if (k->map[v]) { mark_map(k, v); } moves(k, k->mloc[v], d); k->mloc[v] = d; } d++; }
            else if (kind == ZERO) { for (u32 x = r->e[j].x; x && !e; x--, v++) e = v / PER < k->s.nmap ? set(k, v, GONE) : -EIO; }
            else { e = v / PER < k->s.nmap ? set(k, v, d) : -EIO; d++; }
        }
        if (e) return e;
        k->seq++; k->rec += 1 + r->nd; k->next = r->next; k->st[k->next] = 1;
    }
    if (k->rec > SEG - 2) { k->seg = k->next; k->rec = 0; }
    return k->d->gone ? -EIO : (long)n;
}
static long wipe(struct keep *k, int which) {                       // as if nobody had ever written to this one
    u32 a = k->s.at[which] / PER; for (u32 i = a; i < a + (k->s.n[which] + PER - 1) / PER; i++) { if (!k->mloc[i] && !k->map[i]) continue; u32 *m = mapb(k, i); if (!m) return -EIO; for (u32 j = 0; j < PER; j++) if (m[j]) { moves(k, m[j], 0); k->used -= m[j] > GONE; m[j] = 0; } mark_map(k, i); }
    return 0;
}
struct bdev *keep_open(struct bdev *d, struct bdev *base, int *news) {       // news: 1 there was a power cut, 2 the system starts from nothing, 4 home does
    struct sup s; if (the) return ERR_PTR(-EBUSY); if (!there(d, &s)) return ERR_PTR(-ENOENT);
    struct keep *k = fresh(d, base, &s); long e; *news = 0; if (!k) return ERR_PTR(-ENOMEM);
    if ((e = load(k))) { kprintf("[keep] %s: neither of the two marks is any good\n", d->name); away(k); return ERR_PTR(e); }
    long n = follow(k); if (n < 0) { away(k); return ERR_PTR(n); } if (n) *news |= 1;
    for (u32 i = 0; i < k->s.nseg; i++) k->nfree += !k->st[i];
    k->hand = k->seg; if (k->next == k->seg && (e = turn(k))) return ERR_PTR(e);         // it stopped right at the start of a piece, and nobody had said what comes after it
    k->have = k->rec; k->r = (void *)(k->buf + k->rec * 4096); zero_page(k->r); k->safe = k->seq; for (u32 was = k->epoch; k->epoch == was || !k->epoch;) k->epoch = krand();
    // Somebody put a newer system on this stick? Its old changes don't fit any more, but the files are fine. And whatever never got finished starts from nothing.
    u64 id = who(base); if (!id) { away(k); return ERR_PTR(-EIO); }        // can't tell is not the same as new
    u32 ok = id == k->s.base ? k->s.ok : k->s.ok & ~1u; *news |= (int)(~ok & 3) << 1;
    for (int i = 0; i < 2; i++) if (!(ok >> i & 1) && (e = wipe(k, i))) return ERR_PTR(e);
    if ((e = mark(k))) return ERR_PTR(e);                           // what comes from now on can't be mistaken for what was lying around
    if (id != k->s.base || ok != k->s.ok) { k->s.base = id; k->s.ok = ok; if ((e = say(k))) return ERR_PTR(e); }
    k->news = *news;
    for (int i = 0; i < 2; i++) { struct bdev *b = bd_disk(i ? "keep1" : "keep0", k->s.n[i] * 8ull, i ? "home" : "system"); if (!b) return ERR_PTR(-ENOMEM); b->keep = k; b->knum = i; k->dev[i] = b; }
    usbdisk_mark(d->whole, d->start); for (int i = 0; i < 2; i++) usbdisk_mark(d->whole, d->start + k->s.ck[i] * 8ull);       // another PC that starts from this stick writes there first
    kprintf("[keep] %s: %u MB of %u in use%s\n", d->name, k->used / 256, k->s.cap / 256, n ? ", and it had to be read back" : ""); d->users++; base->users++; the = k; k->t = task_new_kernel(helper, k, "keep"); return k->dev[0];
}
struct bdev *keep_on(struct bdev *b) { return b->keep->d; }
int keep_ready(void) { return the && the->s.ok == 3; }
long keep_okay(u32 on, u32 off) { slock(&the->lk); long e = the->bad ? -EIO : mark(the); if (!e) { the->s.ok = (the->s.ok | on) & ~off; e = say(the); } sunlock(&the->lk); return e; }
void keep_tell(struct bdev *b) { struct keep *k = b->keep; kprintf("[keep] %u of %u blocks, %u of %u pieces free, %lu notes, %lu blocks moved, %lu marks\n", k->used, k->s.cap, k->nfree, k->s.nseg, k->seq, k->moved, k->gen); }
void keep_tell_(struct bdev *b, u64 *o) { struct keep *k = b->keep; o[0] = k->moved; o[1] = k->gen; o[2] = k->seq; }
void keep_stop(void) { struct keep *k = the; if (!k) return; slock(&k->lk); if (!k->bad) mark(k); the = 0; sunlock(&k->lk); }

// ---- /sys/kernel/thunder/keep. "make usb0p4" turns that partition into a memory, "open usb0p4" finds the one that's on it. /dev/keep0 is the system then, and
// /dev/keep1 what belongs at /home. As long as ok isn't 3 they still need setting up. "ready" says that's done, "reset" forgets the system at the next start
static long k_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char b[256]; int n = snprintf(b, 256, "state=%s\n", the ? the->bad ? "broken" : "on" : keep_can() < 0 ? "broken" : keep_can() && live_on() ? "new" : "off"); const char *on = live_on(); if (on) n += snprintf(b + n, 256 - (u64)n, "stick=%s\n", on);
    if (the) n += snprintf(b + n, 256 - (u64)n, "part=%s\nok=%u\nnews=%d\nused=%lu\nroom=%lu\nmoved=%lu\n", the->d->name, the->s.ok, the->news, (u64)the->used << 12, (u64)the->s.cap << 12, the->moved);
    long r = *pos >= (u64)n ? 0 : uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; return r;
}
static long k_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[64]; long n = uio_get(u, b, MIN(u->left, 63ull)); if (n < 0) return n; b[n] = 0; if (n && b[n - 1] == '\n') b[n - 1] = 0;
    if (cur->p->euid || cur->p->un) return -EPERM; int mk = !strncmp(b, "make ", 5); long e;
    if (!strcmp(b, "ready") || !strcmp(b, "reset")) { if (!the) return -ENODEV; vfs_sync(); e = keep_okay(b[2] == 'a' ? 3 : 0, b[2] == 'a' ? 0 : 1); return e ? e : n + (long)u->left; }
    if (the) return -EBUSY; if (!mk && strncmp(b, "open ", 5)) return -EINVAL;
    struct bdev *base = 0, *d = 0; for (int i = 0; i < g_nbdev; i++) { if (!strcmp(g_bdev[i]->name, "base0")) base = g_bdev[i]; if (!strcmp(g_bdev[i]->name, b + 5)) d = g_bdev[i]; }
    if (!base || !d || d->ram) return -ENODEV; if (d->whole == d || bd_busy(d)) return -EBUSY; if (d->nsec < 1 << 21) return -ENOSPC;
    int w; if (mk && (e = keep_make(d, base))) return e; struct bdev *k = keep_open(d, base, &w); return IS_ERR(k) ? PTR_ERR(k) : n + (long)u->left;
}
const struct fops keep_fops = { .read = k_rd, .write = k_wr };
