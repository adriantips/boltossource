// Sundance's ST201 and IC Plus' IP100A, in the cheapest cards there are and a few of D-Link's. Reads a lot like a 3Com, with everything in one place.
#include "nic.h"
enum { DMAC = 0, TXL = 4, RXL = 0x10, ASIC = 0x30, EED = 0x34, EEC = 0x36, TXST = 0x46, IEN = 0x4C, IST = 0x4E, MAC0 = 0x50, MAC1 = 0x52, ADDR = 0x54, BIGGEST = 0x5A, RXM = 0x5C, MIIC = 0x5E, HASH = 0x60 };
static void wire(struct nic *n, u32 v, int k) { while (k--) { u32 b = 4 | (v >> k & 1) << 1; wb(n, MIIC, b); delay_us(1); wb(n, MIIC, b | 1); delay_us(1); } }
static int md(struct nic *n, int reg, int v) {
    wire(n, ~0u, 32); wire(n, (v < 0 ? 6u : 5u) << 10 | (u32)n->phy << 5 | (u32)reg, 14); if (v >= 0) { wire(n, 2, 2); wire(n, (u32)v, 16); wb(n, MIIC, 0); return 0; }
    u32 r = 0; for (int i = 0; i < 18; i++) { wb(n, MIIC, 0); delay_us(1); if (i) r = r << 1 | (rb(n, MIIC) >> 1 & 1); wb(n, MIIC, 1); delay_us(1); } wb(n, MIIC, 0); return (int)(r & 0xFFFF);
}
static int mdr(struct nic *n, int reg) { return md(n, reg, -1); }
static void mdw(struct nic *n, int reg, int v) { md(n, reg, v & 0xFFFF); }
static u16 rom(struct nic *n, u32 a) { ww(n, EEC, 0x200 | a); for (int i = 0; i < 1000 && rw(n, EEC) & 0x8000; i++) delay_us(10); return rw(n, EED); }
static void i_stop(struct nic *n) { ww(n, IEN, 0); ww(n, MAC1, 0x1240); wl(n, ASIC, (rl(n, ASIC) & 0xFFFF) | 0x3F0000); until(n, ASIC, B(26), 0, 50); ww(n, IEN, 0); }
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[0] = (u32)n->rd.phys + (i + 1) % n->nrx * 16; d[2] = (u32)rxa(n, i); d[3] = B(31) | 1536; fence(); d[1] = 0; }
static int i_start(struct nic *n) {
    if (rl(n, ASIC) == ~0u) return -1; const u8 *m = n->nif.mac; for (u32 i = 0; i < 3; i++) ww(n, ADDR + i * 2, m[i * 2] | (u32)m[i * 2 + 1] << 8);
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); memset(n->td.virt, 0, n->ntx * 16); ww(n, BIGGEST, 1518); ww(n, MAC0, 0); for (u32 i = 0; i < 4; i++) ww(n, HASH + i * 2, 0xFFFF);
    wb(n, RXM, 7); wl(n, RXL, (u32)n->rd.phys); wb(n, 0x18, 1); wb(n, 0x09, 1); mii_find(n); mii_go(n); ww(n, IST, 0xFFFF); ww(n, IEN, 0x706); ww(n, MAC1, 0x940); return 0;
}
static void i_send(struct nic *n, u32 i, u32 len) {     // hang it on the end, and if the chip already ran out, point it there
    u32 *d = (u32 *)n->td.virt + i * 4, me = (u32)n->td.phys + i * 16; d[0] = 0; d[2] = (u32)txa(n, i); d[3] = B(31) | len; d[1] = i << 2 | 1; fence();
    if (n->wp != n->dp) ((u32 *)n->td.virt)[(i + n->ntx - 1) % n->ntx * 4] = me; fence(); if (!rl(n, TXL)) wl(n, TXL, me);
}
static int i_sent(struct nic *n, u32 i) { return ((volatile u32 *)n->td.virt)[i * 4 + 1] >> 16 & 1; }
static void i_poll(struct nic *n) {
    for (u32 k = 0; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4 + 1]; if (!(s & 0x8000)) break; fence(); nic_in(n, rxb(n, i), s & 0x7C4000 ? 0 : (int)(s & 0x1FFF)); arm(n, i); }
    for (int k = 0; k < 32; k++) { u32 s = rw(n, TXST); if (!(s & 0x80) || s == 0xFFFF) break; ww(n, TXST, 0); if (s & 0x1E) ww(n, MAC1, 0x100); }      // something went wrong. Say it's seen, and carry on
    if (n->wp != n->dp && !rl(n, TXL) && !i_sent(n, n->dp % n->ntx)) wl(n, TXL, (u32)n->td.phys + n->dp % n->ntx * 16);                              // hung on just as it was leaving
}
static int i_irq(struct nic *n) { u32 s = rw(n, IST); if (!(s & 0x706) || s == 0xFFFF) return 0; ww(n, IST, s); return NIC_WORK | (s & 0x100 ? NIC_LINK : 0); }
static void i_link(struct nic *n) { mii_look(n); if (!n->mbps) return; u32 c = rw(n, MAC0), w = n->full ? c | 0x20 : c & ~0x20u; if (w != c) ww(n, MAC0, w); }
static int i_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "dma %08x asic %08x int %04x mac %04x %04x tx %08x rx %08x, phy %d: %x %x %x", rl(n, DMAC), rl(n, ASIC), rw(n, IST), rw(n, MAC0), rw(n, MAC1), rl(n, TXL), rl(n, RXL), n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "icplus", i_start, i_stop, i_send, i_sent, i_poll, i_irq, i_link, i_tell };
static int probe(struct device *d) {
    u16 v = d->pci.vendor; struct nic *n = nic_new(d, &ops, v == 0x1186 ? "D-Link DFE-550TX" : d->pci.device == 0x200 ? "IC Plus IP100A" : "Sundance ST201", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; for (u32 i = 0; i < 3; i++) { u16 w = rom(n, 0x10 + i); n->nif.mac[i * 2] = (u8)w; n->nif.mac[i * 2 + 1] = (u8)(w >> 8); }
    return nic_go(n, 64, 16, 64, 16);
}
static const struct dev_id ids[] = { { 0x13F0, 0x0200, 0, 0, 0 }, { 0x13F0, 0x0201, 0, 0, 0 }, { 0x1186, 0x1002, 0, 0, 0 } };
static const struct driver icplus = { "icplus", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(icplus);
