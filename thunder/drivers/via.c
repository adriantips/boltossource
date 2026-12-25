// VIA Rhine, the one on every VIA board, and on D-Link's cheapest card. The manual is public and short.
#include "nic.h"
#include "nicids.h"
enum { RCR = 6, TCR = 7, CR = 8, ISR = 0xC, IMR = 0xE, MAR = 0x10, RXD = 0x18, TXD = 0x1C, PHYAD = 0x6C, BCR = 0x6E, MIICR = 0x70, MIIREG = 0x71, MIIDATA = 0x72, EEPROM = 0x74, STICKY = 0x83 };
static int mw(struct nic *n, u32 m) { for (int i = 0; i < 500; i++) { if (!(rb(n, MIICR) & m)) return 1; delay_us(10); } return 0; }
static int mdr(struct nic *n, int reg) { wb(n, MIICR, 0); wb(n, PHYAD, (u32)n->phy); wb(n, MIIREG, (u32)reg); wb(n, MIICR, 0x40); return mw(n, 0x40) ? rw(n, MIIDATA) : 0xFFFF; }
static void mdw(struct nic *n, int reg, int v) { wb(n, MIICR, 0); wb(n, PHYAD, (u32)n->phy); wb(n, MIIREG, (u32)reg); ww(n, MIIDATA, (u32)v); wb(n, MIICR, 0x20); mw(n, 0x20); }
static void v_stop(struct nic *n) { ww(n, IMR, 0); ww(n, CR, 4); ww(n, CR, 0x8000); for (int i = 0; i < 100 && rw(n, CR) & 0x8000; i++) nap(1); ww(n, IMR, 0); ww(n, ISR, 0xFFFF); }
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[1] = 1536; d[2] = (u32)rxa(n, i); d[3] = (u32)n->rd.phys + (i + 1) % n->nrx * 16; fence(); d[0] = B(31); }
static int v_start(struct nic *n) {
    if (rw(n, CR) == 0xFFFF) return -1;
    for (u32 i = 0; i < 6; i++) wb(n, i, n->nif.mac[i]); for (u32 i = 0; i < n->nrx; i++) arm(n, i);
    for (u32 i = 0; i < n->ntx; i++) { u32 *d = (u32 *)n->td.virt + i * 4; d[0] = d[1] = 0; d[2] = (u32)txa(n, i); d[3] = (u32)n->td.phys + (i + 1) % n->ntx * 16; }
    ww(n, BCR, 6); wl(n, MAR, ~0u); wl(n, MAR + 4, ~0u); wb(n, RCR, 0x60 | 0xC); wb(n, TCR, 0x80); wl(n, RXD, (u32)n->rd.phys); wl(n, TXD, (u32)n->td.phys);      // whole frames before it starts, either way
    ww(n, CR, 0x81A); ww(n, IMR, 0x40FF); mii_find(n); mii_go(n); return 0;
}
static void v_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; d[1] = 7u << 21 | B(15) | len; fence(); d[0] = B(31); fence(); wb(n, CR + 1, rb(n, CR + 1) | 0x20); }
static int v_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 4] >> 31); }
static void v_poll(struct nic *n) {
    u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4]; if (s >> 31) break; fence(); nic_in(n, rxb(n, i), (s & 0x8300) == 0x8300 ? (int)(s >> 16 & 0x7FF) - 4 : 0); arm(n, i); }
    if (k) wb(n, CR + 1, rb(n, CR + 1) | 0x40);
    if (n->dp != n->wp && !(rb(n, CR) & 0x10)) { wl(n, TXD, (u32)n->td.phys + n->dp % n->ntx * 16); wb(n, CR, rb(n, CR) | 0x10); wb(n, CR + 1, rb(n, CR + 1) | 0x20); }        // it stops sending when something went wrong
}
static int v_irq(struct nic *n) { u32 s = rw(n, ISR); if (!s || s == 0xFFFF) return 0; ww(n, ISR, s); return NIC_WORK | (s & 0x4000 ? NIC_LINK : 0); }
static void v_link(struct nic *n) { mii_look(n); if (!n->mbps) return; u32 c = rb(n, CR + 1), w = n->full ? c | 4 : c & ~4u; if (w != c) wb(n, CR + 1, w); }
static int v_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "cr %04x isr %04x rcr %02x tcr %02x rx %08x tx %08x, phy %d: %x %x %x", rw(n, CR), rw(n, ISR), rb(n, RCR), rb(n, TCR), rl(n, RXD), rl(n, TXD), n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "via", v_start, v_stop, v_send, v_sent, v_poll, v_irq, v_link, v_tell };
static int probe(struct device *d) {
    struct nic *n = nic_new(d, &ops, d->pci.device == 0x3065 ? "VIA Rhine II" : d->pci.device == 0x3106 || d->pci.device == 0x3053 ? "VIA Rhine III" : "VIA Rhine", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; if (d->pci.revision >= 0x40) wb(n, STICKY, rb(n, STICKY) & ~3u); v_stop(n); wb(n, EEPROM, rb(n, EEPROM) | 0x20); for (int i = 0; i < 100 && rb(n, EEPROM) & 0x20; i++) delay_us(100);
    for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, i);
    return nic_go(n, 64, 16, 64, 16);
}
static const struct dev_id ids[] = { { 0x1106, 0x3043, 0, 0, 0 }, { 0x1106, 0x3053, 0, 0, 0 }, { 0x1106, 0x3065, 0, 0, 0 }, { 0x1106, 0x3106, 0, 0, 0 }, { 0x1106, 0x6100, 0, 0, 0 } };
static const struct driver via = { "via", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(via);
