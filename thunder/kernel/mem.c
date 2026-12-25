// Physical pages (buddy), kmalloc, and the kernel's own page tables.
#include "k.h"
#include "again.h"
#include "boot.h"
#include "pmm.h"
#include "vmm.h"
#include "kheap.h"

struct page *g_pages;
u64 g_npages, g_free_pages, g_total_pages, g_cache_pages, g_pin_pages;
static lk_t pglk; static int up;         // up: there's such a thing as "this CPU"
void mem_percpu(void) { up = 1; }
#define PC (up ? cpu() : &g_cpu[0])
u64 anon_pages(void) { i64 n = 0; for (int i = 0; i < g_ncpu; i++) n += g_cpu[i].anon; return n > 0 ? (u64)n : 0; }
u64 slab_pages(void) { i64 n = 0; for (int i = 0; i < g_ncpu; i++) n += g_cpu[i].slabn; return n > 0 ? (u64)n : 0; }

#define ORDERS 11
#define LOWPG (1ull << 20)               // first page past 4 GiB
static struct page heads[2][ORDERS];     // 0 = under 4 GiB, 1 = the rest
static u64 kpml4;
struct e820 { u64 base, len; u32 type, acpi; } __attribute__((packed));
extern char __kernel_end[];

static void lput(struct page *h, struct page *p) { p->next = h->next; p->prev = h; h->next->prev = p; h->next = p; }
static void ldel(struct page *p) { p->prev->next = p->next; p->next->prev = p->prev; p->next = p->prev = 0; }

static void put_block(struct page *p, int o) {
    u64 i = (u64)(p - g_pages);
    while (o < ORDERS - 1) {
        u64 b = i ^ (1ull << o);
        if (b >= g_npages) break;
        struct page *q = &g_pages[b];
        if (!(q->flags & PGF_FREE) || q->order != o || (b >= LOWPG) != (i >= LOWPG)) break;
        ldel(q); q->flags = 0;
        i &= ~(1ull << o); o++;
    }
    p = &g_pages[i];
    p->flags = PGF_FREE; p->order = (u8)o; p->ref = 0;
    lput(&heads[i >= LOWPG][o], p);
}

static struct page *cut(struct page *p, int k, int o) {      // o worth of the block p, and the rest goes back
    int z = (u64)(p - g_pages) >= LOWPG; ldel(p);
    while (k > o) {
        k--;
        struct page *b = p + (1ull << k);
        b->flags = PGF_FREE; b->order = (u8)k; b->ref = 0;
        lput(&heads[z][k], b);
    }
    p->flags = 0; p->order = (u8)o; p->ref = 1; p->map = 0; p->index = 0; p->hnext = 0; p->cls = 0;
    g_free_pages -= 1ull << o;
    return p;
}
static struct page *take(int z, int o) {
    for (int k = o; k < ORDERS; k++) if (heads[z][k].next != &heads[z][k]) return cut(heads[z][k].next, k, o);
    return 0;
}

// Single pages come out of the CPU's own pocket, and the shared pile only gets asked for 32 at a time.
#define POCKET 64
static struct page *pocket(void) {
    struct cpu *c = cpu();
    if (!c->nmag) {
        lk(&pglk);
        for (int i = 0; i < POCKET / 2; i++) { struct page *p = take(1, 0); if (!p && !(p = take(0, 0))) break; p->flags = PGF_MAG; c->mag[c->nmag++] = p; }
        ulk(&pglk);
        if (g_free_pages < g_memlow) mem_short();
        if (!c->nmag) return 0;
    }
    struct page *p = c->mag[--c->nmag]; p->map = 0; p->index = 0; p->hnext = 0; p->order = p->cls = 0; p->ref = 1; p->flags = 0;
    return p;
}
int zstock(struct cpu *c, int n) {
    while (c->nzed < n) { struct page *p = pocket(); if (!p) break; zero_page(pg_va(p)); c->zed[c->nzed++] = p; }
    return c->nzed;
}
struct page *zpage(void) { struct cpu *c = cpu(); return c->nzed ? c->zed[--c->nzed] : alloc_pages(0, A_ZERO); }
void zback(struct page *p) { struct cpu *c = cpu(); if (c->nzed < 32) c->zed[c->nzed++] = p; else free_pages(p, 0); }

