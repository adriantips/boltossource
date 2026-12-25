// 3Com's 3c900 and 3c905 family, the cards that wouldn't die. Eight pages of registers behind one window, and a manual that explains them all.
#include "nic.h"
#include "nicids.h"
enum { CMD = 0xE, STATUS = 0xE, DMACTL = 0x20, DOWN = 0x24, FREE = 0x2F, UP = 0x38 };
enum { BOOM, CYCLONE };
static void cmd(struct nic *n, u32 c, u32 a) { ww(n, CMD, c << 11 | a); }
static int ready(struct nic *n) { for (int i = 0; i < 2000; i++) { if (!(rw(n, STATUS) & 0x1000)) return 1; delay_us(10); } return 0; }
static void win(struct nic *n, u32 w) { cmd(n, 1, w); }
static void wire(struct nic *n, u32 v, int k) { while (k--) { u32 b = 4 | (v >> k & 1) << 1; ww(n, 8, b); delay_us(1); ww(n, 8, b | 1); delay_us(1); } }
static int md(struct nic *n, int reg, int v) {
    win(n, 4); wire(n, ~0u, 32); wire(n, (v < 0 ? 6u : 5u) << 10 | (u32)n->phy << 5 | (u32)reg, 14); if (v >= 0) { wire(n, 2, 2); wire(n, (u32)v, 16); ww(n, 8, 0); win(n, 7); return 0; }
    u32 r = 0; for (int i = 0; i < 18; i++) { ww(n, 8, 0); delay_us(1); if (i) r = r << 1 | (rw(n, 8) >> 1 & 1); ww(n, 8, 1); delay_us(1); } ww(n, 8, 0); win(n, 7); return (int)(r & 0xFFFF);
}
static int mdr(struct nic *n, int reg) { return md(n, reg, -1); }
static void mdw(struct nic *n, int reg, int v) { md(n, reg, v & 0xFFFF); }
static u16 rom(struct nic *n, u32 a) { win(n, 0); ww(n, 0xA, 0x80 | a); for (int i = 0; i < 200 && rw(n, 0xA) & 0x8000; i++) delay_us(20); return rw(n, 0xC); }
static void c_stop(struct nic *n) { cmd(n, 14, 0); cmd(n, 15, 0); cmd(n, 0, 4); nap(2); ready(n); cmd(n, 13, 0x7FF); }                                  // everything but the network side of things forgets where it was
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[0] = (u32)n->rd.phys + (i + 1) % n->nrx * 16; d[2] = (u32)rxa(n, i); d[3] = B(31) | 1536; fence(); d[1] = 0; }
static int c_start(struct nic *n) {
    if (rw(n, STATUS) == 0xFFFF) return -1; win(n, 2); for (u32 i = 0; i < 6; i++) wb(n, i, n->nif.mac[i]);
    win(n, 3); u32 c = rl(n, 0); wl(n, 0, (c & ~(15u << 20)) | (n->kind == CYCLONE ? 8u : 6u) << 20); cmd(n, 11, 0); ready(n); cmd(n, 5, n->kind == CYCLONE ? 4 : 0); ready(n);
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); memset(n->td.virt, 0, n->ntx * 16); wl(n, UP, (u32)n->rd.phys); wl(n, DOWN, 0); wb(n, FREE, 6);
    cmd(n, 16, 7); cmd(n, 9, 0); cmd(n, 4, 0); win(n, 7); cmd(n, 13, 0x7FF); cmd(n, 15, 0x7FF); cmd(n, 14, 0x603); n->phy = 24;
    if ((mdr(n, 1) == 0 || mdr(n, 1) == 0xFFFF) && !mii_find(n)) { n->phy = -1; win(n, 3); wl(n, 0, c & ~(15u << 20)); win(n, 4); ww(n, 0xA, rw(n, 0xA) | 0xC0); } else mii_go(n);        // a 3c900 has nobody to ask, it's 10 Mbit and that's that
    win(n, 7); return 0;
}
static void c_send(struct nic *n, u32 i, u32 len) {     // stop it for a moment, hang the frame on the end, let it go
    u32 *d = (u32 *)n->td.virt + i * 4, me = (u32)n->td.phys + i * 16; d[0] = 0; d[2] = (u32)txa(n, i); d[3] = B(31) | len; d[1] = B(31) | (n->kind == CYCLONE ? B(28) : len); fence();
    cmd(n, 6, 2); ready(n); if (n->wp != n->dp) ((u32 *)n->td.virt)[(i + n->ntx - 1) % n->ntx * 4] = me; fence(); if (!rl(n, DOWN)) wl(n, DOWN, me); cmd(n, 6, 3);
}
static int c_sent(struct nic *n, u32 i) { if (n->kind == CYCLONE) return ((volatile u32 *)n->td.virt)[i * 4 + 1] >> 16 & 1; u32 at = rl(n, DOWN); return !at || (at - (u32)n->td.phys) / 16 != i; }
static void c_poll(struct nic *n) {
    u32 k = 0; for (; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4 + 1]; if (!(s & 0x8000)) break; fence(); nic_in(n, rxb(n, i), s & 0x4000 ? 0 : (int)(s & 0x1FFF)); arm(n, i); }
    if (k) cmd(n, 6, 1); u32 s = rb(n, 0x1B); if (s & 0x80 && s != 0xFF) { wb(n, 0x1B, 0); if (s & 0x30) { cmd(n, 11, 0); ready(n); } if (s & 0x3C) cmd(n, 9, 0); }        // it wants to hear that we know something went wrong
}
static int c_irq(struct nic *n) { u32 s = rw(n, STATUS); if (!(s & 1) || s == 0xFFFF) return 0; cmd(n, 13, s & 0x7FF); return NIC_WORK; }
static void c_link(struct nic *n) {
    if (n->phy < 0) { win(n, 4); n->mbps = rw(n, 0xA) & 0x800 ? 10 : 0; n->full = 0; win(n, 7); return; }
    mii_look(n); if (!n->mbps) return; win(n, 3); u32 c = rw(n, 6), w = n->full ? c | 0x20 : c & ~0x20u; if (w != c) ww(n, 6, w); win(n, 7);
}
static int c_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "status %04x dma %08x down %08x up %08x, phy %d: %x %x %x", rw(n, STATUS), rl(n, DMACTL), rl(n, DOWN), rl(n, UP), n->phy, n->phy < 0 ? 0 : mdr(n, 0), n->phy < 0 ? 0 : mdr(n, 1), n->phy < 0 ? 0 : mdr(n, 2)); }
static const struct nicops ops = { "3com", c_start, c_stop, c_send, c_sent, c_poll, c_irq, c_link, c_tell };
static int probe(struct device *d) {
    u16 id = d->pci.device; struct nic *n = nic_new(d, &ops, id >= 0x9200 && id < 0x9300 ? "3Com 3c905C" : id == 0x9055 ? "3Com 3c905B" : "3Com EtherLink XL", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    n->kind = id == 0x9000 || id == 0x9001 || id == 0x9050 || id == 0x9051 ? BOOM : CYCLONE; n->mdr = mdr; n->mdw = mdw; for (u32 i = 0; i < 3; i++) { u16 v = rom(n, 10 + i); n->nif.mac[i * 2] = (u8)(v >> 8); n->nif.mac[i * 2 + 1] = (u8)v; }
    return nic_go(n, 64, 16, 64, 16);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_3COM(X)
#undef X
};
static const struct driver threecom = { "3com", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(threecom);
