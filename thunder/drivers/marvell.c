// Marvell Yukon 2: 88E8035 to 88E8075. Every other laptop and Asus board between 2005 and 2010.
// Three lists: frames out, empty places in, and one where it writes down what happened to either.
#include "nic.h"
#include "nicids.h"
enum { CTST = 4, POWER = 7, IMSK = 0xC, HWMSK = 0x14, ISRC2 = 0x1C, ICR = 0x2C, MAC1 = 0x100, CHIPREV = 0x11A, CHIPID = 0x11B, RAMSIZE = 0x11C, GATE = 0x11D, CLOCK = 0x120, TST1 = 0x158, GPIO = 0x15C, RAMTO = 0x190, RAMCTL = 0x1A0, TXARB = 0x210, QUEUE = 0x400, PREF = 0x450, RAMBUF = 0x800, RXF = 0xC40, TXF = 0xD40, STAT = 0xE80, GMACCTL = 0xF00, GPHYCTL = 0xF04, GMACMSK = 0xF0C, GMACLINK = 0xF10, PCICFG = 0x1C00, GMAC = 0x2800 };
enum { QRX = 0, QTX = 0x280, XL = 0xB3, ECU = 0xB4, EX = 0xB5, EC = 0xB6, FE = 0xB7, FEP = 0xB8 };
#define NST 1024u
struct own { struct dma_buf st; u32 id, rev, at, sentto, gp; };
static struct own *O(struct nic *n) { return n->x; }
static int smi(struct nic *n, u32 bit, u32 want) { for (int i = 0; i < 2000; i++) { if ((rw(n, GMAC + 0x80) & bit) == want) return 1; delay_us(5); } return 0; }
static int mdr(struct nic *n, int reg) { ww(n, GMAC + 0x80, (u32)reg << 6 | 0x20); return smi(n, 0x10, 0x10) ? rw(n, GMAC + 0x84) : 0xFFFF; }
static void mdw(struct nic *n, int reg, int v) { ww(n, GMAC + 0x84, (u32)v); ww(n, GMAC + 0x80, (u32)reg << 6); smi(n, 8, 0); }

