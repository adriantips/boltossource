// Address spaces: demand paging, copy-on-write, mmap and its many relatives.
#include "k.h"
#include "vmm.h"

#define P_P 1ull
#define P_W 2ull
#define P_U 4ull
#define P_A 0x20ull
#define P_D 0x40ull
#define P_PFN  (1ull << 9)        // not ours to count
#define P_NONE (1ull << 10)       // PROT_NONE, page kept
#define P_ZAP (1ull << 11)        // on its way out, still holds its page
#define P_SQZ (1ull << 8)         // squeezed. Where to is written upside down, so a CPU that guesses it's an address guesses one that doesn't exist
#define P_NX (1ull << 63)
#define AMASK 0x000FFFFFFFFFF000ull
#define HAS(e) ((e) & (P_P | P_NONE))
#define SQZ(id) ((~(u64)(id) << 12 & AMASK) | P_SQZ)
#define SQID(e) ((u32)((~(e) & AMASK) >> 12))
extern char vdso_a[], vdso_b[];

static u64 *tb(u64 e) { return P2V(e & AMASK); }
static u64 *walk(struct mm *m, u64 va, int mk) {
    u64 *t = tb(m->pml4);
    for (int sh = 39; sh > 12; sh -= 9) {
        u64 *e = &t[va >> sh & 511];
        if (!(*e & P_P)) {
            if (!mk) return 0;
            // Two faults next to each other may both want this table.
            struct page *p = zpage(); u64 z = 0;
            if (!p) return 0;
            if (__atomic_compare_exchange_n(e, &z, pg_pa(p) | 7, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) cpu()->slabn++; else zback(p);
        }
        t = tb(*e);
    }
    return &t[va >> 12 & 511];
}

// ---- whose turn it is
// Faults don't wait for each other: a CPU puts the mm in its mread and off it goes. Whoever changes the map takes the lock, raises wr, and waits for those to finish.
void mlk(struct mm *m) {
    struct cpu *c = cpu();
    if (m->own == c->id + 1) { m->deep++; return; }
    lk(&m->lk); m->own = c->id + 1; m->deep = 1; c->mheld++;
    __atomic_store_n(&m->wr, 1, __ATOMIC_SEQ_CST);
    for (u64 s = __atomic_load_n(&m->cpus, __ATOMIC_SEQ_CST) & ~(1ull << c->id); s; s &= s - 1) { struct cpu *o = &g_cpu[__builtin_ctzll(s)]; while (__atomic_load_n(&o->mread, __ATOMIC_ACQUIRE) == m) { flush_poll(c); cpu_pause(); } }
}
void mulk(struct mm *m) { if (--m->deep) return; __atomic_store_n(&m->wr, 0, __ATOMIC_RELEASE); m->own = 0; cpu()->mheld--; ulk(&m->lk); }
static void mrd(struct cpu *c, struct mm *m) {
    for (;;) {
        __atomic_store_n(&c->mread, m, __ATOMIC_SEQ_CST);
        if (!__atomic_load_n(&m->wr, __ATOMIC_SEQ_CST)) return;
        __atomic_store_n(&c->mread, 0, __ATOMIC_RELEASE);
        while (__atomic_load_n(&m->wr, __ATOMIC_RELAXED)) { flush_poll(c); cpu_pause(); }
    }
}
static void mrd_end(struct cpu *c) { __atomic_store_n(&c->mread, 0, __ATOMIC_RELEASE); }

struct mm *mm_new(void) {
    struct mm *m = kzalloc(sizeof *m);
    struct page *p = alloc_pages(0, A_ZERO);
    if (!m || !p) return 0;
    cpu()->slabn++;
    m->pml4 = pg_pa(p); m->ref = 1; m->tgen = 1;
    u64 *d = tb(m->pml4), *s = tb(vmm_kernel_pml4());
    for (int i = 256; i < 512; i++) d[i] = s[i];
    m->ceil = m->hint = 0x7FFFF7FF0000ull;
    return m;
}

// ---- the sorted list
static int vidx(struct mm *m, u64 va) {           // first vma ending past va
    int a = 0, b = m->n;
    while (a < b) { int c = (a + b) / 2; if (m->v[c]->end <= va) a = c + 1; else b = c; }
    return a;
}
static struct vma *vma_find(struct mm *m, u64 va) { int i = vidx(m, va); return i < m->n && m->v[i]->start <= va ? m->v[i] : 0; }
int vma_look(struct mm *m, u64 va, struct vma *o) { mlk(m); struct vma *v = vma_find(m, va); if (v) *o = *v; mulk(m); return v != 0; }
int vma_nth(struct mm *m, int i, struct vma *o) { mlk(m); int ok = i < m->n; if (ok) *o = *m->v[i]; mulk(m); return ok; }
static void vput(struct mm *m, int at, struct vma *v) {
    m->gen++;
    if (m->n == m->cap) { m->cap = m->cap ? m->cap * 2 : 32; m->v = krealloc(m->v, (u64)m->cap * 8); }
    memmove(&m->v[at + 1], &m->v[at], (u64)(m->n - at) * 8);
    m->v[at] = v; m->n++;
}
static void vdrop(struct mm *m, int at) { m->gen++; memmove(&m->v[at], &m->v[at + 1], (u64)(m->n - at - 1) * 8); m->n--; }
static void vref(struct vma *v) {
    if (!v->file) return;
    file_get(v->file);
    if ((v->flags & VMF_SHARED) && (v->prot & PROT_WRITE)) v->file->i->wmaps++;
    if (v->file->op->vma_dup) v->file->op->vma_dup(v);
}
static void vfree(struct vma *v) {
    if (v->file) {
        if ((v->flags & VMF_SHARED) && (v->prot & PROT_WRITE) && v->file->i->wmaps) v->file->i->wmaps--;
        if (v->file->op->vma_drop) v->file->op->vma_drop(v);
        file_put(v->file);
    }
    kfree(v);
}
static int split(struct mm *m, u64 at) {
    int i = vidx(m, at);
    if (i >= m->n || m->v[i]->start >= at) return 0;
    struct vma *a = m->v[i], *b = kmalloc(sizeof *b);
    if (!b) return -ENOMEM;
    *b = *a; b->start = at; b->off += at - a->start;
    if (b->flags & VMF_PFN) b->pfn += (at - a->start) >> 12;
    a->end = at; vref(b); m->gen++;
    vput(m, i + 1, b);
    return 0;
}
static int joins(struct vma *a, struct vma *b) {
    return a->end == b->start && a->prot == b->prot && a->flags == b->flags && a->file == b->file && !(a->flags & (VMF_PFN | VMF_STACK | VMF_VDSO)) &&
           (!a->file || (a->off + (a->end - a->start) == b->off && !a->file->op->vma_dup));
}
static void merge(struct mm *m, int i) {
    if (i + 1 < m->n && i >= 0 && joins(m->v[i], m->v[i + 1])) { struct vma *b = m->v[i + 1]; m->v[i]->end = b->end; vdrop(m, i + 1); vfree(b); }
}
static void merge_at(struct mm *m, u64 a) { int i = vidx(m, a); if (i < m->n) merge(m, i); if (i > 0 && i - 1 < m->n) merge(m, i - 1); }

// Files close when the last mapping goes, and closing can take a while. So that waits until the lock is gone.
static void mdone(struct mm *m) {
    struct vma *d = 0, *n;
    if (m->deep == 1) { d = m->dead; m->dead = 0; }
    mulk(m);
    for (; d; d = n) { n = d->dead; vfree(d); }
}

// ---- dropping pages. A page is free only after every CPU has forgotten it.
// Small removals don't interrupt anyone: the pages go in a bag, and the bag is emptied once every CPU has been through the kernel. Until then nobody gets those addresses again.
#define BAGP 512
#define BAGR 64
struct bag { u64 gen; int n, nr; struct { u64 a, b; } r[BAGR]; struct page *p[BAGP]; };
_Static_assert(sizeof(struct bag) <= 2 * PG_SZ, "bag");
static void bag_empty(struct mm *m, struct bag *g) {
    for (int i = 0; i < g->n; i++) pg_put(g->p[i]);
    for (int i = 0; i < g->nr; i++) if (g->r[i].b > m->hint) m->hint = MIN(g->r[i].b, m->ceil);
    g->n = g->nr = 0;
}
static void reap(struct mm *m) {
    struct cpu *c = cpu(); if (!m->bag[0]) return;
    if (c->mm == m && c->tseen != m->tgen) tlb_catch_up(c);
    struct bag *w = m->bag[!m->bf], *f = m->bag[m->bf];
    if (w && w->nr) { if (tlb_late(m, w->gen)) return; bag_empty(m, w); }
    if (!f->nr) return;
    if (!tlb_late(m, f->gen)) bag_empty(m, f);
    else if (w || (m->bag[!m->bf] = kmalloc(sizeof *w))) { m->bag[!m->bf]->n = m->bag[!m->bf]->nr = 0; m->bf = !m->bf; }
}
static void bags_now(struct mm *m) { if (!m->bag[0]) return; tlb_shove(m, m->tgen); for (int i = 0; i < 2; i++) if (m->bag[i]) bag_empty(m, m->bag[i]); }
static u64 bagged(struct mm *m, u64 a, u64 b) {      // the lowest waiting address in the way, or 0
    u64 lo = 0;
    for (int i = 0; i < 2; i++) if (m->bag[i]) for (int k = 0; k < m->bag[i]->nr; k++) if (m->bag[i]->r[k].a < b && m->bag[i]->r[k].b > a && (!lo || m->bag[i]->r[k].a < lo)) lo = m->bag[i]->r[k].a;
    return lo;
}
static struct bag *bag_for(struct mm *m, int n) {
    if (!m->bag[0]) { if (!(m->bag[0] = kmalloc(sizeof(struct bag)))) return 0; m->bag[0]->n = m->bag[0]->nr = 0; m->bf = 0; }
    reap(m);
    struct bag *g = m->bag[m->bf];
    if (g->n + n > BAGP || g->nr == BAGR) bags_now(m);
    return g;
}
void mm_tidy(struct mm *m) { mlk(m); reap(m); mulk(m); }

enum { ALONE, BAG, MARK, SWEEP };
static __attribute__((always_inline)) inline void each(struct mm *m, u64 a, u64 b, int how, struct bag *g, u64 *lo, u64 *hi) {
    while (a < b) {
        u64 *t = tb(m->pml4), step = 0;
        for (int sh = 39; sh > 12; sh -= 9) {
            u64 e = t[a >> sh & 511];
            if (!(e & P_P)) { step = 1ull << sh; break; }
            t = tb(e);
        }
        if (step) { a = (a + step) & ~(step - 1); if (!a) break; continue; }
        do {
            u64 *e = &t[a >> 12 & 511], v = *e;
            if (how == SWEEP ? v & P_ZAP : HAS(v)) {
                *e = how == MARK ? (v & ~(P_P | P_NONE)) | P_ZAP : 0;
                if (a < *lo) *lo = a;
                *hi = a + PG_SZ;
                if (how != MARK && !(v & P_PFN)) {
                    struct page *p = pa_pg(v & AMASK);
                    if ((v & P_D) && (p->flags & PGF_CACHE)) cache_dirty(p);
                    __atomic_fetch_sub(&m->rss, 1, __ATOMIC_RELAXED);
                    if (how == BAG) g->p[g->n++] = p; else pg_put(p);
                }
            } else if (how != SWEEP && v & P_SQZ) { *e = 0; sq_drop(SQID(v)); __atomic_fetch_sub(&m->sqz, 1, __ATOMIC_RELAXED); }
            a += PG_SZ;
        } while ((a & 0x1FFFFF) && a < b);
    }
}
static void zap_range(struct mm *m, u64 a, u64 b, int lazy) {
    struct cpu *c = cpu(); u64 lo = ~0ull, hi = 0, mine = 1ull << c->id; struct bag *g;
    // Really alone, that is: with a second thread around, another CPU could join halfway and remember a page that's just been given away.
    if (m->ref <= 1 && !(__atomic_load_n(&m->cpus, __ATOMIC_SEQ_CST) & ~mine)) {
        each(m, a, b, ALONE, 0, &lo, &hi);
        if (lo < hi && c->mm == m) tlb_flush_mm(m, lo, hi);
    } else if (lazy && (b - a) >> 12 <= BAGP / 2 && (g = bag_for(m, (int)((b - a) >> 12)))) {
        each(m, a, b, BAG, g, &lo, &hi);
        if (lo >= hi) return;
        g->r[g->nr].a = a; g->r[g->nr++].b = b;
        u64 n = g->gen = __atomic_add_fetch(&m->tgen, 1, __ATOMIC_SEQ_CST);
        if (c->mm != m) return;
        if (c->tseen == n - 1 && hi - lo <= 32 * PG_SZ) { for (; lo < hi; lo += PG_SZ) __asm__ volatile("invlpg (%0)" :: "r"(lo) : "memory"); __atomic_store_n(&c->tseen, n, __ATOMIC_RELEASE); }
        else tlb_catch_up(c);
    } else {
        // However big it is, everyone gets interrupted once.
        each(m, a, b, MARK, 0, &lo, &hi);
        if (lo >= hi) return;
        tlb_flush_mm(m, lo, hi);
        each(m, lo, hi, SWEEP, 0, &lo, &hi);
    }
}
static void free_tables(u64 e, int lvl, int lim) {
    u64 *t = tb(e);
    if (lvl) for (int i = 0; i < lim; i++) if (t[i] & P_P) free_tables(t[i], lvl - 1, 512);
    cpu()->slabn--;
    free_pages(pa_pg(e & AMASK), 0);
}
void mm_put(struct mm *m) {
    if (!m || --m->ref) return;
    // Nobody else can see it any more. Pages of files first, their owners want to hear what got dirty; the rest goes without holding anyone up.
    for (int i = 0; i < m->n; i++) if (m->v[i]->file) zap_range(m, m->v[i]->start, m->v[i]->end, 0);
    if (cpu()->mm == m) mm_use(0);
    if (m->cpus) panic("mm freed while in use");
    int big = bkl_mine(); if (big) bkl_unlock();
    zap_range(m, 0, USER_TOP, 0);
    for (int i = 0; i < 2; i++) if (m->bag[i]) { bag_empty(m, m->bag[i]); kfree(m->bag[i]); }
    free_tables(m->pml4, 3, 256);
    if (big) bkl_lock();
    for (int i = 0; i < m->n; i++) vfree(m->v[i]);
    if (m->exef) file_put(m->exef);
    kfree(m->v); kfree(m);
}

struct mm *mm_fork(struct mm *o) {
    u64 need = o->rss / 256 + (u64)o->n + 1024; if (g_free_pages < need) page_reclaim(need);
    struct mm *m = mm_new();
    if (!m) return 0;
    u64 pml4 = m->pml4; int bad = 0, hit = 0;
    mlk(o);
    *m = *o; m->pml4 = pml4; m->ref = 1; m->cpus = 0; m->rss = 0; m->users = 0;
    m->lk.v = 0; m->own = m->wr = m->deep = m->bf = 0; m->sqz = m->sqat = 0; m->bag[0] = m->bag[1] = 0; m->dead = 0; m->tgen = 1;
    if (m->exef) file_get(m->exef);
    m->v = kmalloc((u64)(o->n + 16) * 8); m->cap = o->n + 16;
    for (int i = 0; i < o->n; i++) { struct vma *v = kmalloc(sizeof *v); *v = *o->v[i]; vref(v); m->v[i] = v; }
    int big = bkl_mine(); if (big) bkl_unlock();      // from here on it's only between these two
    for (int i = 0; i < o->n && !bad; i++) {
        struct vma *v = o->v[i];
        // Shared file pages can be faulted back in; no need to copy those entries.
        if (v->file && (v->flags & VMF_SHARED)) continue;
        for (u64 a = v->start; a < v->end && !bad;) {
            u64 *s = walk(o, a, 0);
            if (!s) { a = (a + 0x200000) & ~0x1FFFFFull; continue; }
            u64 *d = 0;
            do {
                u64 e = *s;
                if (HAS(e)) {
                    if (!d && !(d = walk(m, a, 1))) { bad = 1; break; }
                    if (!(e & P_PFN)) {
                        if (!(v->flags & VMF_SHARED) && (e & P_W)) { e &= ~P_W; *s = e; hit = 1; }
                        pg_get(pa_pg(e & AMASK)); m->rss++;
                    }
                    d[0] = e;
                } else if (e & P_SQZ) {
                    if ((!d && !(d = walk(m, a, 1))) || !sq_more(SQID(e))) { bad = 1; break; }
                    d[0] = e; m->sqz++;
                }
                if (d) d++;
                s++; a += PG_SZ;
            } while ((a & 0x1FFFFF) && a < v->end);
        }
    }
    if (hit) tlb_flush_mm(o, 0, USER_TOP);
    mulk(o); if (big) bkl_lock();
    if (bad) { mm_put(m); return 0; }
    return m;
}

// ---- faults
static u64 pteof(struct vma *v, struct page *p, int w) {
    u64 e = pg_pa(p) | P_P | P_U | P_A | (w ? P_W | P_D : 0) | (v->prot & PROT_EXEC ? 0 : P_NX);
    return e;
}
static struct page *anon(int zero) { struct page *p = zero ? zpage() : alloc_pages(0, 0); if (p) cpu()->anon++; return p; }
#define INVLPG(va) __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory")
static int cas(u64 *e, u64 was, u64 now) { return __atomic_compare_exchange_n(e, &was, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); }
static int barred(struct vma *v, int w, int x) { return w ? !(v->prot & PROT_WRITE) : x ? !(v->prot & PROT_EXEC) : !v->prot; }

// First write to a page others can still read. Everyone has to stop looking at the old one, so this takes the lock.
static int cow(struct mm *m, u64 va) {
    struct page *n = alloc_pages(0, A_TRY), *p = 0; int r = 0;
    if (!n) return 0;
    mlk(m);
    struct vma *v = vma_find(m, va); u64 *e = v ? walk(m, va, 0) : 0, o = e ? *e : 0;
    if (!v || barred(v, 1, 0) || v->flags & VMF_SHARED || !(o & P_P) || o & P_PFN) goto out;
    r = 1;
    if (o & P_W) { INVLPG(va); goto out; }
    p = pa_pg(o & AMASK);
    if (p->ref == 1 && !(p->flags & PGF_CACHE)) { *e = o | P_W | P_D; INVLPG(va); p = 0; goto out; }
    copy_page(pg_va(n), pg_va(p)); *e = pteof(v, n, 1); cpu()->anon++; n = 0;
    tlb_flush_mm(m, va, va + PG_SZ);
out:
    mulk(m);
    if (p && !n) pg_put(p);
    if (n) free_pages(n, 0);
    return r;
}

// What nearly every fault is: fresh memory, or a page of a file we already have. Needs no lock at all. 0 means take the long way.
int fault_quick(struct mm *m, u64 va, int w, int x) {
    struct cpu *c = cpu(); int r = 0, share = 0; struct vma *v;
    if (!m || va >= USER_TOP || g_free_pages < g_memmin) return 0;
    if (c->nzed < 4) zstock(c, c->zwant > 4 ? 16 : 4);
    va = PG_DN(va);
    mrd(c, m);
    int i = vidx(m, va);
    if (i >= m->n || (v = m->v[i])->start > va || v->flags & VMF_PFN || barred(v, w, x)) goto out;
    u64 *e = walk(m, va, 1); if (!e) goto out;
    u64 o = __atomic_load_n(e, __ATOMIC_ACQUIRE);
    if (o & P_P) {
        if ((!w || o & P_W) && !(x && o & P_NX)) { INVLPG(va); r = 1; goto out; }
        if (!w || o & P_PFN || v->flags & VMF_SHARED) goto out;
        struct page *p = pa_pg(o & AMASK);
        if (p->ref == 1 && !(p->flags & PGF_CACHE)) { cas(e, o, o | P_W | P_D); INVLPG(va); r = 1; } else share = 1;
        goto out;
    }
    if (o) goto out;
    if (!v->file) {
        // If the page below just went in, this is somebody walking up: take a few more.
        int run = (va >> 12 & 511) && HAS(e[-1]) ? 16 : 1; u64 a = va; c->zwant = run;
        for (int k = 0; k < run && c->nzed; k++, a += PG_SZ, e++) {
            if (k && (!(a & 0x1FFFFF) || a >= v->end || *e)) break;
            r = 1;
            if (!cas(e, 0, pteof(v, c->zed[c->nzed - 1], (v->prot & PROT_WRITE) != 0))) break;      // somebody beat us to it
            c->nzed--; c->anon++; c->rssd++;
        }
        goto out;
    }
    if (w && v->flags & VMF_SHARED) goto out;
    struct inode *in = v->file->i; u64 idx = (v->off + (va - v->start)) >> 12, end = PG_UP(in->size) >> 12;
    struct page *p = idx < end ? cache_peek(in, idx) : 0;
    if (!p) goto out;
    if (v->file->mra.n && idx >= v->file->mra.mark) { pg_put(p); goto out; }      // time to get more
    if (w) {
        struct page *n = alloc_pages(0, A_TRY);
        if (n) { copy_page(pg_va(n), pg_va(p)); c->anon++; r = 1; if (cas(e, 0, pteof(v, n, 1))) c->rssd++; else pg_put(n); }
        pg_put(p); goto out;
    }
    r = 1; if (cas(e, 0, pteof(v, p, 0))) c->rssd++; else pg_put(p);
    // Whatever else is in memory nearby comes along for free.
    for (u64 a = MAX(v->start, va & ~0xFFFFull), b = MIN(v->end, (va & ~0xFFFFull) + 0x10000); a < b; a += PG_SZ) {
        u64 *q = e + ((i64)(a - va) >> 12), ix = (v->off + (a - v->start)) >> 12;
        if (*q) continue;
        if (ix >= end) break;
        if ((p = cache_peek(in, ix))) { if (cas(q, 0, pteof(v, p, 0))) c->rssd++; else pg_put(p); }
    }
out:
    mrd_end(c);
    if (c->rssd > 64) { __atomic_fetch_add(&m->rss, (u64)c->rssd, __ATOMIC_RELAXED); c->rssd = 0; }
    return share ? cow(m, va) : r;
}

// Squeezed. Its neighbours are most likely next, so they come along if there's room, and go right back if nobody wanted them.
static int unsqueeze(struct mm *m, struct vma *v, u64 va, u64 *e) {
    for (int k = 0; k < 8; k++, e++, va += PG_SZ) {
        if (k && (!(va & 0x1FFFFF) || va >= v->end || !(*e & P_SQZ) || g_free_pages < g_memlow)) break;
        struct page *n = anon(0); if (!n) return k ? 0 : -ENOMEM;
        u32 id = SQID(*e); if (sq_get(id, pg_va(n))) { pg_put(n); if (k) break; kprintf("[mem] a squeezed page came back broken\n"); return -EIO; }
        *e = pteof(v, n, (v->prot & PROT_WRITE) != 0) & ~(k ? P_A : 0); sq_drop(id); __atomic_fetch_sub(&m->sqz, 1, __ATOMIC_RELAXED); __atomic_fetch_add(&m->rss, 1, __ATOMIC_RELAXED);
    }
    return 0;
}
// A stretch of memory at a time: what nobody touched since the last visit gets squeezed, the rest gets its mark wiped and another chance. How many pages that freed.
#define SQN 32
int mm_squeeze(struct mm *m, int *done) {
    struct { u64 *e, was; struct page *p; int zok; } s[SQN]; u64 lo = ~0ull, hi = 0; int n = 0, got = 0, left = 16384, wiped = 0, files = mem_files(); if (sq_full()) { *done = 1; return 0; }
    mlk(m); u64 a = m->sqat; int i = vidx(m, a);
    for (; i < m->n; i++) {
        struct vma *v = m->v[i]; if (v->flags & (VMF_PFN | VMF_VDSO | VMF_SHARED)) continue;
        if (a < v->start) a = v->start;
        while (a < v->end && n < SQN && left > 0) {
            u64 *e = walk(m, a, 0); if (!e) { a = (a + 0x200000) & ~0x1FFFFFull; left -= 8; continue; }
            do {
                u64 o = *e; struct page *p = HAS(o) && !(o & P_PFN) ? pa_pg(o & AMASK) : 0;
                if (p && (p->flags & PGF_CACHE ? files && p->ref > 1 : p->ref == 1) && !(p->flags & PGF_RSVD)) {
                    if (o & P_A) { __atomic_fetch_and(e, ~P_A, __ATOMIC_RELAXED); wiped = 1; }
                    else { s[n].was = __atomic_exchange_n(e, (o & ~(P_P | P_NONE)) | P_ZAP, __ATOMIC_ACQ_REL); s[n].e = e; s[n].p = p; s[n++].zok = !v->file; if (a < lo) lo = a; hi = a + PG_SZ; }
                }
                e++; a += PG_SZ; left--;
            } while ((a & 0x1FFFFF) && a < v->end && n < SQN);
        }
        if (a < v->end) break;
    }
    *done = i >= m->n; m->sqat = *done ? 0 : a;
    if (n) tlb_flush_mm(m, lo, hi); else if (wiped) __atomic_add_fetch(&m->tgen, 1, __ATOMIC_SEQ_CST);        // everyone forgets, whenever it suits them, or a busy page would look idle next time
    for (int k = 0; k < n; k++) {
        if (s[k].p->flags & PGF_CACHE) { *s[k].e = s[k].was & P_A ? s[k].was : 0; if (!(s[k].was & P_A)) { __atomic_fetch_sub(&m->rss, 1, __ATOMIC_RELAXED); pg_put(s[k].p); } continue; }       // part of a file. Nobody looks at it, so it needn't be held on to
        u32 id = s[k].was & P_A ? 0 : sq_put(pg_va(s[k].p), s[k].zok); if (!id) { *s[k].e = s[k].was | P_A; continue; }
        *s[k].e = id == SQ_ZERO ? 0 : SQZ(id); if (id != SQ_ZERO) __atomic_fetch_add(&m->sqz, 1, __ATOMIC_RELAXED);
        __atomic_fetch_sub(&m->rss, 1, __ATOMIC_RELAXED); pg_put(s[k].p); got++;
    }
    mulk(m); return got;
}
void mm_count(struct mm *m, u64 a, u64 b, u64 *in, u64 *sq) {
    *in = *sq = 0; mlk(m);
    while (a < b) { u64 *e = walk(m, a, 0); if (!e) { a = (a + 0x200000) & ~0x1FFFFFull; continue; } do { if (HAS(*e)) ++*in; else if (*e & P_SQZ) ++*sq; e++; a += PG_SZ; } while ((a & 0x1FFFFF) && a < b); }
    mulk(m);
}

// mincore: what's really in memory. Some programs leave a page nobody has any business with, and come back to see if somebody did.
// About a file that isn't yours to write the answer is always yes, or you could watch what others read.
long mm_core(struct mm *m, u64 a, int n, u8 *o) {
    long r = 0; mlk(m);
    for (int k = 0; k < n; k++, a += PG_SZ) {
        struct vma *v = vma_find(m, a); if (!v) { r = -ENOMEM; break; }
        u64 *e = walk(m, a, 0); struct inode *i = v->file ? v->file->i : 0;
        o[k] = v->flags & (VMF_PFN | VMF_VDSO) || (e && HAS(*e)) || (i && ((cur->p->euid != i->uid && may(i, 2)) || cache_has(i, (v->off + (a - v->start)) >> 12)));
    }
    mulk(m); return r;
}

// All the others, under the big lock. Reading from a disk lets go of the mm, and whoever comes back to a changed map just faults again.
static int fault(struct mm *m, u64 va, int w, int x, struct file **hold) {
    int i = vidx(m, va);
    if (i >= m->n) return -EFAULT;
    struct vma *v = m->v[i];
    if (v->start > va) {
        if (!(v->flags & VMF_STACK) || v->end - va > 64ull << 20) return -EFAULT;
        if (i && m->v[i - 1]->end > PG_DN(va) - 65536) return -EFAULT;
        if (bagged(m, PG_DN(va), v->start)) bags_now(m);
        v->start = PG_DN(va); m->gen++;
    }
    if (barred(v, w, x)) return -EACCES;
    va = PG_DN(va);
    u64 *e = walk(m, va, 1);
    if (!e) return -ENOMEM;
    u64 o = *e;
    if (o & P_NONE) { o = (o & ~P_NONE) | P_P | P_A; *e = o & ~P_W; o = *e; if (!w) return 0; }
    if (o & P_P) {
        if (!(o & P_A)) o = __atomic_or_fetch(e, P_A, __ATOMIC_RELAXED);        // somebody is about to use it, so the squeezer keeps off
        if (!w || (o & P_W)) { __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory"); return 0; }
        if (o & P_PFN) { *e = o | P_W; goto out; }
        struct page *p = pa_pg(o & AMASK);
        if (v->flags & VMF_SHARED) { cache_shared(p); *e = o | P_W | P_D; goto out; }
        if (p->ref == 1 && !(p->flags & PGF_CACHE)) { *e = o | P_W | P_D; goto out; }
        struct page *n = anon(0);
        if (!n) return -ENOMEM;
        copy_page(pg_va(n), pg_va(p));
        *e = pteof(v, n, 1);
        tlb_flush_mm(m, va, va + PG_SZ);
        pg_put(p);
        return 0;
    }
    if (o & P_SQZ) return unsqueeze(m, v, va, e);
    if (v->flags & VMF_PFN) {
        // Map the whole neighbourhood, a framebuffer is going to be touched end to end.
        u64 a = MAX(v->start, va & ~0x1FFFFull), b = MIN(v->end, (va & ~0x1FFFFull) + 0x20000);
        u64 (*own)(struct vma *, u64) = v->file ? v->file->op->pfn : 0;
        for (; a < b; a += PG_SZ) {
            u64 *q = walk(m, a, 1);
            if (q && !HAS(*q)) *q = (own ? own(v, v->pfn + ((a - v->start) >> 12)) : v->pfn + ((a - v->start) >> 12)) << 12 | P_P | P_U | P_A | P_PFN | (v->prot & PROT_WRITE ? P_W | P_D : 0) | P_NX | (v->cache == 1 ? PTE_PWT : v->cache == 2 ? PTE_PCD : 0);
        }
        return 0;
    }
    if (!v->file) {
        // Anonymous. If the page below just went in, this is somebody walking up: take a few more.
        int run = 1;
        if ((va >> 12 & 511) && HAS(e[-1])) run = 16;
        for (int k = 0; k < run; k++, va += PG_SZ, e++) {
            if (k && (!(va & 0x1FFFFF) || va >= v->end || *e)) break;
            if (k && g_free_pages < g_memlow) break;
            struct page *p = anon(1);
            if (!p) return k ? 0 : -ENOMEM;
            *e = pteof(v, p, (v->prot & PROT_WRITE) != 0); m->rss++;
        }
        return 0;
    }
    struct inode *in = v->file->i;
    u64 idx = (v->off + (va - v->start)) >> 12;
    if (idx >= PG_UP(in->size) >> 12) return -EIO;
    struct page *p = v->file->mra.n && idx >= v->file->mra.mark ? 0 : cache_peek(in, idx);
    if (!p) {
        u64 g = m->gen; *hold = v->file; file_get(v->file);
        mulk(m); p = cache_near(in, &(*hold)->mra, idx); mlk(m);
        if (IS_ERR(p)) return -EIO;
        if (m->gen != g || !(e = walk(m, va, 1)) || *e) { pg_put(p); return 0; }
    }
    if (w && !(v->flags & VMF_SHARED)) {
        struct page *n = anon(0);
        if (!n) { pg_put(p); return -ENOMEM; }
        copy_page(pg_va(n), pg_va(p)); pg_put(p);
        *e = pteof(v, n, 1); m->rss++;
        return 0;
    }
    if (w) cache_shared(p);
    *e = pteof(v, p, w); m->rss++;
    if (!w) {
        // Whatever else is in memory nearby comes along for free.
        u64 a = MAX(v->start, va & ~0xFFFFull), b = MIN(v->end, (va & ~0xFFFFull) + 0x10000);
        for (; a < b; a += PG_SZ) {
            u64 *q = e + ((i64)(a - va) >> 12);
            if (*q || (a >> 21) != (va >> 21)) continue;
            u64 ix = (v->off + (a - v->start)) >> 12;
            if (ix >= PG_UP(in->size) >> 12) break;
            struct page *n = cache_peek(in, ix);
            if (n) { *q = pteof(v, n, 0); m->rss++; }
        }
    }
    return 0;
out:
    INVLPG(va);      // others may still think it's read-only. They'll fault, look, and see that it isn't
    return 0;
}
int mm_fault(struct mm *m, u64 va, int w, int x) {
    if (!m || va >= USER_TOP) return -EFAULT;
    for (int go = 0;; go++) {
        if (g_free_pages < g_memmin) mem_wait();
        struct file *f = 0; mlk(m); int r = fault(m, va, w, x, &f); mdone(m);
        if (f) file_put(f);
        if (r != -ENOMEM || !cur || cur->kthread || sig_waiting(cur) || go > 200) return r;
        sleep_for(5000000);              // nothing left at all. Somebody is seeing to it
    }
}
// The page behind an address, held so it can't go anywhere. For looking into other programs.
struct page *mm_page(struct mm *m, u64 va, int w) {
    for (int go = 0; go < 8; go++) {
        if (mm_fault(m, va, w, 0)) return 0;
        mlk(m); u64 *e = walk(m, va, 0), v = e ? *e : 0; struct page *p = 0;
        if (v & P_P && (!w || v & P_W) && (v & AMASK) >> 12 < g_npages) { p = pa_pg(v & AMASK); pg_get(p); }
        mulk(m);
        if (p) return p;
    }
    return 0;
}

// Read or write another program's memory. Debuggers may write where the program itself can't: that's how breakpoints get in.
int mm_poke(struct mm *m, u64 va, void *buf, u64 n, int wr) {
    for (u64 d = 0; d < n;) {
        u64 at = va + d, o = at & 4095, k = MIN(n - d, PG_SZ - o); struct vma *v;
        mlk(m); v = vma_find(m, at);
        if (!v) { mulk(m); return -EIO; }
        int force = wr && !(v->prot & PROT_WRITE); if (force && v->flags & (VMF_SHARED | VMF_PFN)) { mulk(m); return -EIO; }
        if (force) v->prot |= PROT_WRITE | PROT_READ;
        mulk(m);
        struct page *p = mm_page(m, at, wr);
        if (p) { char *c = (char *)pg_va(p) + o; if (wr) memcpy(c, (char *)buf + d, k); else memcpy((char *)buf + d, c, k); pg_put(p); }
        if (force) { mlk(m); if ((v = vma_find(m, at))) v->prot &= ~PROT_WRITE; u64 *q = walk(m, at, 0); if (q) *q &= ~P_W; tlb_flush_mm(m, PG_DN(at), PG_DN(at) + PG_SZ); mulk(m); }
        if (!p) return -EIO;
        d += k;
    }
    return 0;
}

u64 mm_phys(struct mm *m, u64 va) {
    u64 *e = walk(m, va, 0);
    if (!e || !(*e & P_P)) { if (mm_fault(m, va, 0, 0) || !(e = walk(m, va, 0)) || !(*e & P_P)) return 0; }
    return (*e & AMASK) | (va & 4095);
}
int mm_futex_key(struct mm *m, u64 va, int shared, u64 key[2]) {
    key[0] = (u64)m; key[1] = va;
    if (!shared) return 0;
    struct vma v; if (!vma_look(m, va, &v)) return -EFAULT;
    if (v.flags & VMF_SHARED && v.file) { key[0] = (u64)v.file->i; key[1] = v.off + (va - v.start); }
    return 0;
}

// ---- placement
static u64 gap(struct mm *m, u64 len, u64 top, u64 low) {
    int i = vidx(m, top - 1);
    u64 hi = top;
    if (i < m->n && m->v[i]->start < hi) hi = m->v[i]->start;
    for (i--; ; i--) {
        u64 lo = i >= 0 ? m->v[i]->end : low;
        if (lo < low) lo = low;
        if (hi > lo && hi - lo >= len) return hi - len;
        if (i < 0) return 0;
        hi = m->v[i]->start;
        if (hi <= low) return 0;
    }
}
static int plain(struct mm *m, u64 a, u64 b) {      // nothing in there but memory
    for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) if (m->v[i]->file || m->v[i]->flags & (VMF_PFN | VMF_VDSO | VMF_SEAL)) return 0;
    return 1;
}
static u64 room(struct mm *m, u64 len) {
    reap(m);
    for (int go = 0; go < 2; go++) {
        for (u64 top = m->hint, a, w; (a = gap(m, len, top, 0x100000)); top = w) if (!(w = bagged(m, a, a + len))) return a;
        bags_now(m);
    }
    return gap(m, len, m->ceil, 0x100000);
}
static long cut(struct mm *m, u64 a, u64 b, int lazy) {
    int i = vidx(m, a);
    if (i >= m->n || m->v[i]->start >= b) return 0;
    if (split(m, a) || split(m, b)) return -ENOMEM;
    int bags = m->bag[0] ? m->bag[m->bf]->nr : 0;
    zap_range(m, a, b, lazy && plain(m, a, b));
    int waits = m->bag[0] && (m->bag[m->bf]->nr != bags) && bagged(m, a, b);
    i = vidx(m, a);
    int k = i;
    while (k < m->n && m->v[k]->start < b) { struct vma *v = m->v[k++]; m->vsize -= v->end - v->start; v->dead = m->dead; m->dead = v; }
    memmove(&m->v[i], &m->v[k], (u64)(m->n - k) * 8); m->n -= k - i; m->gen++;
    if (!waits && b > m->hint) m->hint = MIN(b, m->ceil);
    return 0;
}
long mm_unmap(struct mm *m, u64 a, u64 b) {
    if ((a | b) & 4095 || a >= b || b > USER_TOP) return -EINVAL;
    mlk(m); long r = cut(m, a, b, 1); mdone(m);
    return r;
}
static long place(struct mm *m, u64 addr, u64 len, u32 fl) {
    if (fl & (MAP_FIXED | MAP_FIXED_NOREPLACE)) {
        if (addr & 4095) return -EINVAL;
        if (addr + len > USER_TOP || addr + len < addr) return -ENOMEM;
        if (addr < 0x1000) return -EPERM;
        if (bagged(m, addr, addr + len)) bags_now(m);
        if (fl & MAP_FIXED_NOREPLACE) { int i = vidx(m, addr); return i < m->n && m->v[i]->start < addr + len ? -EEXIST : (long)addr; }
        long r = cut(m, addr, addr + len, 0);
        return r ? r : (long)addr;
    }
    u64 a = PG_UP(addr);
    if (fl & MAP_32BIT) { bags_now(m); a = gap(m, len, 0x80000000ull, 0x40000000ull); return a ? (long)a : -ENOMEM; }
    if (a >= 0x10000 && a + len <= USER_TOP && a + len > a) {
        int i = vidx(m, a);
        if (i >= m->n || m->v[i]->start >= a + len) { if (bagged(m, a, a + len)) bags_now(m); return (long)a; }
    }
    if (!(a = room(m, len))) return -ENOMEM;
    m->hint = a;
    return (long)a;
}
long mm_map(struct mm *m, u64 addr, u64 len, u32 prot, u32 fl, struct file *f, u64 off) {
    len = PG_UP(len);
    if (!len || len > USER_TOP) return len ? -ENOMEM : -EINVAL;
    if (off & 4095) return -EINVAL;
    if (f && f->i && f->i->seals & 24 && fl & MAP_SHARED && prot & PROT_WRITE) return -EPERM;
    struct vma *v = kzalloc(sizeof *v);
    if (!v) return -ENOMEM;
    v->end = len; v->prot = prot & 7; v->off = off;      // where it goes comes later, the drivers only care how long it is
    if (fl & MAP_SHARED) v->flags |= VMF_SHARED;
    if (fl & MAP_GROWSDOWN) v->flags |= VMF_STACK;
    if (!f && (fl & MAP_SHARED)) {
        // Shared and anonymous: a nameless tmpfs file does the job.
        struct inode *in = tmpfs_file("zero", len);
        if (!in) { kfree(v); return -ENOMEM; }
        f = file_new(in, 0, &reg_fops, O_RDWR); v->off = 0; v->file = f;
    } else if (f) { v->file = f; file_get(f); }
    if (v->file) {
        if ((v->flags & VMF_SHARED) && (v->prot & PROT_WRITE)) v->file->i->wmaps++;
        if (v->file->op->mmap) {
            long r = v->file->op->mmap(v->file, v);
            if (r) { file_put(v->file); kfree(v); return r; }
        } else if (!v->file->i->op || !v->file->i->op->fill) { file_put(v->file); kfree(v); return -ENODEV; }
    }
    mlk(m);
    long at = place(m, addr, len, fl);
    if (at < 0) { v->dead = m->dead; m->dead = v; mdone(m); return at; }
    addr = (u64)at; v->start = addr; v->end = addr + len;
    vput(m, vidx(m, addr), v);
    m->vsize += len;
    merge_at(m, addr);
    mdone(m);
    if ((fl & MAP_POPULATE) && (prot & 3)) for (u64 a = addr; a < addr + len; a += PG_SZ) if (mm_fault(m, a, (prot & PROT_WRITE) != 0, 0)) break;
    return at;
}
long mm_brk(struct mm *m, u64 n) {
    mlk(m); long r = (long)n;
    if (n < m->brk0) r = (long)m->brk;
    else {
        u64 o = PG_UP(m->brk), w = PG_UP(n);
        if (w > o && mm_map(m, o, w - o, 3, MAP_PRIVATE | MAP_ANON | MAP_FIXED_NOREPLACE, 0, 0) < 0) r = (long)m->brk;
        else { if (w < o) mm_unmap(m, w, o); m->brk = n; }
    }
    mdone(m); return r;
}

int mm_sealed(struct mm *m, u64 a, u64 b) { if (m->seals) for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) if (m->v[i]->flags & VMF_SEAL) return 1; return 0; }
static long seal(struct mm *m, u64 a, u64 b) {
    u64 at = a; for (int i = vidx(m, a); at < b; i++) { if (i >= m->n || m->v[i]->start > at) return -ENOMEM; at = m->v[i]->end; }
    if (split(m, a) || split(m, b)) return -ENOMEM;
    for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) m->v[i]->flags |= VMF_SEAL;
    m->seals = 1; return 0;
}
long mm_seal(struct mm *m, u64 a, u64 b) { mlk(m); long r = seal(m, a, b); mdone(m); return r; }
static long protect(struct mm *m, u64 a, u64 b, u32 prot) {
    if (a & 4095) return -EINVAL;
    b = PG_UP(b);
    if (a == b) return 0;
    if (b < a || b > USER_TOP) return -ENOMEM;
    u64 at = a;
    for (int i = vidx(m, a); at < b; i++) { if (i >= m->n || m->v[i]->start > at) return -ENOMEM; at = m->v[i]->end; }
    for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) {
        struct vma *v = m->v[i];
        if ((prot & PROT_WRITE) && (v->flags & VMF_SHARED) && v->file && ((v->file->flags & O_ACC) == 0 || (v->file->i && v->file->i->seals & 24))) return -EACCES;
    }
    if (split(m, a) || split(m, b)) return -ENOMEM;
    prot &= 7;
    int less = 0;      // getting more rights bothers nobody: a CPU that missed it faults once and finds out
    for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) {
        struct vma *v = m->v[i];
        if (v->prot == prot) continue;
        if ((v->flags & VMF_SHARED) && v->file) {
            if ((prot & PROT_WRITE) && !(v->prot & PROT_WRITE)) v->file->i->wmaps++;
            if (!(prot & PROT_WRITE) && (v->prot & PROT_WRITE) && v->file->i->wmaps) v->file->i->wmaps--;
        }
        v->prot = prot; m->gen++;
        for (u64 p = v->start; p < v->end;) {
            u64 *e = walk(m, p, 0);
            if (!e) { p = (p + 0x200000) & ~0x1FFFFFull; continue; }
            do {
                u64 o = *e, n = o;
                if (HAS(o)) {
                    if (!prot) n = (o & ~(P_P | P_W)) | P_NONE;
                    else {
                        n = (o | P_P) & ~P_NONE;
                        if (!(prot & PROT_WRITE)) n &= ~P_W;
                        else if (!(o & P_PFN) && !(v->flags & VMF_SHARED)) { struct page *g = pa_pg(o & AMASK); if (g->ref == 1 && !(g->flags & PGF_CACHE)) n |= P_W; }
                        if (prot & PROT_EXEC) n &= ~P_NX; else n |= P_NX;
                    }
                    if (n != o) { if ((o & P_D) && !(o & P_PFN) && (pa_pg(o & AMASK)->flags & PGF_CACHE)) cache_dirty(pa_pg(o & AMASK)); *e = n; if ((o & P_P) && (!(n & P_P) || (o & ~n & P_W) || (n & ~o & P_NX))) less = 1; }
                }
                e++; p += PG_SZ;
            } while ((p & 0x1FFFFF) && p < v->end);
        }
    }
    if (less) tlb_flush_mm(m, a, b); else if (cpu()->mm == m) tlb_catch_up(cpu());
    merge_at(m, b - 1); merge_at(m, a);
    return 0;
}
long mm_protect(struct mm *m, u64 a, u64 b, u32 prot) { mlk(m); long r = protect(m, a, b, prot); mdone(m); return r; }