struct page *alloc_pages(int o, int fl) {
    if (o >= ORDERS) return 0;
    if (up && !bkl_mine()) fl |= A_TRY;       // throwing things out needs the big lock
    // Page tables can't call for help half way through, so keep a small reserve.
    if (!(fl & A_TRY) && g_free_pages < g_memmin) page_reclaim(512);
    for (int go = 0; go < 4; go++) {
        struct page *p = 0;
        if (up && !o && !(fl & A_LOW)) p = pocket();
        else { lk(&pglk); if (!(fl & A_LOW)) p = take(1, o); if (!p) p = take(0, o); ulk(&pglk); }
        if (p) {
            if (fl & A_ZERO) for (u64 i = 0; i < 1ull << o; i++) zero_page(pg_va(p + i));
            return p;
        }
        if ((fl & A_TRY) || !page_reclaim(1024 << go)) break;
    }
    return 0;
}

void free_pages(struct page *p, int o) {
    if (p->flags & (PGF_FREE | PGF_RSVD | PGF_MAG)) { kprintf("[mem] double free of page %lx (from %p)\n", pg_pa(p), __builtin_return_address(0)); return; }
    if (up && !o) {
        struct cpu *c = cpu();
        if (c->nmag == POCKET) { lk(&pglk); while (c->nmag > POCKET / 2) { put_block(c->mag[--c->nmag], 0); g_free_pages++; } ulk(&pglk); }
        p->ref = 0; p->flags = PGF_MAG; c->mag[c->nmag++] = p;
        return;
    }
    lk(&pglk); g_free_pages += 1ull << o; put_block(p, o); ulk(&pglk);
}

void pg_put(struct page *p) {
    if (p->flags & PGF_RSVD) return;
    u32 r = __atomic_fetch_sub(&p->ref, 1, __ATOMIC_ACQ_REL);
    if (!r) { p->ref = 0; kprintf("[mem] page %lx put once too often (from %p)\n", pg_pa(p), __builtin_return_address(0)); return; }
    if (r > 1) return;
    if (p->flags & PGF_CACHE) { kprintf("[mem] cache page %lx lost its owner\n", pg_pa(p)); return; }
    PC->anon--;
    free_pages(p, 0);
}

void zero_page(void *p) { u64 c = 512; __asm__ volatile("rep stosq" : "+D"(p), "+c"(c) : "a"(0ull) : "memory"); }
void copy_page(void *d, const void *s) { u64 c = 512; __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(c) :: "memory"); }

// ---- kernel page tables
static u64 *tbl(u64 e) { return P2V(e & 0x000FFFFFFFFFF000ull); }
static u64 newtbl(void) { struct page *p = alloc_pages(0, A_ZERO | A_LOW | A_TRY); if (!p) panic("no page for a page table"); return pg_pa(p); }
u64 vmm_kernel_pml4(void) { return kpml4; }