static void m_stop(struct nic *n) {
    wl(n, IMSK, 0); (void)rl(n, IMSK); wb(n, CTST, 1); wb(n, CTST, 2); wb(n, CTST, 8);                       // the whole chip starts over, and then its bus side
    wb(n, POWER, 0xA6); wl(n, CLOCK, 1); wb(n, GATE, 0);                                                     // power from the slot, clocks for everybody
    wb(n, TST1, 2); wl(n, PCICFG + 0x40, rl(n, PCICFG + 0x40) & ~(3u << 26)); u32 id = rb(n, CHIPID);       // the cable side can sleep. Not now
    if (id == ECU || id >= FEP || id == EX) { wl(n, PCICFG + 0x80, 0); wl(n, PCICFG + 0x84, rl(n, PCICFG + 0x84) & 0xF000F0); wl(n, PCICFG + 0x94, 0); wl(n, GPIO, rl(n, GPIO) | B(13)); }
    wb(n, TST1, 1); wb(n, GMACLINK, 1); wb(n, GMACLINK, 2); ww(n, CTST, 1u << 12);                           // and its little processor stays out of it
    wb(n, GPHYCTL, 1); delay_us(10); wb(n, GPHYCTL, 2); wb(n, GMACCTL, 1); wb(n, GMACCTL, 2 | 4); nap(5);
}
static void list(struct nic *n, u32 q, u64 a, u32 cnt) {
    wl(n, QUEUE + q + 0x34, 0x16); wl(n, QUEUE + q + 0x34, 0xD28); wl(n, QUEUE + q + 0x34, 0x80); ww(n, QUEUE + q + 0x40, 0x600);        // out of reset, on, and get going at this much
    wl(n, PREF + q, 1); wl(n, PREF + q, 2); wl(n, PREF + q + 8, (u32)a); wl(n, PREF + q + 12, (u32)(a >> 32)); ww(n, PREF + q + 4, cnt - 1); wl(n, PREF + q, 8); (void)rl(n, PREF + q);
}
static void ram(struct nic *n, u32 q, u32 from, u32 kb, int in) {        // in 8 byte steps
    wb(n, RAMBUF + q + 0x28, 2); u32 a = from * 128, e = (from + kb) * 128 - 1; wl(n, RAMBUF + q, a); wl(n, RAMBUF + q + 4, e); wl(n, RAMBUF + q + 8, a); wl(n, RAMBUF + q + 12, a);
    if (in) { wl(n, RAMBUF + q + 16, kb * 128 - 256); wl(n, RAMBUF + q + 20, kb * 128 / 4); } else wb(n, RAMBUF + q + 0x28, 0x20);
    wb(n, RAMBUF + q + 0x28, 8); (void)rb(n, RAMBUF + q + 0x28);
}
static int m_start(struct nic *n) {
    struct own *o = O(n); if (rb(n, CHIPID) == 0xFF) return -1; if (!o->st.virt && dma_alloc(NST * 8, &o->st)) return -1;
    memset(o->st.virt, 0, NST * 8); memset(n->td.virt, 0, n->ntx * 8); o->at = o->sentto = o->gp = 0; const u8 *m = n->nif.mac;
    for (u32 i = 0; i < 12; i++) wb(n, RAMTO + i, 36); wb(n, RAMCTL, 2); wb(n, TXARB, 2);
    ww(n, GMAC + 4, 0); mii_go(n); (void)rb(n, GMACCTL + 8); ww(n, GMAC + 0x88, rw(n, GMAC + 0x88) & ~0x20);
    ww(n, GMAC + 0xC, 0x8000 | 0x4000 | 0x2000); ww(n, GMAC + 8, 4 << 10); ww(n, GMAC + 0x10, 0xFFFF); ww(n, GMAC + 0x14, 3 << 14 | 11 << 9 | 28 << 4 | 4); ww(n, GMAC + 0x18, 28 << 11 | 0x1E);
    for (u32 k = 0; k < 2; k++) for (u32 i = 0; i < 3; i++) ww(n, GMAC + 0x1C + k * 12 + i * 4, m[i * 2] | (u32)m[i * 2 + 1] << 8);
    for (u32 i = 0; i < 4; i++) ww(n, GMAC + 0x34 + i * 4, 0xFFFF); for (u32 i = 0; i < 3; i++) ww(n, GMAC + 0x50 + i * 4, 0); wb(n, GMACMSK, 0);
    wl(n, RXF + 8, 1); wl(n, RXF + 8, 2); wl(n, RXF + 8, 8 | 0x80); wl(n, RXF + 12, 0x187B); ww(n, RXF + 16, 11); wl(n, TXF + 8, 1); wl(n, TXF + 8, 2); wl(n, TXF + 8, 8);        // drop what's damaged
    u32 kb = rb(n, RAMSIZE) * 4u; if (kb) { u32 r = kb * 2 / 3 & ~7u; ram(n, QRX, 0, r, 1); ram(n, QTX, r, kb - r, 0); } else { wl(n, TXF + 8, B(30)); wb(n, RXF + 0x18, 0x80); wb(n, RXF + 0x1A, 0x60); }
    wl(n, STAT, 1); wl(n, STAT, 2); wl(n, STAT + 8, (u32)o->st.phys); wl(n, STAT + 12, (u32)(o->st.phys >> 32)); ww(n, STAT + 4, NST - 1); ww(n, STAT + 0x18, 10); wb(n, STAT + 0x2C, 16); wb(n, STAT + 0x2D, 16);
    wl(n, STAT + 0x40, 125 * 100); wl(n, STAT + 0x30, 125 * 20); wl(n, STAT + 0x50, 125 * 20); wl(n, STAT, 8); wb(n, STAT + 0x48, 4); wb(n, STAT + 0x38, 4); wb(n, STAT + 0x58, 4);
    list(n, QTX, n->td.phys, n->ntx); list(n, QRX, n->rd.phys, n->nrx); wl(n, QUEUE + QRX + 0x34, B(12) | B(14));
    for (u32 i = 0; i < n->nrx; i++) { u32 *d = (u32 *)n->rd.virt + i * 2; d[0] = (u32)rxa(n, i); fence(); d[1] = 0xC1000000 | 1536; } fence(); ww(n, PREF + QRX + 0x14, n->nrx - 1);
    wl(n, HWMSK, 0); wl(n, IMSK, B(30)); (void)rl(n, IMSK); wl(n, ICR, 2); return 0;
}
static void m_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 2; d[0] = (u32)txa(n, i); fence(); d[1] = 0xC1800000 | len; fence(); ww(n, PREF + QTX + 0x14, (i + 1) % n->ntx); }
static int m_sent(struct nic *n, u32 i) { return (O(n)->sentto - i) % n->ntx - 1 < (n->wp - n->dp); }
static void m_poll(struct nic *n) {
    struct own *o = O(n); u32 k = 0, got = 0; volatile u32 *s = o->st.virt;
    for (; k < NST; k++, o->at = (o->at + 1) % NST) {
        volatile u32 *d = s + o->at * 2; u32 c = d[1], w; if (!(c >> 31)) break; fence(); w = d[0]; d[1] = 0;
        switch (c >> 24 & 0x7F) {
        case 0x60: { u32 i = n->rp % n->nrx, l = c & 0xFFFF; nic_in(n, rxb(n, i), w & 0x187B || !(w & 0x100) || l != w >> 16 ? 0 : (int)l); fence(); ((u32 *)n->rd.virt)[i * 2 + 1] = 0xC1000000 | 1536; n->rp++; got++; break; }
        case 0x68: o->sentto = w & 0xFFF; break; }
    }
    if (got) { fence(); ww(n, PREF + QRX + 0x14, (n->rp + n->nrx - 1) % n->nrx); }
}
static int m_irq(struct nic *n) { u32 s = rl(n, ISRC2); if (!s || s == ~0u) return 0; if (s & B(30)) wl(n, STAT, 0x10); wl(n, ICR, 2); return NIC_WORK; }
static void m_link(struct nic *n) {
    struct own *o = O(n); mii_look(n); u32 v = 0; if (n->mbps) v = 0x1800 | 7 | (n->full ? 0x20 : 0) | (n->mbps == 1000 ? 0x88 : n->mbps == 100 ? 8 : 0);
    if (v != o->gp) { o->gp = v; ww(n, GMAC + 4, v); (void)rw(n, GMAC + 4); }
}
static int m_tell(struct nic *n, char *b, int cap) { struct own *o = O(n); return snprintf(b, (u64)cap, "chip %02x rev %x ram %u KB, isr %08x hw %08x gp %04x/%04x rxf %08x txf %08x, rx put %u get %u, tx put %u get %u done %u, status put %u at %u, phy %x %x %x %x", o->id, o->rev, rb(n, RAMSIZE) * 4u, rl(n, 8), rl(n, 0x10), rw(n, GMAC + 4), rw(n, GMAC), rl(n, RXF + 8), rl(n, TXF + 8), rw(n, PREF + QRX + 0x14), rw(n, PREF + QRX + 0x10), rw(n, PREF + QTX + 0x14), rw(n, PREF + QTX + 0x10), o->sentto, rw(n, STAT + 0x1C), o->at, mdr(n, 0), mdr(n, 1), mdr(n, 2), mdr(n, 17)); }
static const struct nicops ops = { "marvell", m_start, m_stop, m_send, m_sent, m_poll, m_irq, m_link, m_tell };
static const struct { u16 id; const char *s; } names[] = {
#define X(v, d, s) { d, s },
    NIC_YUKON(X)
#undef X
};
static int probe(struct device *d) {
    const char *s = "Marvell Yukon"; for (u32 i = 0; i < ARRLEN(names); i++) if (names[i].id == d->pci.device) s = names[i].s;
    struct nic *n = nic_new(d, &ops, s, sizeof(struct own)); if (!n) return -1; if (nic_map(n, 0)) return nic_no(n, "no window to it");
    O(n)->id = rb(n, CHIPID); O(n)->rev = rb(n, CHIPREV) >> 4; if (O(n)->id < XL || O(n)->id > 0xBF) return nic_no(n, "not a Yukon 2"); n->mdr = mdr; n->mdw = mdw; n->gig = O(n)->id != FE && O(n)->id != FEP;
    for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, MAC1 + i);
    return nic_go(n, 256, 8, 256, 8);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_YUKON(X)
#undef X
};
static const struct driver marvell = { "marvell", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(marvell);