static long remap(struct mm *m, u64 old, u64 olen, u64 nlen, int fl, u64 want) {
    olen = PG_UP(olen); nlen = PG_UP(nlen);
    if ((old & 4095) || !nlen) return -EINVAL;
    struct vma *v = vma_find(m, old);
    if (!v) return -EFAULT;
    int dup = !olen;
    if (!(fl & 2)) {
        if (nlen == olen) return (long)old;
        if (nlen < olen) { long r = mm_unmap(m, old + nlen, old + olen); return r ? r : (long)old; }
        if (old + olen > v->end) return -EFAULT;
        // Room to grow in place?
        int i = vidx(m, old);
        if (old + olen == v->end && !(v->flags & VMF_PFN) && (i + 1 >= m->n || m->v[i + 1]->start >= old + nlen)) {
            if (v->file && !strcmp(v->file->i->sb ? v->file->i->sb->type : "", "anon")) v->file->i->size = MAX(v->file->i->size, v->off + (old - v->start) + nlen);
            if (bagged(m, v->end, old + nlen)) bags_now(m);
            v->end = old + nlen; m->vsize += nlen - olen; m->gen++; merge(m, i);
            return (long)old;
        }
        if (!(fl & 1)) return -ENOMEM;
    }
    if (old + olen > v->end) return -EFAULT;
    if (nlen < olen) { mm_unmap(m, old + nlen, old + olen); olen = nlen; }
    if (split(m, old) || split(m, old + olen)) return -ENOMEM;
    v = vma_find(m, old);
    struct vma *n = kmalloc(sizeof *n);
    if (!n) return -ENOMEM;
    u64 to;
    if (fl & 2) {
        if ((want & 4095) || (want < old + olen && old < want + nlen)) { kfree(n); return -EINVAL; }
        if (bagged(m, want, want + nlen)) bags_now(m);
        cut(m, want, want + nlen, 0); to = want;
    } else {
        if (!(to = room(m, nlen))) { kfree(n); return -ENOMEM; }
        m->hint = to;
    }
    v = vma_find(m, old);
    *n = *v; n->start = to; n->end = to + nlen; n->off = v->off + (old - v->start);
    vref(n); vput(m, vidx(m, to), n); m->vsize += nlen;
    if (n->file && n->file->i->sb && !strcmp(n->file->i->sb->type, "anon")) n->file->i->size = MAX(n->file->i->size, n->off + nlen);
    if (!dup) {
        for (u64 a = 0; a < olen; a += PG_SZ) {
            u64 *s = walk(m, old + a, 0);
            if (!s) { a = ((old + a + 0x200000) & ~0x1FFFFFull) - old - PG_SZ; continue; }
            if (!(*s & (P_P | P_NONE | P_SQZ))) continue;
            u64 *d = walk(m, to + a, 1);
            if (d) { *d = *s; *s = 0; }
        }
        tlb_flush_mm(m, old, old + olen);
        if (!(fl & 4)) mm_unmap(m, old, old + olen);
    }
    return (long)to;
}
long mm_remap(struct mm *m, u64 old, u64 olen, u64 nlen, int fl, u64 want) { mlk(m); long r = remap(m, old, olen, nlen, fl, want); mdone(m); return r; }
long mm_advise(struct mm *m, u64 a, u64 len, int what) {
    if (a & 4095) return -EINVAL;
    u64 b = a + PG_UP(len);
    if (b < a) return -EINVAL;
    if (what == 4 || what == 8 || what == 9) {        // DONTNEED, FREE, REMOVE
        // The addresses stay in use, so this one can't be put off.
        long r = 0; mlk(m);
        for (int i = vidx(m, a); i < m->n && m->v[i]->start < b; i++) {
            struct vma *v = m->v[i];
            if (v->flags & (VMF_PFN | VMF_VDSO)) continue;
            if (what == 8 && v->file) { r = -EINVAL; break; }
            zap_range(m, MAX(a, v->start), MIN(b, v->end), 0);
        }
        mulk(m); return r;
    }
    if (what == 3) {                                  // WILLNEED
        struct vma v; struct file *f;
        if (vma_look(m, a, &v) && (f = v.file) && f->i->op && f->i->op->fill) { file_get(f); cache_ahead(f->i, (v.off + a - v.start) >> 12, (int)MIN(len >> 12, 8192ull)); file_put(f); }
    }
    if (what == 22 || what == 23) { for (; a < b; a += PG_SZ) { int r = mm_fault(m, a, what == 23, 0); if (r) return r == -EACCES ? -EFAULT : r; } return 0; }
    return 0;
}

