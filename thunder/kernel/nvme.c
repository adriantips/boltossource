// NVMe drives. They can do dozens of things at once, so nobody waits in line: every trip gets a seat number, and the drive calls out who's back.
#include "disk.h"
#include "report.h"
#include "hw.h"
#include "dma.h"
#define NCTL 8
#define SEATS 256                                                   // 64 for each part of a drive, should it have several
enum { FLUSHIT, WRITEIT, READIT };                                  // what it calls them
struct que { volatile u32 *sq, *cq, *sdb, *cdb; u64 sqpa, cqpa; u32 n, tail, head, turn; };
struct part { struct nvme *v; u32 id, sh; u64 free; struct bdev *w; };
struct nvme {
    struct pci_dev pd; volatile u32 *r; u64 cap; int no, irq, np, down, cache, most; u32 nirq, lost; u8 *me; struct slock ask; struct que adm, io;
    struct part p[4]; struct { struct trip *t; u64 *list, pa; } s[SEATS]; char model[41], fw[9];
};
static struct nvme *ctl[NCTL]; static int nctl;

static int que_new(struct nvme *v, struct que *q, u32 id, u32 n) {
    struct dma_buf a, b; if (dma_alloc(n * 64, &a) || dma_alloc(n * 16, &b)) return -1;
    u32 step = 1u << (v->cap >> 32 & 15); q->sq = a.virt; q->cq = b.virt; q->sqpa = a.phys; q->cqpa = b.phys; q->n = n; q->sdb = v->r + 0x400 + 2 * id * step; q->cdb = q->sdb + step; return 0;
}
static void que_wipe(struct que *q) { memset((void *)q->sq, 0, q->n * 64); memset((void *)q->cq, 0, q->n * 16); q->tail = q->head = 0; q->turn = 1; }
static void put(struct que *q, const u32 *c) { volatile u32 *e = q->sq + q->tail * 16; for (int i = 0; i < 16; i++) e[i] = c[i]; if (++q->tail == q->n) q->tail = 0; __asm__ volatile("sfence" ::: "memory"); *q->sdb = q->tail; }
static int till(volatile u32 *r, u32 mask, u32 want, u64 ms) { u64 end = now_ns() + ms * 1000000; for (;;) { int late = now_ns() > end; if ((*r & mask) == want) return 1; if (late) return 0; sleep_for(200000); } }
// Questions about the drive itself. One at a time, and we wait for the answer.
static int ask(struct nvme *v, u32 *c, u32 *res) {
    slock(&v->ask); struct que *q = &v->adm; c[0] |= (q->tail + 1) << 16; put(q, c);
    volatile u32 *a = q->cq + q->head * 4; u64 t0 = now_ns(); int e = -1;
    for (;;) { u64 t = now_ns() - t0; u32 d = a[3]; if ((d >> 16 & 1) == q->turn) { e = (int)(d >> 17 & 0x7FF); if (res) *res = a[0]; if (++q->head == q->n) q->head = 0, q->turn ^= 1; *q->cdb = q->head; break; } if (t > 5000000000ull) break; if (t < 50000) { IO_OPEN(); cpu_pause(); IO_CLOSE(); } else sleep_for(100000); }
    if (e < 0) kprintf("[nvme] no answer to question %x\n", c[0] & 255);
    sunlock(&v->ask); return e;
}
static int page(struct nvme *v, u32 op, u32 ns, u32 c10, u64 pa) { u32 c[16] = { op, ns }; c[6] = (u32)pa; c[7] = (u32)(pa >> 32); c[10] = c10; return ask(v, c, 0); }
// From nothing to ready. Also how one that got stuck starts over.
static int start(struct nvme *v) {
    volatile u32 *r = v->r; u64 ms = MAX((v->cap >> 24 & 255) * 500, 5000ull);
    r[5] = 0; if (!till(&r[7], 1, 0, ms)) return -1;
    if (!v->irq) r[3] = ~0u;
    que_wipe(&v->adm); que_wipe(&v->io);
    r[9] = (v->adm.n - 1) << 16 | (v->adm.n - 1); r[10] = (u32)v->adm.sqpa; r[11] = (u32)(v->adm.sqpa >> 32); r[12] = (u32)v->adm.cqpa; r[13] = (u32)(v->adm.cqpa >> 32);
    r[5] = 6 << 16 | 4 << 20 | 1; u64 end = now_ns() + ms * 1000000; while (!(r[7] & 1)) { if (r[7] & 2 || now_ns() > end) return -1; sleep_for(200000); }
    u32 f[16] = { 9 }; f[10] = 7; ask(v, f, 0);                        // one line to it, one back
    u32 c[16] = { 5 }; c[6] = (u32)v->io.cqpa; c[7] = (u32)(v->io.cqpa >> 32); c[10] = (v->io.n - 1) << 16 | 1; c[11] = 1 | (v->irq ? 2 : 0); if (ask(v, c, 0)) return -1;
    u32 d[16] = { 1 }; d[6] = (u32)v->io.sqpa; d[7] = (u32)(v->io.sqpa >> 32); d[10] = (v->io.n - 1) << 16 | 1; d[11] = 1 << 16 | 1; return ask(v, d, 0) ? -1 : 0;
}

