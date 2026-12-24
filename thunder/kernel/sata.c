// SATA disks. A good one takes 32 orders at once and picks the best way round by itself (NCQ). Old ones get them one after the other.
#include "disk.h"
#include "report.h"
#include "hw.h"
#include "dma.h"
#define NHBA 8
#define ROW 120                                                     // pages in one go, so an order's list fits in 2 KB
enum { CLB, CLBU, FB, FBU, IS, IE, CMD, TFD = 8, SIG, SSTS, SCTL, SERR, SACT, CI };      // a port's registers
enum { ST = 1, SUD = 2, POD = 4, CLO = 8, FRE = 16, FR = 1 << 14, CR = 1 << 15 };
enum { IDENT = 0xEC, READ_EXT = 0x25, WRITE_EXT = 0x35, READ_NCQ = 0x60, WRITE_NCQ = 0x61, FLUSH_EXT = 0xEA, FLUSH_OLD = 0xE7, READ_LOG = 0x2F };
#define BAD 0x78000010u                                             // interrupts that mean trouble
struct hba { struct pci_dev pd; volatile u32 *r; u32 cap; int no, irq; struct port *p[32]; };
struct port {
    struct hba *h; volatile u32 *r; int no, ncq, deep, down, ss, old, nbad, said; u32 busy, free; struct trip *t[32]; u32 *hd; u8 *tab, *box[4]; u64 hdpa, tabpa, fbpa, boxpa[4], sectors;      // box: for controllers that can't reach all of the memory
    struct bdev *w; u16 id[256]; char model[41], fw[9]; struct dma_buf tmp;
};
static struct hba *hba[NHBA]; static int nhba;

static int till(volatile u32 *r, u32 mask, u32 want, u64 ms) { u64 t0 = now_ns(); for (;;) { u64 t = now_ns() - t0; if ((*r & mask) == want) return 1; if (t > ms * 1000000) return 0; if (t < 20000) cpu_pause(); else sleep_for(100000); } }
static int stop(struct port *p) { p->r[CMD] &= ~(u32)ST; int ok = till(&p->r[CMD], CR, 0, 600); p->r[CMD] &= ~(u32)FRE; return till(&p->r[CMD], FR, 0, 600) && ok; }
static void go(struct port *p) { p->r[SERR] = ~0u; p->r[IS] = ~0u; p->r[CMD] |= FRE; p->r[CMD] |= ST; }
// Hang up and dial again.
static int redial(struct port *p) {
    p->r[SCTL] = (p->r[SCTL] & ~0xFu) | 1; sleep_for(1500000); p->r[SCTL] &= ~0xFu;
    if (!till(&p->r[SSTS], 15, 3, 2000)) return 0; p->r[SERR] = ~0u; p->r[CMD] |= FRE; till(&p->r[TFD], 0x88, 0, 30000); return 1;      // it says hello in a letter, and those only arrive with FRE
}