// mmap and its relatives on plain memory, which is what allocators do all day. Files, devices and tight spots go the long way.
int mm_quick(struct registers *r, long *out) {
    struct mm *m = cur->mm; u64 a = r->rdi, n = PG_UP(r->rsi), b = a + n; u32 fl = (u32)r->r10; int ok = 1, nr = (int)r->rax;
    if (g_free_pages < g_memmin) return 0;
    if (nr == 9 ? (fl & 3) != MAP_PRIVATE || !(fl & MAP_ANON) || fl & (MAP_POPULATE | MAP_32BIT) : nr == 12 ? 0 : a & 4095 || !n || b < a || b > USER_TOP) return 0;
    if (nr == 28 && (r->rdx == 3 || r->rdx == 9 || r->rdx == 22 || r->rdx == 23)) return 0;
    mlk(m);
    switch (nr) {
    case 9: if (fl & MAP_FIXED && (b < a || !plain(m, a, b))) ok = 0; else *out = mm_map(m, a, r->rsi, (u32)r->rdx, fl, 0, 0); break;
    case 10: if ((ok = plain(m, a, b))) *out = mm_protect(m, a, b, (u32)r->rdx); break;
    case 11: if ((ok = plain(m, a, b))) *out = mm_unmap(m, a, b); break;
    case 12: { u64 o = PG_UP(m->brk), w = PG_UP(a); if (a >= m->brk0 && w < o && !plain(m, w, o)) ok = 0; else *out = mm_brk(m, a); break; }
    case 28: if ((ok = plain(m, a, b))) *out = mm_advise(m, a, r->rsi, (int)r->rdx); break;
    }
    mdone(m);
    return ok && *out != -ENOMEM;
}

