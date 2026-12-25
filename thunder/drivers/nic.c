// The half of a network driver that's the same for every chip.
#include "nic.h"
struct nic *g_nics; int g_deaf;             // deaf: some card's interrupts never arrive, so the network thread looks more often
int msi_new(irq_handler_t h); void netif_drop(struct netif *n);
static int hot(void) { return cur != 0 && cur != cpu()->idle; }
void nap(int ms) { if (hot()) sleep_on(0, now_ns() + (u64)ms * 1000000); else delay_us((u64)ms * 1000); }
int until(struct nic *n, u32 a, u32 mask, u32 want, int ms) { u64 end = now_us() + (u64)ms * 1000; for (int i = 0;; i++) { if ((rl(n, a) & mask) == want) return 1; if (now_us() > end) return 0; if (i < 50) delay_us(10); else nap(1); } }
int  nic_ok(const u8 *m) { return !(m[0] & 1) && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]); }
void nic_made_up(u8 *m) { krand_bytes(m, 6); m[0] = (u8)((m[0] & ~1) | 2); }

// ---- the cable side
int mii_find(struct nic *n) { for (int i = 1; i <= 32; i++) { n->phy = i & 31; int v = n->mdr(n, 1); if (v > 0 && v != 0xFFFF && v != 0x7FFF) return 1; } n->phy = 1; return 0; }
// Say everything we can do and let both ends agree. If they already have, leave them to it.
int mii_go(struct nic *n) {
    int c = n->mdr(n, 0), s = n->mdr(n, 1); if (c < 0 || c == 0xFFFF) return -EIO;
    if (c & 0xC00) { n->mdw(n, 0, c & ~0xC00); nap(5); }
    int ad = 0xDE1, g = n->gig ? 0x300 : 0, have = n->mdr(n, 4) & 0xFE1, hg = n->gig ? n->mdr(n, 9) & 0x300 : 0;
    if (c & 0x1000 && !(c & 0xC00) && have == ad && hg == g && s & 0x24) return 0;
    n->mdw(n, 4, ad); if (n->gig) n->mdw(n, 9, (n->mdr(n, 9) & ~0x300) | g); n->mdw(n, 0, 0x1200); return 0;
}
void mii_look(struct nic *n) {
    n->mdr(n, 1); int s = n->mdr(n, 1), c = n->mdr(n, 0); n->mbps = 0; n->full = 0; if (s < 0 || s == 0xFFFF || !(s & 4)) return;
    if (!(c & 0x1000)) { n->mbps = c & 0x40 ? 1000 : c & 0x2000 ? 100 : 10; n->full = c >> 8 & 1; return; }
    if (!(s & 0x20)) return;
    int g = n->gig ? n->mdr(n, 9) << 2 & n->mdr(n, 10) & 0xC00 : 0, a = n->mdr(n, 4) & n->mdr(n, 5);
    if (g) { n->mbps = 1000; n->full = g >> 11 & 1; } else { n->mbps = a & 0x180 ? 100 : 10; n->full = a & 0x100 || (!(a & 0x80) && a & 0x40); }
}

