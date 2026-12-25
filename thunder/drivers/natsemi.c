// National's DP83815 and the SiS900 that was built after it. Netgear's blue cards, and SiS boards of the Pentium 4 years.
#include "nic.h"
enum { CR = 0, CFG = 4, MEAR = 8, ISR = 0x10, IMR = 0x14, IER = 0x18, TXDP = 0x20, TXCFG = 0x24, RXDP = 0x30, RXCFG = 0x34, RFCR = 0x48, RFDR = 0x4C, PHY = 0x80 };
enum { NAT, SIS };
// SiS has you wiggle two wires to talk to the cable side
static void bits(struct nic *n, u32 v, int k) { while (k--) { u32 b = 0x20 | (v >> k & 1) << 4; wl(n, MEAR, b); delay_us(1); wl(n, MEAR, b | 0x40); delay_us(1); } }
static int smd(struct nic *n, int reg, int v) {
    bits(n, ~0u, 32); bits(n, (v < 0 ? 6u : 5u) << 10 | (u32)n->phy << 5 | (u32)reg, 14); if (v >= 0) { bits(n, 2, 2); bits(n, (u32)v, 16); wl(n, MEAR, 0); return 0; }
    u32 r = 0; for (int i = 0; i < 18; i++) { wl(n, MEAR, 0); delay_us(1); if (i) r = r << 1 | (rl(n, MEAR) >> 4 & 1); wl(n, MEAR, 0x40); delay_us(1); } wl(n, MEAR, 0); return (int)(r & 0xFFFF);
}
static int mdr(struct nic *n, int reg) { return n->kind == SIS ? smd(n, reg, -1) : rw(n, PHY + (u32)reg * 4); }
static void mdw(struct nic *n, int reg, int v) { if (n->kind == SIS) smd(n, reg, v & 0xFFFF); else ww(n, PHY + (u32)reg * 4, (u32)v); }
static void s_stop(struct nic *n) { wl(n, IER, 0); wl(n, IMR, 0); (void)rl(n, ISR); wl(n, CR, 0x100); until(n, CR, 0x100, 0, 20); if (n->kind == SIS) wl(n, CFG, 0x20); }
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[0] = (u32)n->rd.phys + (i + 1) % n->nrx * 16; d[2] = (u32)rxa(n, i); fence(); d[1] = 1536; }
static int s_start(struct nic *n) {
    if (rl(n, CFG) == ~0u) return -1; const u8 *m = n->nif.mac;
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); for (u32 i = 0; i < n->ntx; i++) { u32 *d = (u32 *)n->td.virt + i * 4; d[0] = (u32)n->td.phys + (i + 1) % n->ntx * 16; d[1] = 0; d[2] = (u32)txa(n, i); }
    for (u32 i = 0; i < 3; i++) { wl(n, RFCR, n->kind == SIS ? i << 16 : i * 2); wl(n, RFDR, m[i * 2] | (u32)m[i * 2 + 1] << 8); }
    wl(n, TXDP, (u32)n->td.phys); wl(n, RXDP, (u32)n->rd.phys); wl(n, TXCFG, B(28) | 6u << 20 | 0x20 << 8 | 0x30); wl(n, RXCFG, 6u << 20 | 0x10 << 1); wl(n, RFCR, n->kind == SIS ? 0xE0000000 : 0xF0000000);       // us, everybody, and groups
    wl(n, IMR, 0x2F | 0xC0 | 0x100 | (n->kind == SIS ? 0 : 0x4000)); wl(n, IER, 1); wl(n, CR, 4); if (n->kind == SIS) mii_find(n); mii_go(n); return 0;
}
static void s_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; fence(); d[1] = B(31) | B(29) | len; fence(); wl(n, CR, 1); }
static int s_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 4 + 1] >> 31); }
static void s_poll(struct nic *n) {
    u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4 + 1]; if (!(s >> 31)) break; fence(); nic_in(n, rxb(n, i), s & B(27) && !(s & B(30)) ? (int)(s & 0xFFF) - 4 : 0); arm(n, i); }
    if (k) wl(n, CR, 4);
}
static int s_irq(struct nic *n) { u32 s = rl(n, ISR); if (!s || s == ~0u) return 0; if (n->kind == NAT && s & 0x4000) (void)rw(n, PHY + 0x12 * 4); return NIC_WORK; }      // reading is answering
static void s_link(struct nic *n) {
    mii_look(n); if (!n->mbps) return; u32 t = rl(n, TXCFG), r = rl(n, RXCFG), nt = n->full ? t | 3u << 30 : t & ~(3u << 30), nr = n->full ? r | B(28) : r & ~B(28); if (nt != t) wl(n, TXCFG, nt); if (nr != r) wl(n, RXCFG, nr);
}
static int s_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "cr %08x cfg %08x txcfg %08x rxcfg %08x rfcr %08x rx %08x tx %08x, phy %d: %x %x %x", rl(n, CR), rl(n, CFG), rl(n, TXCFG), rl(n, RXCFG), rl(n, RFCR), rl(n, RXDP), rl(n, TXDP), n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "natsemi", s_start, s_stop, s_send, s_sent, s_poll, s_irq, s_link, s_tell };
static int probe(struct device *d) {
    int sis = d->pci.vendor == 0x1039; struct nic *n = nic_new(d, &ops, sis ? "SiS 900" : "National DP83815", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    n->kind = sis ? SIS : NAT; n->mdr = mdr; n->mdw = mdw; if (sis) { wl(n, CR, 0x400); delay_us(100); wl(n, CR, 0); } wl(n, RFCR, rl(n, RFCR) & ~B(31));
    for (u32 i = 0; i < 3; i++) { wl(n, RFCR, sis ? i << 16 : i * 2); u32 v = rl(n, RFDR); n->nif.mac[i * 2] = (u8)v; n->nif.mac[i * 2 + 1] = (u8)(v >> 8); }
    return nic_go(n, 64, 16, 64, 16);
}
static const struct dev_id ids[] = { { 0x100B, 0x0020, 0, 0, 0 }, { 0x1039, 0x0900, 0, 0, 0 }, { 0x1039, 0x7016, 0, 0, 0 } };
static const struct driver natsemi = { "natsemi", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(natsemi);
