// VIA Velocity, the gigabit one: VT6120 and VT6122. It watches the cable by itself, so all there is to do is feed it.
#include "nic.h"
enum { RCR = 6, TCR = 7, CRSET = 8, CRCLR = 0xC, MAR = 0x10, HIGHD = 0x18, HIGHB = 0x1C, ISRC = 0x24, IMR = 0x28, TXSET = 0x30, RXSET = 0x32, TXCLR = 0x34, RXCLR = 0x36, RXD = 0x38, RXAT = 0x3C, TXD = 0x40, RXN = 0x50, TXN = 0x52, TXAT = 0x54, GIVE = 0x5E, MIIST = 0x6D, PHYST = 0x6E, MIICR = 0x70, MIIREG = 0x71, MIIDATA = 0x72, EEPROM = 0x93 };
struct own { u32 back; };
static struct own *O(struct nic *n) { return n->x; }
static int bit(struct nic *n, u32 a, u32 m, u32 want) { for (int i = 0; i < 1000; i++) { if ((rb(n, a) & m) == want) return 1; delay_us(5); } return 0; }
static void watch(struct nic *n, int on) { wb(n, MIICR, 0); if (!on) { bit(n, MIIST, 0x80, 0x80); return; } wb(n, MIIREG, 0x80); bit(n, MIIST, 0x80, 0x80); wb(n, MIICR, 0x80); bit(n, MIIST, 0x80, 0); }
static int mdr(struct nic *n, int reg) { watch(n, 0); wb(n, MIIREG, (u32)reg); wb(n, MIICR, 0x40); int v = bit(n, MIICR, 0x40, 0) ? rw(n, MIIDATA) : 0xFFFF; watch(n, 1); return v; }
static void mdw(struct nic *n, int reg, int v) { watch(n, 0); wb(n, MIIREG, (u32)reg); ww(n, MIIDATA, (u32)v); wb(n, MIICR, 0x20); bit(n, MIICR, 0x20, 0); watch(n, 1); }
static void v_stop(struct nic *n) { wl(n, CRCLR, 0x02000000); wl(n, IMR, 0); wl(n, CRSET, 2); for (int i = 0; i < 20 && !(rb(n, CRSET) & 2); i++) nap(1); wl(n, CRSET, 0x8000); if (!until(n, CRSET, 0x8000, 0, 50)) { wl(n, CRSET, 0x4000); nap(3); } wl(n, ISRC, ~0u); }
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[1] = 0; d[2] = (u32)rxa(n, i); d[3] = (u32)(rxa(n, i) >> 32 & 0xFFFF) | 1536u << 16 | B(31); fence(); d[0] = B(31); }
static int v_start(struct nic *n) {
    if (rl(n, CRSET) == ~0u) return -1; O(n)->back = 0; for (u32 i = 0; i < 6; i++) wb(n, i, n->nif.mac[i]);
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); memset(n->td.virt, 0, n->ntx * 64);
    wl(n, MAR, ~0u); wl(n, MAR + 4, ~0u); wb(n, RCR, 0x0C); wb(n, TCR, 0); wl(n, HIGHD, 0); ww(n, HIGHB, 0);
    wl(n, RXD, (u32)n->rd.phys); ww(n, RXN, n->nrx - 1); ww(n, RXAT, 0); ww(n, GIVE, n->nrx); ww(n, TXN, n->ntx - 1); wl(n, TXD, (u32)n->td.phys); ww(n, TXAT, 0);
    ww(n, TXSET, 1); wb(n, RXSET, 1); wb(n, RXSET, 4); wl(n, CRCLR, 2); wl(n, CRSET, 0x80D); wl(n, ISRC, ~0u); wl(n, IMR, 0x0300FFFF); wl(n, CRSET, 0x02000000); mii_go(n); watch(n, 1); return 0;       // go, and only look at the lists when we say so
}
static void v_send(struct nic *n, u32 i, u32 len) {     // one is only noticed once the one before it says there's more
    u32 *d = (u32 *)n->td.virt + i * 16, *b = (u32 *)n->td.virt + (i + n->ntx - 1) % n->ntx * 16; d[2] = (u32)txa(n, i); d[3] = (u32)(txa(n, i) >> 32 & 0xFFFF) | len << 16; d[1] = 0x23800000; fence(); d[0] = B(31) | len << 16; fence(); b[3] |= B(31); fence(); ww(n, TXSET, 4);
}
static int v_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 16] >> 31); }
static void v_poll(struct nic *n) {
    u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4]; if (s >> 31) break; fence(); nic_in(n, rxb(n, i), s & 0x8000 && (s & 0x300) == 0x300 ? (int)(s >> 16 & 0x3FFF) - 4 : 0); arm(n, i); O(n)->back++; }
    if (O(n)->back >= 4) { fence(); ww(n, GIVE, O(n)->back & ~3u); O(n)->back &= 3; } if (k) wb(n, RXSET, 4);                                          // it takes them back by the four
}
static int v_irq(struct nic *n) { u32 s = rl(n, ISRC); if (!s || s == ~0u) return 0; wl(n, ISRC, s); return NIC_WORK | (s & 0x8000 ? NIC_LINK : 0); }
static void v_link(struct nic *n) { u32 s = rb(n, PHYST); n->mbps = !(s & 0x40) ? 0 : s & 0x10 ? 1000 : s & 8 ? 10 : 100; n->full = s >> 5 & 1; }
static int v_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "cr %08x isr %08x rcr %02x tx %04x at %u, rx %02x at %u, phy %02x: %x %x %x", rl(n, CRSET), rl(n, ISRC), rb(n, RCR), rw(n, TXSET), rw(n, TXAT), rb(n, RXSET), rw(n, RXAT), rb(n, PHYST), mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "velocity", v_start, v_stop, v_send, v_sent, v_poll, v_irq, v_link, v_tell };
static int probe(struct device *d) {
    struct nic *n = nic_new(d, &ops, "VIA Velocity", sizeof(struct own)); if (!n) return -1; if (nic_map(n, 1) && nic_port(n, 0)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; n->gig = 1; v_stop(n); wb(n, EEPROM, rb(n, EEPROM) | 0x20); bit(n, EEPROM, 0x20, 0); for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, i);
    return nic_go(n, 128, 16, 64, 64);
}
static const struct dev_id ids[] = { { 0x1106, 0x3119, 0, 0, 0 } };
static const struct driver velocity = { "velocity", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(velocity);
