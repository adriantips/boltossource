// Broadcom's 440x, the 100 Mbit one in Dell's laptops for years. A little network core hanging off a little bus, behind a window.
// It only reaches the first gigabyte of memory, and sees it a gigabyte higher than it is.
#include "nic.h"
enum { DEVCTRL = 0, ISTAT = 0x20, IMASK = 0x24, MACCTRL = 0xA8, LAZY = 0x100, TXCTL = 0x200, TXADDR = 0x204, TXPTR = 0x208, TXSTAT = 0x20C, RXCTL = 0x210, RXADDR = 0x214, RXPTR = 0x218, RXSTAT = 0x21C, RXCFG = 0x400, RXMAX = 0x404, TXMAX = 0x408, MDIOC = 0x410, MDIOD = 0x414, EISTAT = 0x41C, CAMLO = 0x420, CAMHI = 0x424, CAMCTL = 0x428, ENET = 0x42C, TXC = 0x430, WMARK = 0x434, ERRS = 0xF90, VEC = 0xF94, LOW = 0xF98, HIGH = 0xF9C };
#define FAR 0x40000000u
#define HEAD 30u            // it writes 28 bytes about the frame first, and two to line up what's inside
static int mdio(struct nic *n, u32 v) { wl(n, EISTAT, 2); wl(n, MDIOD, B(30) | v | (u32)n->phy << 23 | 2u << 16); for (int i = 0; i < 200; i++) { if (rl(n, EISTAT) & 2) return 1; delay_us(10); } return 0; }
static int mdr(struct nic *n, int reg) { return mdio(n, B(29) | (u32)reg << 18) ? (int)(rl(n, MDIOD) & 0xFFFF) : 0xFFFF; }
static void mdw(struct nic *n, int reg, int v) { mdio(n, B(28) | (u32)reg << 18 | ((u32)v & 0xFFFF)); }

