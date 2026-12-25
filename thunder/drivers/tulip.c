// DEC's Tulip and everybody who copied it: ADMtek, Davicom, Macronix, Lite-On, ASIX, Conexant, Xircom. Also what Hyper-V and Parallels pretend to have.
#include "nic.h"
#include "nicids.h"
enum { BUS = 0, TXGO = 1, RXGO = 2, RXL = 3, TXL = 4, STAT = 5, MODE = 6, INTS = 7, WIRES = 9, SIAST = 12, SIA0 = 13, SIA1 = 14, SIA2 = 15 };
enum { DEC, COMET, DAVICOM };
static u32 cr(struct nic *n, u32 r) { return rl(n, r * 8); }
static void cw(struct nic *n, u32 r, u32 v) { wl(n, r * 8, v); }
static void wire(struct nic *n, u32 v, int k) { while (k--) { u32 b = (v >> k & 1) << 17; cw(n, WIRES, b); delay_us(1); cw(n, WIRES, b | 1u << 16); delay_us(1); } }
static int md(struct nic *n, int reg, int v) {
    wire(n, ~0u, 32); wire(n, (v < 0 ? 6u : 5u) << 10 | (u32)n->phy << 5 | (u32)reg, 14); if (v >= 0) { wire(n, 2, 2); wire(n, (u32)v, 16); return 0; }
    u32 r = 0; for (int i = 0; i < 18; i++) { cw(n, WIRES, 1u << 18); delay_us(1); if (i) r = r << 1 | (cr(n, WIRES) >> 19 & 1); cw(n, WIRES, 1u << 18 | 1u << 16); delay_us(1); } cw(n, WIRES, 0); return (int)(r & 0xFFFF);
}
static int mdr(struct nic *n, int reg) { if (n->kind == COMET) return reg < 7 ? (int)(rl(n, 0xB4 + (u32)reg * 4) & 0xFFFF) : 0; return md(n, reg, -1); }        // ADMtek just gives you the registers
static void mdw(struct nic *n, int reg, int v) { if (n->kind == COMET) { if (reg < 7) wl(n, 0xB4 + (u32)reg * 4, (u32)v & 0xFFFF); } else md(n, reg, v & 0xFFFF); }
static u16 rom(struct nic *n, u32 a, int bits) {
    u32 v = 0x4801, r = 0; cw(n, WIRES, 0x4800); cw(n, WIRES, v); delay_us(5); u32 c = 6u << bits | a;
    for (int i = bits + 2; i >= 0; i--) { u32 b = v | (c >> i & 1) << 2; cw(n, WIRES, b); delay_us(5); cw(n, WIRES, b | 2); delay_us(5); }
    cw(n, WIRES, v); delay_us(5); for (int i = 0; i < 16; i++) { cw(n, WIRES, v | 2); delay_us(5); r = r << 1 | (cr(n, WIRES) >> 3 & 1); cw(n, WIRES, v); delay_us(5); }
    cw(n, WIRES, 0x4800); cw(n, WIRES, 0); return (u16)r;
}
static void t_stop(struct nic *n) { cw(n, INTS, 0); cw(n, MODE, cr(n, MODE) & ~0x2002u); nap(2); cw(n, BUS, 1); delay_us(100); cw(n, BUS, 0); delay_us(100); cw(n, STAT, ~0u); }
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[1] = 1536 | B(24); d[2] = (u32)rxa(n, i); d[3] = (u32)n->rd.phys + (i + 1) % n->nrx * 16; fence(); d[0] = B(31); }
static int t_start(struct nic *n) {
    if (cr(n, STAT) == ~0u) return -1; const u8 *m = n->nif.mac;
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); for (u32 i = 0; i < n->ntx; i++) { u32 *d = (u32 *)n->td.virt + i * 4; d[0] = d[1] = 0; d[2] = (u32)txa(n, i); d[3] = (u32)n->td.phys + (i + 1) % n->ntx * 16; }
    cw(n, BUS, 0x8000); cw(n, RXL, (u32)n->rd.phys); cw(n, TXL, (u32)n->td.phys);
    u32 mode = B(25) | 0x2002 | 0x80 | B(21); int mii = mii_find(n);                          // whole frames only, and every group
    if (n->kind == COMET) { wl(n, 0xA4, m[0] | (u32)m[1] << 8 | (u32)m[2] << 16 | (u32)m[3] << 24); wl(n, 0xA8, m[4] | (u32)m[5] << 8); wl(n, 0xAC, ~0u); wl(n, 0xB0, ~0u); }
    else {                                              // the list of who's welcome goes in like a frame. Our own name, and everybody's
        u32 *b = (u32 *)txb(n, 0); for (u32 i = 0; i < 16; i++) for (u32 k = 0; k < 3; k++) b[i * 3 + k] = i == 1 ? 0xFFFF : m[k * 2] | (u32)m[k * 2 + 1] << 8;
        u32 *d = n->td.virt; d[1] = B(27) | B(24) | 192; d[0] = B(31); n->wp = 1; n->moved = now_ns();
    }
    if (mii) mode |= B(18) | (n->kind == DEC ? B(19) : 0);
    else if (n->pd.device == 0x0019) { cw(n, SIA0, 0); cw(n, SIA1, 0x3FFFF); cw(n, SIA2, 8); cw(n, SIA0, 1); }                // no chip for the cable side, it does that itself
    n->phy = mii ? n->phy : -1; cw(n, MODE, mode & ~2u); cw(n, STAT, ~0u); cw(n, INTS, 0x1A0E1); cw(n, MODE, mode); cw(n, TXGO, 1); cw(n, RXGO, 1); if (mii) mii_go(n); return 0;
}
static void t_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; d[1] = 7u << 29 | B(24) | len; fence(); d[0] = B(31); fence(); cw(n, TXGO, 1); }
static int t_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 4] >> 31); }
static void t_poll(struct nic *n) { u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4]; if (s >> 31) break; fence(); nic_in(n, rxb(n, i), s & 0x8000 || (s & 0x300) != 0x300 ? 0 : (int)(s >> 16 & 0x3FFF) - 4); arm(n, i); } if (k) cw(n, RXGO, 1); }
static int t_irq(struct nic *n) { u32 s = cr(n, STAT); if (!(s & 0x1FFFF) || s == ~0u) return 0; cw(n, STAT, s & 0x1FFFF); return NIC_WORK | (s & 0x1000 ? NIC_LINK : 0); }
static void t_link(struct nic *n) {
    if (n->phy >= 0) mii_look(n); else { u32 s = cr(n, SIAST); n->mbps = n->pd.device == 0x0019 && (s & 6) == 6 && !n->nif.rx_packets ? 0 : 100; if (n->pd.device == 0x0019 && !(s & 4)) n->mbps = 10; n->full = 0; }
    if (!n->mbps) return; u32 m = cr(n, MODE), w = (m & ~(B(22) | B(9))) | (n->mbps == 10 ? B(22) : 0) | (n->full ? B(9) : 0);
    if (n->phy >= 0 && w != m) { cw(n, MODE, m & ~0x2002u); for (int i = 0; i < 200 && cr(n, STAT) & 0x7E0000; i++) delay_us(10); cw(n, MODE, w); cw(n, RXGO, 1); cw(n, TXGO, 1); }
}
static int t_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "bus %08x status %08x mode %08x missed %08x sia %08x %08x %08x, phy %d: %x %x", cr(n, BUS), cr(n, STAT), cr(n, MODE), cr(n, 8), cr(n, SIAST), cr(n, SIA0), cr(n, SIA1), n->phy, n->phy >= 0 ? mdr(n, 0) : 0, n->phy >= 0 ? mdr(n, 1) : 0); }
static const struct nicops ops = { "tulip", t_start, t_stop, t_send, t_sent, t_poll, t_irq, t_link, t_tell };
static int probe(struct device *d) {
    u16 v = d->pci.vendor, id = d->pci.device; int comet = v == 0x1317 || (v == 0x1113 && (id == 0x1216 || id == 0x9511)) || v == 0x13D1 || (v == 0x10B7 && id == 0x9300);
    struct nic *n = nic_new(d, &ops, comet ? "ADMtek AN983" : v == 0x1282 ? "Davicom DM9102" : v == 0x115D ? "Xircom CardBus" : v == 0x1011 ? "DEC Tulip" : "Tulip copy", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    n->kind = comet ? COMET : v == 0x1282 ? DAVICOM : DEC; n->mdr = mdr; n->mdw = mdw; u32 pm = pci_read32(&n->pd, 0x40); if (v == 0x1011 && pm & 0xC0000000) { pci_write32(&n->pd, 0x40, pm & ~0xC0000000u); nap(20); } cw(n, BUS, 1); delay_us(100); cw(n, BUS, 0); delay_us(100);
    u8 *m = n->nif.mac;
    if (comet) { u32 a = rl(n, 0xA4), b = rl(n, 0xA8); memcpy(m, &a, 4); memcpy(m + 4, &b, 2); }
    else for (int bits = 6; bits <= 8 && !nic_ok(m); bits += 2) for (u32 at = 10; ; at = 0) { for (u32 i = 0; i < 3; i++) { u16 w = rom(n, at + i, bits); m[i * 2] = (u8)w; m[i * 2 + 1] = (u8)(w >> 8); } if ((nic_ok(m) && (m[0] | m[1] | m[2])) || !at) break; }       // new ones keep it at 20, old ones at the start
    return nic_go(n, 64, 16, 64, 16);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_TULIP(X)
#undef X
};
static const struct driver tulip = { "tulip", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(tulip);
