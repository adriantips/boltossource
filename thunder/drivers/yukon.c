// The first Yukon, Marvell's 88E8001 and SysKonnect's cards. On half the Athlon 64 and Pentium 4 boards there were.
// Same network side as the Yukon 2, but the lists are plain ones with an owner bit.
#include "nic.h"
enum { CTST = 4, POWER = 7, ISRC = 8, IMSK = 0xC, HWMSK = 0x14, MAC1 = 0x100, CHIPREV = 0x11A, CHIPID = 0x11B, RAMSIZE = 0x11C, GPIO = 0x15C, RAMTO = 0x190, RAMCTL = 0x1A0, TXARB = 0x210, QUEUE = 0x400, RAMBUF = 0x800, RXF = 0xC40, TXF = 0xD40, GMACCTL = 0xF00, GPHYCTL = 0xF04, GMACMSK = 0xF0C, GMAC = 0x2800 };
enum { QRX = 0, QTX = 0x280, LITE = 0xB1 };
#define RXI B(16)
#define TXI B(7)
struct own { u32 id, rev, gp; };
static struct own *O(struct nic *n) { return n->x; }
static int smi(struct nic *n, u32 bit, u32 want) { for (int i = 0; i < 2000; i++) { if ((rw(n, GMAC + 0x80) & bit) == want) return 1; delay_us(5); } return 0; }
static int mdr(struct nic *n, int reg) { ww(n, GMAC + 0x80, (u32)reg << 6 | 0x20); return smi(n, 0x10, 0x10) ? rw(n, GMAC + 0x84) : 0xFFFF; }
static void mdw(struct nic *n, int reg, int v) { ww(n, GMAC + 0x84, (u32)v); ww(n, GMAC + 0x80, (u32)reg << 6); smi(n, 8, 0); }