// ---- trips
static void send(struct nvme *v, struct trip *t, u32 k) {
    struct part *p = &v->p[k / 64]; u32 c[16] = { (t->how == FLUSH ? FLUSHIT : t->how ? WRITEIT : READIT) | k << 16, p->id };
    if (t->n) {
        u64 *l = v->s[k].list, a = V2P_DIRECT(t->va[0]), b = 0, x = t->lba >> p->sh; if (t->n == 2) b = V2P_DIRECT(t->va[1]); else if (t->n > 2) { for (int i = 1; i < t->n; i++) l[i - 1] = V2P_DIRECT(t->va[i]); b = v->s[k].pa; }
        c[6] = (u32)a; c[7] = (u32)(a >> 32); c[8] = (u32)b; c[9] = (u32)(b >> 32); c[10] = (u32)x; c[11] = (u32)(x >> 32); c[12] = (t->secs >> p->sh) - 1;
    }
    put(&v->io, c);
}
static int nv_go(struct bdev *w, struct trip *t) { struct part *p = w->drv; struct nvme *v = p->v; int i = __builtin_ctzll(p->free); u32 k = (u32)(p - v->p) * 64 + (u32)i; p->free &= p->free - 1; v->s[k].t = t; t->slot = (int)k; send(v, t, k); return 0; }
static void up(struct nvme *v, u32 k, int err) { struct trip *t = v->s[k].t; v->s[k].t = 0; v->p[k / 64].free |= 1ull << (k & 63); trip_back(t, err); }
static void look(struct nvme *v) {
    struct que *q = &v->io; int any = 0; if (v->down) return;
    for (;;) {
        u32 d = q->cq[q->head * 4 + 3], k = d & 0xFFFF, st = d >> 17; if ((d >> 16 & 1) != q->turn) break;
        if (++q->head == q->n) q->head = 0, q->turn ^= 1; any = 1;
        if (k >= SEATS || !v->s[k].t) { if (!v->lost++) kprintf("[nvme] it's done with something nobody asked for (%x)\n", k); continue; }
        if (st && !(st >> 14 & 1) && v->s[k].t->tries++ < 3) { send(v, v->s[k].t, k); continue; }      // it says trying again could help
        static int said; if (st && v->s[k].t->how != FLUSH && said++ < 40) kprintf("[nvme] %s says %x\n", v->p[k / 64].w->name, st & 0x7FF);
        up(v, k, (int)st);
    }
    if (any) *q->cdb = q->head;
}
static void nv_look(struct bdev *w) { look(((struct part *)w->drv)->v); }
static void rang(struct registers *r) { for (int i = 0; i < nctl; i++) if (ctl[i]->irq == (int)r->int_no) { struct nvme *v = ctl[i]; for (int k = 0; k < v->np; k++) if (v->p[k].w) v->p[k].w->nirq++; look(v); } }
static void nv_help(struct bdev *w) {
    struct nvme *v = ((struct part *)w->drv)->v; look(v); if (!w->fly) return;
    kprintf("[nvme] %s stopped answering (%x), so it starts over\n", w->name, v->r[7]); v->down = 1; for (int i = 0; i < v->np; i++) if (v->p[i].w) v->p[i].w->hurt = 1;
    int bad = v->r[7] == ~0u || start(v); v->down = 0; if (bad) kprintf("[nvme] %s is gone for good\n", w->name);
    for (u32 k = 0; k < SEATS; k++) if (v->s[k].t) { if (bad || v->s[k].t->tries++ > 1) up(v, k, -EIO); else send(v, v->s[k].t, k); }
    for (int i = 0; i < v->np; i++) if (v->p[i].w && v->p[i].w != w) { v->p[i].w->hurt = 0; v->p[i].w->dead |= bad; wq_wake(&v->p[i].w->room, 1); } w->dead |= bad;
}
static void nv_meet(struct bdev *w) { struct part *p = w->drv; p->w = w; w->most = p->v->most; w->deep = MAX((int)MIN(p->v->io.n, 64u) - 4, 1); w->poll = !p->v->irq; }
const struct dops nvme_ops = { .max = 256, .patience = 10, .meet = nv_meet, .go = nv_go, .look = nv_look, .help = nv_help };