static void b_stop(struct nic *n) {
    if (!(rl(n, LOW) & 1) && rl(n, LOW) & 0x10000) { wl(n, IMASK, 0); wl(n, LAZY, 0); wl(n, ENET, 2); until(n, ENET, 2, 0, 20); wl(n, TXCTL, 0); wl(n, RXCTL, 0); nap(1); }
    pci_write32(&n->pd, 0x80, 0x18002000); wl(n, VEC, rl(n, VEC) | 2); wl(n, 0x108, rl(n, 0x108) | 0xC); pci_write32(&n->pd, 0x80, 0x18001000);         // the bridge next door: let the network core's interrupts out, and fetch ahead
    if (!(rl(n, LOW) & 1)) { wl(n, LOW, 0x10002); until(n, LOW, 2, 2, 5); until(n, HIGH, 4, 0, 5); wl(n, LOW, 0x30003); (void)rl(n, LOW); delay_us(10); wl(n, LOW, 3); (void)rl(n, LOW); delay_us(10); }
    wl(n, LOW, 0x30001); (void)rl(n, LOW); delay_us(10); if (rl(n, HIGH) & 1) wl(n, HIGH, 0); u32 e = rl(n, ERRS); if (e & 0x60000) wl(n, ERRS, e & ~0x60000u);
    wl(n, LOW, 0x30000); (void)rl(n, LOW); delay_us(10); wl(n, LOW, 0x10000); (void)rl(n, LOW); delay_us(10);                                         // reset on, everybody gets a clock, reset off
    wl(n, MDIOC, 0x8D); (void)rl(n, MDIOC); if (!(rl(n, DEVCTRL) & 0x400)) wl(n, ENET, 8); else if (rl(n, DEVCTRL) & 0x8000) { wl(n, DEVCTRL, rl(n, DEVCTRL) & ~0x8000u); delay_us(100); }
}
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 2; memset(rxb(n, i), 0, 4); d[1] = (u32)rxa(n, i) + FAR; d[0] = (1536 + HEAD) | (i == n->nrx - 1 ? B(28) : 0); }
static int b_start(struct nic *n) {
    if (rl(n, DEVCTRL) == ~0u) return -1; const u8 *m = n->nif.mac;
    wl(n, MACCTRL, (rl(n, MACCTRL) & ~4u) | 0xE1); wl(n, LAZY, 1u << 24);                                        // checksums are its job, and tell us about every frame
    wl(n, CAMLO, m[5] | (u32)m[4] << 8 | (u32)m[3] << 16 | (u32)m[2] << 24); wl(n, CAMHI, 0x10000 | m[1] | (u32)m[0] << 8); wl(n, CAMCTL, 8); until(n, CAMCTL, B(31), 0, 5); wl(n, CAMCTL, 1); wl(n, RXCFG, 2);
    wl(n, RXMAX, 1518 + HEAD); wl(n, TXMAX, 1518 + HEAD); wl(n, WMARK, 56); for (u32 i = 0; i < n->nrx; i++) arm(n, i); memset(n->td.virt, 0, n->ntx * 8); fence();
    wl(n, TXCTL, 1); wl(n, TXADDR, (u32)n->td.phys + FAR); wl(n, RXCTL, 1 | HEAD << 1); wl(n, RXADDR, (u32)n->rd.phys + FAR); wl(n, RXPTR, (n->nrx - 1) * 8);
    wl(n, ENET, rl(n, ENET) | 1); mii_find(n); mii_go(n); wl(n, ISTAT, ~0u); wl(n, IMASK, B(16) | B(24) | 0xDC00); (void)rl(n, IMASK); return 0;
}
static void b_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 2; d[1] = (u32)txa(n, i) + FAR; d[0] = 7u << 29 | (i == n->ntx - 1 ? B(28) : 0) | len; fence(); wl(n, TXPTR, (i + 1) % n->ntx * 8); }
static int b_sent(struct nic *n, u32 i) { return (rl(n, TXSTAT) & 0xFFF) / 8 != i; }
static void b_poll(struct nic *n) {
    u32 at = (rl(n, RXSTAT) & 0xFFF) / 8, k = 0; for (; k < n->nrx && n->rp % n->nrx != at; k++, n->rp++) {
        u32 i = n->rp % n->nrx; volatile u16 *h = (volatile u16 *)rxb(n, i); for (int w = 0; !h[0] && w < 20; w++) delay_us(2);        // its note can be a moment behind
        nic_in(n, rxb(n, i) + HEAD, h[0] > 4 && !(h[1] & 7) ? h[0] - 4 : 0); arm(n, i);
    }
    if (k) { fence(); wl(n, RXPTR, (n->rp + n->nrx - 1) % n->nrx * 8); }
}
static int b_irq(struct nic *n) { u32 s = rl(n, ISTAT) & rl(n, IMASK); if (!s || s == ~0u) return 0; wl(n, ISTAT, s); (void)rl(n, ISTAT); return NIC_WORK; }
static void b_link(struct nic *n) { mii_look(n); if (!n->mbps) return; u32 c = rl(n, TXC), w = n->full ? c | 1 : c & ~1u; if (w != c) wl(n, TXC, w); }
static int b_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "dev %08x int %08x/%08x enet %08x low %08x high %08x tx %08x rx %08x, phy %d: %x %x %x", rl(n, DEVCTRL), rl(n, ISTAT), rl(n, IMASK), rl(n, ENET), rl(n, LOW), rl(n, HIGH), rl(n, TXSTAT), rl(n, RXSTAT), n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "b44", b_start, b_stop, b_send, b_sent, b_poll, b_irq, b_link, b_tell };
static int probe(struct device *d) {
    struct nic *n = nic_new(d, &ops, d->pci.device == 0x170C ? "Broadcom BCM4401-B0" : "Broadcom BCM4401", 0); if (!n) return -1; if (nic_map(n, 0)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; n->top = 1ull << 30; pci_write32(&n->pd, 0x80, 0x18001000); for (u32 i = 0; i < 3; i++) { u16 v = rw(n, 0x104E + i * 2); n->nif.mac[i * 2] = (u8)(v >> 8); n->nif.mac[i * 2 + 1] = (u8)v; }
    return nic_go(n, 128, 8, 128, 8);
}
static const struct dev_id ids[] = { { 0x14E4, 0x4401, 0, 0, 0 }, { 0x14E4, 0x4402, 0, 0, 0 }, { 0x14E4, 0x170C, 0, 0, 0 } };
static const struct driver b44 = { "b44", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(b44);