// ---- in and out
void nic_in(struct nic *n, const u8 *p, int len) { if (len < 14 || len > 1518) n->nif.rx_dropped++; else netif_rx(&n->nif, p, (u16)len); }
static void reap(struct nic *n) { while (n->dp != n->wp && n->op->sent(n, n->dp % n->ntx)) { n->dp++; n->moved = now_ns(); } }
static int nic_send(struct netif *f, const void *p, uint16_t len) {
    struct nic *n = f->drv; if (!n->up || len < 14 || len > 1518) return -1;
    u32 most = n->ntx > 8 ? n->ntx - 2 : n->ntx;
    if (n->wp - n->dp >= most) { u64 end = now_us() + 1500; while (reap(n), n->wp - n->dp >= most) { if (now_us() > end) return -1; cpu_pause(); } }
    u32 i = n->wp % n->ntx, l = len; u8 *b = txb(n, i); memcpy(b, p, l); if (l < 60) { memset(b + l, 0, 60 - l); l = 60; }
    if (n->dp == n->wp) n->moved = now_ns();
    fence(); n->op->send(n, i, l); n->wp++; return 0;
}
static void starter(void *a) {
    struct nic *n = a;
    for (int i = 0; i < 3; i++) { n->op->stop(n); n->rp = n->wp = n->dp = 0; pci_enable_bus_master(&n->pd); if (!n->op->start(n)) { n->looked = 0; n->up = 1; net_kick(); return; } kprintf("[%s] %s didn't start\n", n->op->name, n->nif.name); nap(500 << i); }
    n->op->stop(n); n->dead = 1;
}
static void nic_poll(struct netif *f) {
    struct nic *n = f->drv; if (!n->up) return; u64 t = now_ns(), had = f->rx_packets;
    if (t - n->looked > 1000000000ull) {
        int was = n->mbps, wf = n->full; n->looked = t; n->op->link(n); f->link_up = n->mbps > 0;
        if (was != n->mbps || (n->mbps && wf != n->full)) { if (n->mbps) kprintf("[%s] %s: %d Mbit/s%s\n", n->op->name, f->name, n->mbps, n->full ? "" : ", one way at a time"); else kprintf("[%s] %s: no cable\n", n->op->name, f->name); }
    }
    n->op->poll(n); reap(n);
    if (f->rx_packets != had && !n->deaf) { if (n->irqs) n->seen = 0; else if (++n->seen > 12) { n->deaf = g_deaf = 1; kprintf("[%s] %s: interrupts aren't getting through, looking often instead\n", n->op->name, f->name); } }
    if (n->dp != n->wp && f->link_up && t > n->moved && t - n->moved > 4000000000ull) {
        n->up = 0; n->falls++; n->nif.tx_errors += n->wp - n->dp; if (n->falls < 6 || !(n->falls % 50)) kprintf("[%s] %s stopped sending, starting it over\n", n->op->name, f->name); task_new_kernel(starter, n, "nic");
    }
}
static void nic_irq(struct registers *r) {
    for (struct nic *n = g_nics; n; n = n->next) { if (!n->op || (n->vec ? n->vec != (int)r->int_no : n->line + 32 != (int)r->int_no)) continue; int w = n->op->irq(n); if (!w) continue; n->irqs++; if (w & NIC_LINK) n->looked = 0; }
}