// ---- orders
static void order(struct port *p, int s, u8 cmd, u64 lba, u32 cnt, int ncq) {
    u8 *t = p->tab + s * 2048; memset(t, 0, 64); t[0] = 0x27; t[1] = 0x80; t[2] = cmd; t[7] = 0x40;
    t[4] = (u8)lba; t[5] = (u8)(lba >> 8); t[6] = (u8)(lba >> 16); t[8] = (u8)(lba >> 24); t[9] = (u8)(lba >> 32); t[10] = (u8)(lba >> 40);
    if (p->old) { t[7] = (u8)(0xE0 | (lba >> 24 & 15)); t[8] = 0; }
    if (ncq) { t[3] = (u8)cnt; t[11] = (u8)(cnt >> 8); t[12] = (u8)(s << 3); } else { t[12] = (u8)cnt; t[13] = (u8)(cnt >> 8); }
}
static void head(struct port *p, int s, int np, int wr) { u32 *h = p->hd + s * 8; u64 a = p->tabpa + (u64)s * 2048; h[1] = 0; h[2] = (u32)a; h[3] = (u32)(a >> 32); __asm__ volatile("" ::: "memory"); h[0] = 5 | (wr ? 64u : 0) | (u32)np << 16; }
static void list(struct port *p, int s, int i, u64 pa, u32 n) { u32 *d = (u32 *)(p->tab + s * 2048 + 128) + i * 4; d[0] = (u32)pa; d[1] = (u32)(pa >> 32); d[2] = 0; d[3] = n - 1; }
static void fire(struct port *p, struct trip *t, int s, int ncq) {
    int wr = t->how == WRITE, np = t->n; u32 left = t->secs * 512, cnt = t->secs >> p->ss;
    if (t->how == FLUSH) order(p, s, p->id[83] >> 13 & 1 ? FLUSH_EXT : FLUSH_OLD, 0, 0, 0);
    else if (p->box[0]) { if (wr) for (int i = 0; i < t->n; i++) copy_page(p->box[s] + i * 4096, t->va[i]); list(p, s, 0, p->boxpa[s], left); np = 1; }
    else for (int i = 0; i < t->n; i++, left -= 4096) list(p, s, i, V2P_DIRECT(t->va[i]), MIN(left, 4096u));
    if (t->how != FLUSH) order(p, s, ncq ? wr ? WRITE_NCQ : READ_NCQ : p->old ? wr ? 0xCA : 0xC8 : wr ? WRITE_EXT : READ_EXT, t->lba >> p->ss, cnt, ncq);
    head(p, s, np, wr); __asm__ volatile("sfence" ::: "memory"); if (ncq) p->r[SACT] = 1u << s; p->r[CI] = 1u << s;
}
static int sa_go(struct bdev *w, struct trip *t) { struct port *p = w->drv; int s = __builtin_ctz(p->free); p->free &= p->free - 1; p->busy |= 1u << s; p->t[s] = t; t->slot = s; fire(p, t, s, p->ncq && t->how != FLUSH); return 0; }
static void done(struct port *p, int s, int err) {
    struct trip *t = p->t[s]; p->t[s] = 0; p->busy &= ~(1u << s); p->free |= 1u << s;
    if (!err && p->box[0] && t->how == READ) for (int i = 0; i < t->n; i++) memcpy(t->va[i], p->box[s] + i * 4096, MIN((t->secs - (u32)i * 8) * 512, 4096u));
    trip_back(t, err);
}
static void look(struct port *p) {
    u32 is = p->r[IS]; if (is) p->r[IS] = is; if (p->down) return;
    if (is & BAD) { p->down = 1; if (p->w) disk_hurt(p->w); return; }       // somebody with time has to look into that
    for (u32 got = p->busy & ~(p->r[CI] | p->r[SACT]); got; got &= got - 1) done(p, __builtin_ctz(got), 0);
}
static void sa_look(struct bdev *w) { look(w->drv); }
static void rang(struct registers *r) {
    for (int i = 0; i < nhba; i++) { struct hba *h = hba[i]; if (h->irq != (int)r->int_no) continue;
        for (u32 is, go = 0; go < 8 && (is = h->r[2]); go++) { for (u32 m = is; m; m &= m - 1) { int k = __builtin_ctz(m); struct port *p = h->p[k]; if (!p) { volatile u32 *q = h->r + 64 + k * 32; q[IS] = q[IS]; continue; } if (p->w) p->w->nirq++; look(p); } h->r[2] = is; } }
}
// One order, alone, and we stay until it's done. For getting to know a disk, and for finding out which of the last ones went wrong.
static int alone(struct port *p, int s, u64 ms) {
    u32 b = 1u << s; u64 t0 = now_ns();
    for (;;) { u64 t = now_ns() - t0; u32 is = p->r[IS]; if (is & BAD) return -1; if (!(p->r[CI] & b)) return p->r[TFD] & 1 ? -1 : 0; if (t > ms * 1000000) return -1; if (t < 30000) cpu_pause(); else sleep_for(100000); }
}
static int say_it(struct port *p, u8 cmd, u64 lba, u32 cnt, u32 bytes) { if (bytes) list(p, 0, 0, p->tmp.phys, bytes); order(p, 0, cmd, lba, cnt, 0); head(p, 0, bytes ? 1 : 0, 0); __asm__ volatile("sfence" ::: "memory"); p->r[CI] = 1; int e = alone(p, 0, 15000); p->r[IS] = ~0u; return e; }
static int again(struct port *p) { int ok = stop(p); if (!ok || p->r[TFD] & 0x88 || (p->r[SSTS] & 15) != 3) { if (p->h->cap >> 24 & 1) { p->r[CMD] |= CLO; till(&p->r[CMD], CLO, 0, 500); } if (!redial(p)) return 0; } go(p); return 1; }
static void sa_help(struct bdev *w) {
    struct port *p = w->drv; p->down = 1; u32 sact = p->r[SACT], ci = p->r[CI], cmd = p->r[CMD], tfd = p->r[TFD], serr = p->r[SERR]; int bad = -1, q = p->ncq && !(p->busy && w->hold);
    if (!q && tfd & 1) bad = cmd >> 8 & 31;                          // it says which one it was at
    for (u32 got = p->busy & ~(ci | sact); got; got &= got - 1) { int s = __builtin_ctz(got); if (s != bad) done(p, s, 0); }
    if (p->busy && p->said++ < 20) kprintf("[sata] %s: trouble (status %x, link %x, errors %x, %d on their way)\n", w->name, tfd, p->r[SSTS], serr, __builtin_popcount(p->busy));
    if (!again(p)) { kprintf("[sata] %s is gone\n", w->name); w->dead = 1; for (u32 b = p->busy; b; b &= b - 1) done(p, __builtin_ctz(b), -EIO); p->down = 0; return; }
    u32 todo = p->busy; struct trip *t; int odd = q && tfd & 1;
    if (q && tfd & 1) {      // it won't take anything new before we've asked what went wrong
        if (say_it(p, READ_LOG, 16, 1, 512)) again(p);
    }
    for (; todo; todo &= todo - 1) {
        int s = __builtin_ctz(todo), e = -1; t = p->t[s]; for (int go = 0; go < 3 && e; go++) { fire(p, t, s, 0); e = alone(p, s, 40000); if (e) { odd = 0; if (p->r[TFD] >> 8 & 64) go = 1 + go; } p->r[IS] = ~0u; if (e && !again(p)) break; }      // 64: it can't read that spot, and it did try
        done(p, s, e);
    }
    if (odd && ++p->nbad == 6) { p->ncq = 0; kprintf("[sata] %s keeps losing count, from now on it gets them in order\n", w->name); }      // nothing was wrong with any of them
    p->down = 0;
}
static void sa_meet(struct bdev *w) { struct port *p = w->drv; p->w = w; w->deep = p->deep; w->most = p->box[0] || p->old ? 32 : ROW; w->poll = !p->h->irq; }
const struct dops sata_ops = { .max = ROW, .patience = 35, .alone = 1, .meet = sa_meet, .go = sa_go, .look = sa_look, .help = sa_help };