static u64 *kwalk(u64 va, int mk) {
    u64 *t = tbl(kpml4);
    for (int sh = 39; sh > 12; sh -= 9) {
        u64 *e = &t[va >> sh & 511];
        if (!(*e & 1)) { if (!mk) return 0; *e = newtbl() | 3; }
        else if (*e & PTE_PS) return 0;
        t = tbl(*e);
    }
    return &t[va >> 12 & 511];
}
int vmm_map(u64 pml4, u64 va, u64 pa, u64 fl) {
    (void)pml4;
    u64 *e = kwalk(va, 1);
    if (!e) return -1;
    *e = (pa & 0x000FFFFFFFFFF000ull) | (fl & 0xFFF) | PTE_PRESENT;
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
    return 0;
}
int vmm_unmap(u64 pml4, u64 va) { (void)pml4; u64 *e = kwalk(va, 0); if (!e) return -1; *e = 0; __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory"); return 0; }
u64 vmm_get_phys(u64 pml4, u64 va) { (void)pml4; u64 *e = kwalk(va, 0); return e && (*e & 1) ? (*e & 0x000FFFFFFFFFF000ull) | (va & 4095) : 0; }

static u64 mmio_next = MMIO_BASE + (64ull << 30);      // the drivers' own window sits below
// Loose pages in a row.
void *map_pages(u8 **pg, u32 np, int wc) { u64 va = mmio_next; for (u32 i = 0; i < np; i++) vmm_map(kpml4, va + ((u64)i << 12), V2P_DIRECT(pg[i]), PTE_WRITE | (wc ? PTE_PWT : 0)); mmio_next += ((u64)np + 1) << 12; return (void *)va; }
void *map_mmio(u64 pa, u64 len, int wc) {
    u64 off = pa & 4095, va = mmio_next, n = PG_UP(off + len);
    for (u64 i = 0; i < n; i += 4096) vmm_map(kpml4, va + i, PG_DN(pa) + i, PTE_WRITE | (wc ? PTE_PWT : PTE_PCD));
    mmio_next += n + 4096;
    return (void *)(va + off);
}

// ---- a second window, for drivers that map and unmap all day. What comes back rests until every CPU has forgotten where it was
#define KV0 (MMIO_BASE + (256ull << 30))
#define KVN (200u << 18)
#define KV_REST (64u << 8)
struct run { u32 at, n; };
static struct runs { struct run *r; int n, cap; } kvf, kvd; static u32 kv_resting; static lk_t kvl;
static int run_add(struct runs *s, u32 at, u32 n) {
    int i = s->n; while (i && s->r[i - 1].at > at) i--;
    if (i && s->r[i - 1].at + s->r[i - 1].n == at) { struct run *a = &s->r[i - 1]; a->n += n; if (i < s->n && a->at + a->n == s->r[i].at) { a->n += s->r[i].n; memmove(&s->r[i], &s->r[i + 1], (u64)(--s->n - i) * sizeof *a); } return 0; }
    if (i < s->n && at + n == s->r[i].at) { s->r[i].at = at; s->r[i].n += n; return 0; }
    if (s->n == s->cap) { int c = s->cap ? s->cap * 2 : 64; struct run *q = krealloc(s->r, (u64)c * sizeof *q); if (!q) return -ENOMEM; s->r = q; s->cap = c; }
    memmove(&s->r[i + 1], &s->r[i], (u64)(s->n++ - i) * sizeof *s->r); s->r[i] = (struct run){ at, n }; return 0;
}
static void kv_wake(void) { tlb_all(); for (int i = 0; i < kvd.n; i++) run_add(&kvf, kvd.r[i].at, kvd.r[i].n); kvd.n = 0; kv_resting = 0; }
static u32 kv_find(u32 n) { for (int i = 0; i < kvf.n; i++) if (kvf.r[i].n >= n) { u32 at = kvf.r[i].at; kvf.r[i].at += n; if (!(kvf.r[i].n -= n)) memmove(&kvf.r[i], &kvf.r[i + 1], (u64)(--kvf.n - i) * sizeof *kvf.r); return at; } return KVN; }
void kv_set(u64 va, u64 pa, u64 fl) { u64 *e = kwalk(va, 1); if (e) *e = pa | fl; __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory"); }
// Pages in a row: the ones listed in pa, or np of them starting at one. fl: PTE_PWT for write-combining, PTE_PCD for no cache. There's always an empty page behind.
void *kv_map(const u64 *pa, u64 one, u32 np, u64 fl) {
    u64 f = irq_save(); lk(&kvl); static int up1; if (!up1) { up1 = 1; run_add(&kvf, 0, KVN); }
    u32 at = kv_find(np + 1); if (at == KVN && kvd.n) { kv_wake(); at = kv_find(np + 1); }
    if (at != KVN) for (u32 i = 0; i < np; i++) kv_set(KV0 + ((u64)(at + i) << 12), pa ? pa[i] : one + ((u64)i << 12), fl | 3 | 1ull << 63);
    ulk(&kvl); irq_restore(f); return at == KVN ? 0 : (void *)(KV0 + ((u64)at << 12));
}
void kv_unmap(void *v, u32 np) {
    u64 f = irq_save(); lk(&kvl); for (u32 i = 0; i < np; i++) kv_set((u64)v + ((u64)i << 12), 0, 0);
    run_add(&kvd, (u32)(((u64)v - KV0) >> 12), np + 1); if ((kv_resting += np + 1) > KV_REST) kv_wake();
    ulk(&kvl); irq_restore(f);
}
int kv_has(const void *v) { return (u64)v >= KV0 && (u64)v < KV0 + ((u64)KVN << 12); }
// Lots of memory from loose pages, where kmalloc would need them all side by side.
void *big_alloc(u64 n) {
    u32 np = (u32)(PG_UP(n) >> 12), k = 0; u64 *pa = kmalloc(np * 8ull); if (!pa) return 0; void *v = 0;
    for (; k < np; k++) { struct page *p = alloc_pages(0, 0); if (!p) break; pa[k] = pg_pa(p); }
    if (k == np) v = kv_map(pa, 0, np, 0);
    if (!v) while (k) free_pages(pa_pg(pa[--k]), 0);
    kfree(pa); return v;
}
void big_free(void *v) {
    u32 np = 0; for (u64 a = (u64)v, *e; (e = kwalk(a, 0)) && *e & 1; a += PG_SZ) np++;
    u64 *pa = kmalloc(np * 8ull); if (!pa) return;      // better lost than given to two people at once
    for (u32 i = 0; i < np; i++) pa[i] = *kwalk((u64)v + ((u64)i << 12), 0) & 0x000FFFFFFFFFF000ull;
    kv_unmap(v, np); tlb_all(); for (u32 i = 0; i < np; i++) free_pages(pa_pg(pa[i]), 0);
    kfree(pa);
}

void mem_init(void *bp) {
    struct bootinfo *bi = bp;
    struct e820 *e = P2V((u64)bi->e820_addr);
    u32 n = bi->e820_count;
    u64 top = 0, kend = PG_UP(KV2P(__kernel_end));
    if (kend < 0x200000) kend = 0x200000;
    for (u32 i = 0; i < n; i++) if (e[i].type == 1 && e[i].base + e[i].len > top) top = e[i].base + e[i].len;
    if (top > 480ull << 30) top = 480ull << 30;
    g_npages = top >> 12;

    // The loader only mapped 4 GiB, so the page array starts life down there.
    u64 need = PG_UP(g_npages * sizeof(struct page)), at = 0;
    for (u32 i = 0; i < n && !at; i++) {
        if (e[i].type != 1) continue;
        u64 a = PG_UP(MAX(e[i].base, kend)), b = MIN(e[i].base + e[i].len, 1ull << 32);
        if (b > a && b - a >= need + (16 << 20)) at = PG_DN(b - need);
    }
    if (!at) panic("not enough memory under 4 GiB");
    g_pages = P2V(at);
    memset(g_pages, 0, need);
    for (u64 i = 0; i < g_npages; i++) { g_pages[i].flags = PGF_RSVD; g_pages[i].ref = 1; }
    for (int z = 0; z < 2; z++) for (int o = 0; o < ORDERS; o++) heads[z][o].next = heads[z][o].prev = &heads[z][o];
    for (int pass = 0; pass < 2; pass++) {
        for (u32 i = 0; i < n; i++) {
            if (e[i].type != 1) continue;
            u64 a = PG_UP(e[i].base) >> 12, b = MIN((e[i].base + e[i].len) >> 12, g_npages);
            for (u64 p = a; p < b; p++) {
                u64 pa = p << 12;
                if ((p >= LOWPG) != pass) continue;
                if (pa < kend || (pa >= at && pa < at + need) || (pa >= g_keepat && pa < g_keepat + g_keepsz)) continue;
                if (g_pages[p].flags != PGF_RSVD) continue;
                g_pages[p].flags = 0; g_free_pages++; g_total_pages++;
                if (!pass) put_block(&g_pages[p], 0);
            }
        }
        if (pass) break;
        // Real tables now: everything mapped with 2 MiB pages, the kernel image on top.
        kpml4 = newtbl();
        u64 *l4 = tbl(kpml4), lim = MAX(top, 4ull << 30);
        u64 d = newtbl(), k = newtbl();
        l4[256] = d | 3; l4[511] = k | 3;
        for (u64 g = 0; g < (lim + (1ull << 30) - 1) >> 30; g++) {
            u64 pd = newtbl();
            for (u64 i = 0; i < 512; i++) tbl(pd)[i] = (g << 30) | i << 21 | 0x183;
            tbl(d)[g] = pd | 3;
        }
        u64 pd = newtbl();
        for (u64 i = 0; i < 512; i++) tbl(pd)[i] = i << 21 | 0x183;
        tbl(k)[510] = pd | 3;
        l4[257] = newtbl() | 3;
        l4[0] = tbl(kpml4)[256];                  // identity, only until the other CPUs are up
        wrmsr(0x277, 0x0007040600070106ull);      // PAT: slot 1 becomes write-combining
        __asm__ volatile("mov %0, %%cr3" :: "r"(kpml4) : "memory");
    }
    for (u64 p = LOWPG; p < g_npages; p++) if (!g_pages[p].flags) put_block(&g_pages[p], 0);
    kprintf("[mem] %lu MiB, %lu MiB free\n", (g_npages << 12) >> 20, (g_free_pages << 12) >> 20);
}

// ---- kmalloc: power-of-two slabs, whole pages past 2 KiB
// Every CPU has its own lists. What piles up on one moves on to the others in batches: word 0 of a free piece links the batch, word 1 of the first one links batches.
static struct { lk_t l; void *b; } spare[8] __attribute__((aligned(64)));
static const u8 batch[8] = { 64, 64, 64, 64, 32, 16, 8, 8 };
static int refill(struct cpu *k, int c) {
    lk(&spare[c].l); void **b = spare[c].b; if (b) spare[c].b = b[1]; ulk(&spare[c].l);
    if (b) { k->slab[c] = b; k->nslab[c] = batch[c]; return 1; }
    struct page *p = alloc_pages(0, 0);
    if (!p) return 0;
    k->slabn++; p->flags = PGF_SLAB; p->cls = (u8)c;
    u8 *m = pg_va(p);
    for (u64 i = 0; i + (16ull << c) <= PG_SZ; i += 16ull << c) { *(void **)(m + i) = k->slab[c]; k->slab[c] = m + i; k->nslab[c]++; }
    return 1;
}
static int cls_of(u64 n) { int c = 0; while ((16ull << c) < n) c++; return c; }
void *kmalloc(u64 n) {
    if (!n) n = 1;
    if (n > 2048) {
        int o = 0;
        while ((PG_SZ << o) < n) o++;
        struct page *p = alloc_pages(o, 0);
        if (!p) return 0;
        PC->slabn += 1ll << o;
        return pg_va(p);
    }
    int c = cls_of(n);
    struct cpu *k = PC;
    if (!k->slab[c] && !refill(k, c)) return 0;
    void *r = k->slab[c];
    k->slab[c] = *(void **)r; k->nslab[c]--;
    return r;
}
void kfree(void *v) {
    if (!v) return;
    struct page *p = va_pg(v);
    if (p->flags & PGF_SLAB) {
        struct cpu *k = PC; int c = p->cls;
        *(void **)v = k->slab[c]; k->slab[c] = v;
        if (++k->nslab[c] < batch[c] * 2) return;
        void **b = k->slab[c], **e = b; for (int i = 1; i < batch[c]; i++) e = *e;
        k->slab[c] = *e; *e = 0; k->nslab[c] -= batch[c];
        lk(&spare[c].l); b[1] = spare[c].b; spare[c].b = b; ulk(&spare[c].l);
        return;
    }
    PC->slabn -= 1ll << p->order;
    free_pages(p, p->order);
}
static u64 ksize(void *v) { struct page *p = va_pg(v); return p->flags & PGF_SLAB ? 16ull << p->cls : PG_SZ << p->order; }
void *kzalloc(u64 n) { void *p = kmalloc(n); if (p) memset(p, 0, n); return p; }
void *krealloc(void *p, u64 n) {
    if (!p) return kmalloc(n);
    u64 o = ksize(p);
    if (n <= o) return p;
    void *q = kmalloc(n);
    if (q) { memcpy(q, p, o); kfree(p); }
    return q;
}
char *kstrdup(const char *s) { u64 n = strlen(s) + 1; char *p = kmalloc(n); if (p) memcpy(p, s, n); return p; }

// ---- what the BoltOS drivers expect to find
u64 pmm_alloc_contig(u64 n) {
    int o = 0;
    while ((1ull << o) < n) o++;
    struct page *p = alloc_pages(o, A_LOW);
    return p ? pg_pa(p) : 0;
}
u64 pmm_alloc_under(u64 n, u64 top) {      // for chips that can't count all the way to 4 GiB
    int o = 0; u64 r = 0; while ((1ull << o) < n) o++; lk(&pglk);
    for (int k = o; k < ORDERS && !r; k++) for (struct page *p = heads[0][k].next; p != &heads[0][k]; p = p->next) if (pg_pa(p) + (4096ull << o) <= top) { r = pg_pa(cut(p, k, o)); break; }
    ulk(&pglk); return r;
}
void pmm_free_contig(u64 b, u64 n) { int o = 0; while ((1ull << o) < n) o++; free_pages(pa_pg(b), o); }
u64  pmm_alloc_frame(void) { return pmm_alloc_contig(1); }
void pmm_free_frame(u64 a) { free_pages(pa_pg(a), 0); }
u64  pmm_free_count(void) { return g_free_pages; }
u64  pmm_total_count(void) { return g_total_pages; }

// ---- user memory. Bad addresses land on the fixup in trap.S.
extern u64 raw_copy(void *d, const void *s, u64 n);
extern u64 raw_zero(void *d, u64 n);
int copy_in(void *d, u64 u, u64 n)  { return uok(u, n) && !raw_copy(d, (void *)below(u, USER_TOP), n) ? 0 : -EFAULT; }
int copy_out(u64 u, const void *s, u64 n) { return uok(u, n) && !raw_copy((void *)below(u, USER_TOP), s, n) ? 0 : -EFAULT; }
int zero_out(u64 u, u64 n) { return uok(u, n) && !raw_zero((void *)below(u, USER_TOP), n) ? 0 : -EFAULT; }
long str_in(char *d, u64 u, u64 cap) {
    u64 got = 0;
    while (got < cap) {
        u64 n = MIN(cap - got, PG_SZ - (u & 4095));
        if (copy_in(d + got, u, n)) return -EFAULT;
        for (u64 i = 0; i < n; i++) if (!d[got + i]) return (long)(got + i);
        got += n; u += n;
    }
    return -ENAMETOOLONG;
}

void uio_one(struct uio *u, struct iov *s, void *p, u64 n, int kern) { s->base = (u64)p; s->len = n; *u = (struct uio){ s, 1, 0, 0, n, kern }; }
int uio_user(struct uio *u, struct iov *t, int cap, u64 iov, int n) {
    if (n < 0 || n > cap) return -EINVAL;
    if (copy_in(t, iov, (u64)n * sizeof *t)) return -EFAULT;
    u64 sum = 0;
    for (int i = 0; i < n; i++) { if (t[i].len && !uok(t[i].base, t[i].len)) return -EFAULT; sum += t[i].len; }
    *u = (struct uio){ t, n, 0, 0, sum, 0 };
    return 0;
}
static long uio_go(struct uio *u, void *k, u64 n, int dir) {
    u64 done = 0;
    while (n && u->left) {
        struct iov *v = &u->v[u->i];
        u64 m = MIN(v->len - u->off, n);
        if (!m) { u->i++; u->off = 0; continue; }
        u64 a = v->base + u->off;
        if (u->kern) {
            if (dir == 0) memcpy((void *)a, (char *)k + done, m);
            else if (dir == 1) memcpy((char *)k + done, (void *)a, m);
            else memset((void *)a, 0, m);
        } else {
            int r = dir == 0 ? copy_out(a, (char *)k + done, m) : dir == 1 ? copy_in((char *)k + done, a, m) : zero_out(a, m);
            if (r) return done ? (long)done : -EFAULT;
        }
        done += m; n -= m; u->left -= m; u->off += m;
        if (u->off == v->len) { u->i++; u->off = 0; }
    }
    return (long)done;
}
long uio_put(struct uio *u, const void *s, u64 n) { return uio_go(u, (void *)s, n, 0); }
long uio_get(struct uio *u, void *d, u64 n) { return uio_go(u, d, n, 1); }
long uio_dry(struct uio *u, void *k, u64 n, int in) {
    struct cpu *c = cpu(); u64 done = 0;
    while (n && u->left) {
        struct iov *v = &u->v[u->i]; u64 m = MIN(v->len - u->off, n), a = v->base + u->off, bad = 0;
        if (!m) { u->i++; u->off = 0; continue; }
        void *d = in ? (char *)k + done : (void *)a; const void *s = in ? (void *)a : (char *)k + done;
        if (u->kern) memcpy(d, s, m); else { c->nofault = 1; bad = raw_copy(d, s, m); c->nofault = 0; }
        m -= bad; done += m; n -= m; u->left -= m; u->off += m;
        if (bad) break;
    }
    return (long)done;
}
static int touch(u64 a, int w) {
    struct mm *m = cur->mm; if (!uok(a, 1)) return -EFAULT;
    if (fault_quick(m, a, w, 0)) return 0;
    int big = bkl_mine(); if (!big) { bkl_lock(); cur->tail = 1; }
    int e = mm_fault(m, a, w, 0); if (!big) bkl_unlock(); return e;
}
int uio_ready(struct uio *u, u64 n, int in) {
    // The copy moves 8 bytes at a time, so the page that's missing can be the one after.
    n = MAX(n, 8u);
    for (int i = u->i; i < u->n && n; i++) {
        u64 o = i == u->i ? u->off : 0, m = MIN(u->v[i].len - o, n), a = u->v[i].base + o; if (!m) continue;
        for (u64 p = a; p < a + m; p = (p & ~4095ull) + PG_SZ) if (touch(p, !in)) return -EFAULT;
        n -= m;
    }
    return 0;
}
long uio_zero(struct uio *u, u64 n) { return uio_go(u, 0, n, 2); }