// ---- finding one and getting it going
static int cap(struct pci_dev *p, int id) { if (!(pci_read16(p, 6) & 16)) return 0; int c = pci_read16(p, 0x34) & 0xFC; for (int i = 0; c && i < 48; i++) { u16 v = pci_read16(p, (u8)c); if ((v & 255) == id) return c; c = v >> 8 & 0xFC; } return 0; }
// A message of its own beats a shared wire, and on most PCs the wire isn't where the firmware says it is
static int msi(struct pci_dev *p, int vec) {
    int c = cap(p, 5); u32 a, d; void apic_msi_compose(u8 v, u32 *a, u32 *d); if (!c) return pci_msi_enable(p, (u8)vec);
    apic_msi_compose((u8)vec, &a, &d); u16 k = pci_read16(p, (u8)(c + 2)); pci_write32(p, (u8)(c + 4), a); if (k & 0x80) pci_write32(p, (u8)(c + 8), 0);
    pci_write16(p, (u8)(c + (k & 0x80 ? 12 : 8)), (u16)d); pci_write16(p, (u8)(c + 2), (u16)((k & ~0x70) | 1)); return 0;
}
struct nic *nic_new(struct device *d, const struct nicops *op, const char *chip, u64 extra) {
    struct nic *n = kzalloc(sizeof *n + extra); if (!n) return 0; n->op = op; n->pd = d->pci; n->chip = chip; n->x = n + 1; struct pci_dev *p = &n->pd;
    int c = cap(p, 1); if (c && pci_read16(p, (u8)(c + 4)) & 3) { pci_write16(p, (u8)(c + 4), 0x8000); delay_us(12000); }      // Windows puts them to sleep
    pci_write16(p, 4, (u16)((pci_read16(p, 4) & ~4) | 3)); return n;
}
int nic_map(struct nic *n, int i) { struct pci_bar b; if (pci_bar(&n->pd, i, &b) || !b.is_mmio || !b.phys || !pci_map_bar(&b)) return -1; n->r = b.virt; return 0; }
int nic_port(struct nic *n, int i) { struct pci_bar b; if (pci_bar(&n->pd, i, &b) || b.is_mmio || !b.port) return -1; n->io = b.port; return 0; }
int nic_no(struct nic *n, const char *why) { kprintf("[%s] %04x:%04x: %s\n", n->op->name, n->pd.vendor, n->pd.device, why); kfree(n); return -1; }
void nic_add(struct nic *n) { if (!n->nif.name[0]) netif_name_next(n->nif.name); n->nif.drv = n; n->next = g_nics; g_nics = n; netif_register(&n->nif); net_kick(); }
void nic_del(struct nic *n) { for (struct nic **q = &g_nics; *q; q = &(*q)->next) if (*q == n) { *q = n->next; break; } n->up = 0; netif_drop(&n->nif); }
u64 pmm_alloc_under(u64 n, u64 top);
static int room(struct nic *n, u64 size, struct dma_buf *b) {
    if (!n->top) return dma_alloc(size, b); u64 a = pmm_alloc_under((size + 4095) >> 12, n->top); if (!a) return -1;
    b->phys = a; b->virt = P2V(a); b->size = size; memset(b->virt, 0, PG_UP(size)); return 0;
}
int nic_go(struct nic *n, u32 nrx, u32 rxd, u32 ntx, u32 txd) {
    n->nrx = nrx; n->ntx = ntx;
    if (room(n, (u64)nrx * rxd, &n->rd) || room(n, (u64)ntx * txd, &n->td) || room(n, (u64)nrx * SLOT, &n->rb) || room(n, (u64)ntx * SLOT, &n->tb)) return nic_no(n, "no memory for it");
    if (!nic_ok(n->nif.mac)) { kprintf("[%s] it doesn't know its own address, making one up\n", n->op->name); nic_made_up(n->nif.mac); }
    n->nif.send = nic_send; n->nif.poll = nic_poll; n->line = pci_interrupt_line(&n->pd); n->vec = msi_new(nic_irq);
    if (n->vec && msi(&n->pd, n->vec)) n->vec = 0;
    nic_add(n); if (!n->vec) { if (n->line && n->line < 16) irq_install_pci(n->line, nic_irq); else n->line = -100; }
    kprintf("[%s] %04x:%04x rev %02x, %s, %s %d -> %s\n", n->op->name, n->pd.vendor, n->pd.device, n->pd.revision, n->chip, n->vec ? "message" : "line", n->vec ? n->vec : n->line, n->nif.name);
    task_new_kernel(starter, n, "nic"); return 0;
}

// ---- for those who ask
struct nic *nic_of(struct netif *f) { for (struct nic *n = g_nics; n; n = n->next) if (&n->nif == f) return n; return 0; }
int nic_speed(struct netif *f) { struct nic *n = nic_of(f); return n ? n->mbps : 0; }
const char *nic_chip(struct netif *f) { struct nic *n = nic_of(f); return n ? n->chip : 0; }
void nic_tell(void (*say)(const char *f, ...)) {
    char *b = kzalloc(1024); if (!b) return;
    for (struct nic *n = g_nics; n; n = n->next) { say("  %s: %s, %d Mbit/s%s, %u interrupts%s%s, sent %u of %u, fell %d times\n", n->nif.name, n->chip, n->mbps, n->full ? "" : " half", n->irqs, n->deaf ? ", deaf" : "", n->up ? "" : n->dead ? ", gave up" : ", not up", n->dp, n->wp, n->falls); if (n->op && n->op->tell && n->op->tell(n, b, 1023) > 0) say("    %s\n", b); }
    kfree(b);
}
