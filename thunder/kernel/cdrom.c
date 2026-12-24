// CD and DVD drives, read only: on AHCI, and on the two old IDE cables. They look like any other disk, in 512-byte sectors.
#include "k.h"
#include "block.h"
#include "hw.h"
#include "io.h"
#include "timeout.h"
#include "dma.h"

struct cd { int ide, slave; u16 io, ctl; volatile u32 *r; struct dma_buf cl, fb, ct, buf; u64 cap; };
static struct cd cds[4]; static int ncd;

static int ide_wait(struct cd *c, u8 want, u64 us) { u64 end = now_us() + us; do { u8 s = inb(c->io + 7); if (!(s & 0x80)) { if (s & 1) return -1; if ((s & want) == want) return 0; } cpu_pause(); } while (now_us() < end); return -1; }
static int ide_pkt(struct cd *c, const u8 *p, u32 n) {
    outb(c->io + 6, (u8)(0xA0 | c->slave << 4)); for (int i = 0; i < 4; i++) inb(c->ctl); if (ide_wait(c, 0, 2000000)) return -1;
    outb(c->io + 1, 0); outb(c->io + 4, 2048 & 255); outb(c->io + 5, 2048 >> 8); outb(c->io + 7, 0xA0); if (ide_wait(c, 8, 2000000)) return -1;
    for (int i = 0; i < 6; i++) outw(c->io, ((const u16 *)p)[i]);
    u32 at = 0; while (at < n) { if (ide_wait(c, 8, 10000000)) return -1; u32 k = inb(c->io + 4) | (u32)inb(c->io + 5) << 8; for (u32 i = 0; i < k; i += 2) { u16 v = inw(c->io); if (at + i < n) *(u16 *)((u8 *)c->buf.virt + at + i) = v; } at += k; if (!k) return -1; }
    return ide_wait(c, 0, 10000000);
}
static int sata_pkt(struct cd *c, const u8 *p, u32 n) {
    volatile u32 *h = c->cl.virt; u8 *t = c->ct.virt; memset(t, 0, 0x90); h[0] = 5 | 1 << 5 | (n ? 1 << 16 : 0); h[1] = 0; h[2] = (u32)c->ct.phys; h[3] = (u32)(c->ct.phys >> 32);
    t[0] = 0x27; t[1] = 0x80; t[2] = 0xA0; t[3] = 1; t[5] = 0; t[6] = 8; memcpy(t + 0x40, p, 12);
    if (n) { u32 *d = (u32 *)(t + 0x80); d[0] = (u32)c->buf.phys; d[1] = (u32)(c->buf.phys >> 32); d[3] = n - 1; }
    u64 end = now_us() + 2000000; while (c->r[8] & 0x88 && now_us() < end) cpu_pause();
    c->r[4] = ~0u; c->r[14] = 1; end = now_us() + 15000000;
    while (now_us() < end) { if (!(c->r[14] & 1)) return c->r[8] & 1 ? -1 : 0; if (c->r[4] >> 30 & 1) break; cpu_pause(); }
    c->r[6] &= ~1u; end = now_us() + 500000; while (c->r[6] >> 15 & 1 && now_us() < end) cpu_pause(); c->r[12] = ~0u; c->r[6] |= 1; return -1;      // clear the error, start the port again
}
static int pkt(struct cd *c, const u8 *p, u32 n) { return c->ide ? ide_pkt(c, p, n) : sata_pkt(c, p, n); }
static int rd(blkdev_t *b, u64 lba, u32 cnt, void *out) {
    struct cd *c = b->drv; u8 *o = out;
    while (cnt) {
        u32 s = (u32)(lba >> 2), skip = (u32)(lba & 3), n = MIN((skip + cnt + 3) / 4, 16u), got = MIN(n * 4 - skip, cnt); u8 p[12] = { 0x28, 0, (u8)(s >> 24), (u8)(s >> 16), (u8)(s >> 8), (u8)s, 0, 0, (u8)n }; int e = -1;
        for (int t = 0; t < 4 && e; t++) e = pkt(c, p, n * 2048);
        if (e) return -1;
        memcpy(o, (u8 *)c->buf.virt + skip * 512, got * 512); o += got * 512; lba += got; cnt -= got;
    }
    return 0;
}
static void add(struct cd *c) {
    u8 p[12] = { 0 }; int ok = 0; for (int t = 0; t < 8 && !ok; t++) { ok = !pkt(c, p, 0); if (!ok) { u8 q[12] = { 3, 0, 0, 0, 18 }; pkt(c, q, 18); u64 e = now_us() + 100000; while (now_us() < e) cpu_pause(); } }
    p[0] = 0x25; if (!ok || pkt(c, p, 8)) return;      // empty tray
    u8 *b = c->buf.virt; c->cap = ((u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]) + 1ull;
    blkdev_t d = { .sectors = c->cap * 4, .sector_size = 512, .drv = c, .read = rd }; snprintf(d.name, 16, "sr%d", ncd++); strlcpy(d.model, "CD/DVD drive", 48); blk_register(&d);
}
int cd_init(void) {
    struct pci_dev pd; struct pci_bar bar;
    if (pci_find_by_class(1, 6, &pd) && !pci_bar(&pd, 5, &bar) && bar.is_mmio && pci_map_bar(&bar)) {
        volatile u32 *h = bar.virt; u32 pi = h[3];
        for (int i = 0; i < 32 && ncd < 4; i++) {
            volatile u32 *r = h + (0x100 + i * 0x80) / 4; if (!(pi >> i & 1) || (r[10] & 15) != 3 || r[9] != 0xEB140101) continue;
            struct cd *c = &cds[ncd]; c->r = r; if (dma_alloc(1024, &c->cl) || dma_alloc(4096, &c->fb) || dma_alloc(4096, &c->ct) || dma_alloc(32768, &c->buf)) return ncd;
            r[6] &= ~0x11u; u64 e = now_us() + 500000; while (r[6] & 0xC000 && now_us() < e) cpu_pause();
            r[0] = (u32)c->cl.phys; r[1] = (u32)(c->cl.phys >> 32); r[2] = (u32)c->fb.phys; r[3] = (u32)(c->fb.phys >> 32); r[12] = ~0u; r[5] = 0; r[6] |= 0x10; r[6] |= 1; add(c);
        }
    }
    for (int k = 0; k < 4 && ncd < 4; k++) {
        struct cd *c = &cds[ncd]; memset(c, 0, sizeof *c); c->ide = 1; c->slave = k & 1; c->io = k < 2 ? 0x1F0 : 0x170; c->ctl = (u16)(c->io + 0x206); if (inb(c->io + 7) == 0xFF) continue;
        outb(c->io + 6, (u8)(0xA0 | c->slave << 4)); for (int i = 0; i < 5; i++) inb(c->ctl);
        outb(c->ctl, 2); outb(c->io + 7, 0xA1); if (!inb(c->io + 7) || ide_wait(c, 8, 300000)) continue;
        for (int i = 0; i < 256; i++) inw(c->io);
        if (dma_alloc(32768, &c->buf)) return ncd;
        add(c);
    }
    return ncd;
}