static void y_stop(struct nic *n) {
    wl(n, IMSK, 0); (void)rl(n, IMSK); wb(n, CTST, 1); wb(n, CTST, 2); wb(n, CTST, 8); wb(n, POWER, 0xA6);
    if (O(n)->id == LITE && O(n)->rev >= 7) wl(n, GPIO, (rl(n, GPIO) | B(25)) & ~B(9));                             // on these, pin 9 keeps the cable side asleep
    u32 p = B(27) | B(25) | B(24) | 0xFu << 20 | B(19) | B(18) | 7u << 14 | B(13);                                 // copper, and offer the other end everything
    wl(n, GPHYCTL, p | 1); wl(n, GMACCTL, 1); delay_us(100); wl(n, GPHYCTL, p | 2); wl(n, GMACCTL, 2 | 8); nap(5);
}
static void list(struct nic *n, u32 q, u64 a) { wl(n, QUEUE + q + 0x34, 0x2AAA00); wl(n, QUEUE + q + 0x38, 0x600); wl(n, QUEUE + q + 0x24, (u32)(a >> 32)); wl(n, QUEUE + q + 0x20, (u32)a); }
static void ram(struct nic *n, u32 q, u32 from, u32 kb, int in) {
    wb(n, RAMBUF + q + 0x28, 2); u32 a = from * 128, e = (from + kb) * 128 - 1; wl(n, RAMBUF + q, a); wl(n, RAMBUF + q + 4, e); wl(n, RAMBUF + q + 8, a); wl(n, RAMBUF + q + 12, a);
    if (in) { wl(n, RAMBUF + q + 16, kb * 256 / 3); wl(n, RAMBUF + q + 20, kb * 128 / 3); } else wb(n, RAMBUF + q + 0x28, 0x20);
    wb(n, RAMBUF + q + 0x28, 8); (void)rb(n, RAMBUF + q + 0x28);
}
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 8; d[1] = (u32)n->rd.phys + (i + 1) % n->nrx * 32; d[2] = (u32)rxa(n, i); d[3] = (u32)(rxa(n, i) >> 32); d[4] = 0; fence(); d[0] = B(31) | B(30) | B(27) | 0x550000 | 1536; }
static int y_start(struct nic *n) {
    struct own *o = O(n); if (rb(n, CHIPID) == 0xFF) return -1; o->gp = 0; const u8 *m = n->nif.mac;
    wb(n, TXARB, 2); wb(n, RAMCTL, 2); for (u32 i = 0; i < 12; i++) wb(n, RAMTO + i, 36);
    ww(n, GMAC + 4, 0); mii_go(n); (void)rb(n, GMACCTL + 8); ww(n, GMAC + 0x88, rw(n, GMAC + 0x88) & ~0x20u);
    ww(n, GMAC + 0xC, 0x8000 | 0x4000 | 0x2000); ww(n, GMAC + 8, 4 << 10); ww(n, GMAC + 0x10, 0xFFFF); ww(n, GMAC + 0x14, 3 << 14 | 11 << 9 | 28 << 4 | 4); ww(n, GMAC + 0x18, 28 << 11 | 0x1E);
    for (u32 k = 0; k < 2; k++) for (u32 i = 0; i < 3; i++) ww(n, GMAC + 0x1C + k * 12 + i * 4, m[i * 2] | (u32)m[i * 2 + 1] << 8);
    for (u32 i = 0; i < 4; i++) ww(n, GMAC + 0x34 + i * 4, 0xFFFF); for (u32 i = 0; i < 3; i++) ww(n, GMAC + 0x50 + i * 4, 0); wb(n, GMACMSK, 0);
    wl(n, RXF + 8, 1); wl(n, RXF + 8, 2); wl(n, RXF + 8, 8 | 0x80); wl(n, RXF + 12, 0x187B); ww(n, RXF + 16, 11); wl(n, TXF + 8, 1); wl(n, TXF + 8, 2); wl(n, TXF + 8, 8);
    u32 kb = rb(n, RAMSIZE) * 4u; if (!kb) kb = 128; u32 r = kb * 2 / 3 & ~7u; ram(n, QRX, 0, r, 1); ram(n, QTX, r, kb - r, 0);
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); for (u32 i = 0; i < n->ntx; i++) { u32 *d = (u32 *)n->td.virt + i * 8; d[0] = 0; d[1] = (u32)n->td.phys + (i + 1) % n->ntx * 32; d[2] = (u32)txa(n, i); d[3] = (u32)(txa(n, i) >> 32); }
    fence(); list(n, QRX, n->rd.phys); list(n, QTX, n->td.phys); wb(n, QUEUE + QRX + 0x34, 0x12); wl(n, HWMSK, 0); wl(n, IMSK, RXI | TXI); (void)rl(n, IMSK); return 0;
}
static void y_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 8; fence(); d[0] = B(31) | B(30) | B(29) | B(27) | B(24) | 0x550000 | len; fence(); wb(n, QUEUE + QTX + 0x34, 0x10); }
static int y_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 8] >> 31); }
static void y_poll(struct nic *n) {
    u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx; volatile u32 *d = (volatile u32 *)n->rd.virt + i * 8; u32 c = d[0], s; if (c >> 31) break; fence(); s = d[4]; nic_in(n, rxb(n, i), (c >> 29 & 3) == 3 && s & 0x100 && !(s & 0x187B) && s >> 16 == (c & 0xFFFF) ? (int)(c & 0xFFFF) : 0); arm(n, i); }
    if (k) { fence(); wb(n, QUEUE + QRX + 0x34, 0x10); }
}
static int y_irq(struct nic *n) { u32 s = rl(n, ISRC); if (s == ~0u || !(s & (RXI | TXI))) return 0; if (s & RXI) wb(n, QUEUE + QRX + 0x34, 2); if (s & TXI) wb(n, QUEUE + QTX + 0x34, 2); (void)rl(n, ISRC); return NIC_WORK; }
static void y_link(struct nic *n) {
    struct own *o = O(n); mii_look(n); u32 v = 0; if (n->mbps) v = 0x1800 | 7 | (n->full ? 0x20 : 0) | (n->mbps == 1000 ? 0x88 : n->mbps == 100 ? 8 : 0);
    if (v != o->gp) { o->gp = v; ww(n, GMAC + 4, v); (void)rw(n, GMAC + 4); }
}
static int y_tell(struct nic *n, char *b, int cap) { struct own *o = O(n); return snprintf(b, (u64)cap, "chip %02x rev %x ram %u KB, isr %08x gp %04x/%04x rxf %08x txf %08x, rx %08x at %x, tx %08x at %x, phy %x %x %x", o->id, o->rev, rb(n, RAMSIZE) * 4u, rl(n, ISRC), rw(n, GMAC + 4), rw(n, GMAC), rl(n, RXF + 8), rl(n, TXF + 8), rl(n, QUEUE + QRX + 0x34), rl(n, QUEUE + QRX + 0x20), rl(n, QUEUE + QTX + 0x34), rl(n, QUEUE + QTX + 0x20), mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "yukon", y_start, y_stop, y_send, y_sent, y_poll, y_irq, y_link, y_tell };
static int probe(struct device *d) {
    struct nic *n = nic_new(d, &ops, "Marvell 88E8001", sizeof(struct own)); if (!n) return -1; if (nic_map(n, 0)) return nic_no(n, "no window to it");
    O(n)->id = rb(n, CHIPID); O(n)->rev = rb(n, CHIPREV) >> 4; if (O(n)->id < 0xB0 || O(n)->id > 0xB2) return nic_no(n, "not a Yukon"); n->mdr = mdr; n->mdw = mdw; n->gig = 1;
    for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, MAC1 + i);
    return nic_go(n, 128, 32, 128, 32);
}
static const struct dev_id ids[] = { { 0x11AB, 0x4320, 0, 0, 0 }, { 0x11AB, 0x5005, 0, 0, 0 }, { 0x1148, 0x4300, 0, 0, 0 }, { 0x1148, 0x4320, 0, 0, 0 }, { 0x1186, 0x4C00, 0, 0, 0 }, { 0x1186, 0x4B01, 0, 0, 0 }, { 0x1371, 0x434E, 0, 0, 0 }, { 0x1737, 0x1064, 0, 0, 0 }, { 0x10B7, 0x1700, 0, 0, 0 }, { 0x10B7, 0x80EB, 0, 0, 0 } };
static const struct driver yukon = { "yukon", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(yukon);