// ---- the vDSO: one data page, then the code
struct vdata { u32 seq, pad; u64 tsc0, mul, wall; } *g_vdata;
extern u64 g_tsc0, g_tsc_mul;
u64 vdso_map(struct mm *m) {
    u64 n = PG_UP(vdso_b - vdso_a);
    if (!g_vdata) {
        g_vdata = pg_va(alloc_pages(0, A_ZERO));
        g_vdata->tsc0 = g_tsc0; g_vdata->mul = g_tsc_mul; g_vdata->wall = wall_ns() - now_ns();
    }
    u64 at = gap(m, n + PG_SZ, m->ceil + 0xF000, 0x100000);
    if (!at) return 0;
    for (int k = 0; k < 2; k++) {
        struct vma *v = kzalloc(sizeof *v);
        v->start = k ? at + PG_SZ : at; v->end = k ? at + PG_SZ + n : at + PG_SZ;
        v->prot = k ? 5 : 1; v->flags = VMF_PFN | VMF_VDSO;
        v->pfn = (k ? KV2P(vdso_a) : V2P_DIRECT(g_vdata)) >> 12;
        vput(m, vidx(m, v->start), v);
        if (k) for (u64 a = v->start; a < v->end; a += PG_SZ) { u64 *e = walk(m, a, 1); *e = (v->pfn << 12) + (a - v->start) | P_P | P_U | P_A | P_PFN; }
    }
    return at + PG_SZ;
}