// ---- getting to know it
static void words(char *o, const u8 *s, int n) { int k = 0; for (; k < n; k++) o[k] = s[k] < 32 || s[k] > 126 ? ' ' : (char)s[k]; while (k && o[k - 1] == ' ') k--; o[k] = 0; }
static int nope(struct blkdev *b, u64 l, u32 n, void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int nopew(struct blkdev *b, u64 l, u32 n, const void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int yes(struct blkdev *b) { (void)b; return 0; }
static void one(struct pci_dev *pd) {
    struct pci_bar bar; struct dma_buf id; if (pci_bar(pd, 0, &bar) || !bar.is_mmio || !pci_map_bar(&bar) || dma_alloc(4096, &id)) { kprintf("[nvme] can't reach it\n"); return; }
    struct nvme *v = kzalloc(sizeof *v); v->pd = *pd; v->r = bar.virt; v->no = nctl; v->me = id.virt; pci_enable_bus_master(pd); v->cap = v->r[0] | (u64)v->r[1] << 32;
    if (v->r[7] == ~0u || (v->cap >> 48 & 15)) { kprintf("[nvme] %04x:%04x is asleep, or speaks another dialect\n", pd->vendor, pd->device); return; }
    ctl[nctl++] = v; v->irq = msi_new(rang); if (!v->irq || pci_msi_enable(pd, (u8)v->irq)) { v->irq = 0; pci_write16(pd, 4, pci_read16(pd, 4) | 0x400); }
    u32 n = MIN((u32)(v->cap & 0xFFFF) + 1, (u32)SEATS); if (que_new(v, &v->adm, 0, 16) || que_new(v, &v->io, 1, n) || start(v) || page(v, 6, 0, 1, id.phys)) { kprintf("[nvme] %04x:%04x won't start (%x)\n", pd->vendor, pd->device, v->r[7]); v->down = 1; return; }
    const u8 *d = id.virt; words(v->model, d + 24, 40); words(v->fw, d + 64, 8); if (!v->model[0]) strcpy(v->model, "NVMe disk"); v->most = d[77] && d[77] < 8 ? 1 << d[77] : 256; v->cache = d[525] & 1; u32 nn = *(const u32 *)(d + 516);
    for (u32 ns = 1; ns <= nn && ns <= 16 && v->np < (n >= SEATS ? 4 : 1); ns++) {
        memset(id.virt, 0, 4096); if (page(v, 6, ns, 0, id.phys) || !*(const u64 *)d) continue;
        u32 f = *(const u32 *)(d + 128 + (d[26] & 15) * 4), sh = f >> 16 & 255; if (f & 0xFFFF || sh < 9 || sh > 12) { kprintf("[nvme] %s: sectors of %u bytes and %u more. Can't do that\n", v->model, 1u << sh, f & 0xFFFF); continue; }
        struct part *p = &v->p[v->np]; int base = v->np++ * 64; p->v = v; p->id = ns; p->sh = sh - 9; p->free = n >= 64 ? ~0ull : (1ull << n) - 1;
        for (int i = 0; i < 64; i++) { struct page *g = alloc_pages(0, 0); if (!g) return; v->s[base + i].list = pg_va(g); v->s[base + i].pa = pg_pa(g); }
        blkdev_t b = { .sectors = *(const u64 *)d, .sector_size = 1u << sh, .is_ssd = 1, .drv = p, .read = nope, .write = nopew, .flush = v->cache ? yes : 0 }; snprintf(b.name, 16, "nvme%dn%u", v->no, ns); strlcpy(b.model, v->model, 48); blk_register(&b);
        kprintf("[nvme] %s, %lu MB in blocks of %u, %d pages in one go, %s\n", v->model, b.sectors * b.sector_size >> 20, b.sector_size, v->most, v->irq ? "it calls us" : "we call it");
    }
}
void nvme_init(void) { struct pci_dev d; for (int i = 0; nctl < NCTL && pci_nth(1, 8, i, &d); i++) one(&d); }
void nvme_tell(void) {
    for (int i = 0; i < nctl; i++) {
        struct nvme *v = ctl[i]; say("nvme%d: %s, firmware %s, version %x, cap %016lx, status %x, %s, %d pages in one go%s\n", i, v->model, v->fw, v->r[2], v->cap, v->r[7], v->irq ? "interrupts" : "no interrupts", v->most, v->cache ? ", has a cache" : "");
        struct dma_buf id; if (v->down || dma_alloc(4096, &id)) continue; const u8 *d = id.virt;
        if (!page(v, 6, 0, 1, id.phys)) { say("  queues %02x%02x, can do %02x%02x\n", d[512], d[513], d[521], d[520]); for (int k = 0; k <= d[263] && k < 6; k++) { const u8 *p = d + 2048 + k * 32; say("  power state %d: %u cW%s, in %u us, out %u us\n", k, p[0] | p[1] << 8, p[3] & 2 ? " asleep" : "", *(const u32 *)(p + 4), *(const u32 *)(p + 8)); } }
        for (int k = 0; k < v->np; k++) { memset(id.virt, 0, 4096); if (!page(v, 6, v->p[k].id, 0, id.phys)) for (int m = 0; m <= d[25] && m < 16; m++) { u32 f = *(const u32 *)(d + 128 + m * 4); say("  can use blocks of %u%s\n", 1u << (f >> 16 & 255), (d[26] & 15) == m ? ", does" : ""); } }
        memset(id.virt, 0, 4096); if (!page(v, 2, ~0u, 127u << 16 | 2, id.phys)) say("  warnings %02x, %d degrees, %u%% used up, %lu bad blocks\n", d[0], (d[1] | d[2] << 8) - 273, d[5], *(const u64 *)(d + 160));
        dma_free(&id);
    }
}