// ---- getting to know them
static void words(char *o, const u16 *w, int n) { for (int i = 0; i < n; i++) { o[i * 2] = (char)(w[i] >> 8); o[i * 2 + 1] = (char)w[i]; } n *= 2; o[n] = 0; while (n && (o[n - 1] == ' ' || !o[n - 1])) o[--n] = 0; for (char *c = o; *c; c++) if (*c < 32 || *c > 126) *c = ' '; }
static int nope(struct blkdev *b, u64 l, u32 n, void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int nopew(struct blkdev *b, u64 l, u32 n, const void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int yes(struct blkdev *b) { (void)b; return 0; }
static void disk(struct port *p) {
    struct dma_buf a, b; struct hba *h = p->h; int slots = (int)(h->cap >> 8 & 31) + 1, wide = h->cap >> 31; stop(p);
    if (dma_alloc(4096, &a) || dma_alloc(65536, &b) || dma_alloc(4096, &p->tmp)) return;
    p->hd = a.virt; p->hdpa = a.phys; p->fbpa = a.phys + 1024; p->tab = b.virt; p->tabpa = b.phys; p->free = slots == 32 ? ~0u : (1u << slots) - 1;
    p->r[CLB] = (u32)p->hdpa; p->r[CLBU] = (u32)(p->hdpa >> 32); p->r[FB] = (u32)p->fbpa; p->r[FBU] = (u32)(p->fbpa >> 32); p->r[IE] = 0; go(p);
    if (say_it(p, IDENT, 0, 0, 512) && (!again(p) || say_it(p, IDENT, 0, 0, 512))) { kprintf("[sata] port %d has something on it that won't say what it is\n", p->no); return; }
    memcpy(p->id, p->tmp.virt, 512); const u16 *w = p->id; words(p->model, w + 27, 20); words(p->fw, w + 23, 4);
    p->sectors = *(const u64 *)(w + 100) & 0xFFFFFFFFFFFFull; p->old = !(w[83] >> 10 & 1); if (p->old || !p->sectors) p->sectors = *(const u32 *)(w + 60); u32 big = (w[106] >> 14) == 1 && w[106] >> 12 & 1 ? *(const u32 *)(w + 117) * 2 : 512; while (512u << p->ss < big) p->ss++;
    p->ncq = h->cap >> 30 & 1 && w[76] != 0xFFFF && w[76] >> 8 & 1; p->deep = p->ncq ? MIN(slots, (w[75] & 31) + 1) : MIN(slots, 8);
    if (!wide) { p->deep = MIN(p->deep, 4); for (int i = 0; i < p->deep; i++) { struct dma_buf x; if (dma_alloc(131072, &x)) return; p->box[i] = x.virt; p->boxpa[i] = x.phys; } }
    p->r[IS] = ~0u; h->r[2] = 1u << p->no; p->r[IE] = h->irq ? BAD | 15 : 0; h->p[p->no] = p; int sd_letter(void);
    blkdev_t d = { .sectors = p->sectors, .sector_size = big, .is_ssd = w[217] == 1, .drv = p, .read = nope, .write = nopew, .flush = w[85] >> 5 & 1 ? yes : 0 }; snprintf(d.name, 16, "sd%c", 'a' + sd_letter()); strlcpy(d.model, p->model[0] ? p->model : "SATA disk", 48); blk_register(&d);
    kprintf("[sata] port %d: %s, %lu MB%s, %d at once, %s\n", p->no, p->model, p->sectors * big >> 20, w[217] == 1 ? "" : ", it spins", p->deep, h->irq ? "it calls us" : "we call it");
}
static void one(struct pci_dev *pd) {
    struct pci_bar bar; if (pci_bar(pd, 5, &bar) || !bar.is_mmio || !pci_map_bar(&bar)) { kprintf("[sata] can't reach the controller\n"); return; }
    struct hba *h = kzalloc(sizeof *h); h->pd = *pd; h->r = bar.virt; h->no = nhba; hba[nhba++] = h; pci_enable_bus_master(pd); h->r[1] |= 1u << 31; h->cap = h->r[0];
    if (h->r[9] & 1 && h->r[10] & 1) { h->r[10] |= 2; till(&h->r[10], 1, 0, 100); till(&h->r[10], 16, 0, 2000); }      // the BIOS lets go
    static struct dma_buf fis; if (!fis.virt && dma_alloc(8192, &fis)) return;
    u32 have = h->r[3], cold = 0; static struct port tmp[32]; memset(tmp, 0, sizeof tmp);
    for (int i = 0; i < 32; i++) if (have >> i & 1) { struct port *p = &tmp[i]; p->h = h; p->no = i; p->r = h->r + 64 + i * 32; p->r[IE] = 0; stop(p); if ((p->r[SSTS] & 15) != 3 || p->r[SIG] == ~0u) cold |= 1u << i; }
    // A PC in a hurry only wakes the drive it boots from. The rest still have to be told to spin up and say what they are.
    // All of them at once, because an empty one takes just as long to answer.
    for (int i = 0; i < 32; i++) if (cold >> i & 1) { struct port *p = &tmp[i]; u64 a = fis.phys + (u64)i * 256; p->r[FB] = (u32)a; p->r[FBU] = (u32)(a >> 32); p->r[SERR] = ~0u; p->r[CMD] |= FRE | SUD | POD; p->r[SCTL] = (p->r[SCTL] & ~0xFu) | 1; }
    if (cold) { sleep_for(1500000); for (int i = 0; i < 32; i++) if (cold >> i & 1) tmp[i].r[SCTL] &= ~0xFu; sleep_for(20000000); }
    h->irq = msi_new(rang); if (!h->irq || pci_msi_enable(pd, (u8)h->irq)) { h->irq = 0; pci_write16(pd, 4, pci_read16(pd, 4) | 0x400); }
    h->r[2] = ~0u; if (h->irq) h->r[1] |= 2;
    for (int i = 0; i < 32; i++) if (have >> i & 1) {
        struct port *p = &tmp[i]; if (!(p->r[SSTS] & 15) || !till(&p->r[SSTS], 15, 3, 1000)) continue;
        if (p->r[SIG] == ~0u) { p->r[SERR] = ~0u; till(&p->r[TFD], 0x88, 0, 10000); }         // platters take a while to get going
        if (p->r[SIG] == 0x101) { struct port *n = kmalloc(sizeof *n); *n = *p; disk(n); }
    }
}
// Some PCs come with the disks set to "RAID". On Intel's that's the same controller under another name.
void ahci_init(void) { struct pci_dev d; for (int i = 0; nhba < NHBA && pci_nth(1, 6, i, &d); i++) one(&d); for (int i = 0; nhba < NHBA && pci_nth(1, 4, i, &d); i++) if (d.vendor == 0x8086) { kprintf("[sata] the BIOS calls the disks RAID. If one is missing, set them to AHCI in there\n"); one(&d); } }
void sata_tell(void) {
    for (int i = 0; i < nhba; i++) {
        struct hba *h = hba[i]; say("sata %d: cap %08x %08x, version %x, ports %x, %s\n", i, h->cap, h->r[9], h->r[4], h->r[3], h->irq ? "interrupts" : "no interrupts");
        for (int k = 0; k < 32; k++) if (h->p[k]) { struct port *p = h->p[k]; const u16 *w = p->id; say("  port %d: %s, firmware %s, link %x, sata %04x, %d at once%s, turns %u, trim %u, sectors %04x, errors %x, trouble %d\n", k, p->model, p->fw, p->r[SSTS], w[76], p->deep, p->ncq ? " in any order" : "", w[217], w[169] & 1, w[106], p->r[SERR], p->nbad); }
    }
}
