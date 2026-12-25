// Intel's 100 megabit cards: the PRO/100 family and the one inside their chipsets until about 2005.
// Two lists in memory, one with things to do and one with places to put what arrives. Intel's own manual for these is public.
#include "nic.h"
#include "nicids.h"
enum { STATUS = 0, ACK = 1, CMD = 2, MASK = 3, PTR = 4, PORT = 8, ROM = 0xE, MDI = 0x10 };
#define HEAD 16u                                        // the card writes this much in front of a frame
struct own { u32 last; };
static u32 *cb(struct nic *n, u32 i) { return (u32 *)n->td.virt + i * 8; }
static u32 cba(struct nic *n, u32 i) { return (u32)n->td.phys + i * 32; }
static volatile u32 *fd(struct nic *n, u32 i) { return (volatile u32 *)rxb(n, i); }
static void order(struct nic *n, u32 c, u32 p) { for (int i = 0; i < 2000 && rb(n, CMD); i++) delay_us(2); wl(n, PTR, p); wb(n, CMD, c); }
static int mdr(struct nic *n, int reg) { wl(n, MDI, 2u << 26 | (u32)n->phy << 21 | (u32)reg << 16); return until(n, MDI, B(28), B(28), 5) ? (int)(rl(n, MDI) & 0xFFFF) : -1; }
static void mdw(struct nic *n, int reg, int v) { wl(n, MDI, 1u << 26 | (u32)n->phy << 21 | (u32)reg << 16 | (u32)(v & 0xFFFF)); until(n, MDI, B(28), B(28), 5); }

// The little chip that remembers the address, one bit at a time
static void rom_bit(struct nic *n, u32 v) { ww(n, ROM, 2 | v << 2); delay_us(4); ww(n, ROM, 3 | v << 2); delay_us(4); ww(n, ROM, 2 | v << 2); delay_us(4); }
static u16 rom(struct nic *n, u32 a, int *bits) {
    u16 v = 0; ww(n, ROM, 2); delay_us(4); rom_bit(n, 1); rom_bit(n, 1); rom_bit(n, 0);
    int w = *bits ? *bits : 10, k = 0; for (; k < w; k++) { rom_bit(n, *bits ? a >> (w - 1 - k) & 1 : 0); if (!*bits && !(rw(n, ROM) & 8)) { *bits = ++k; break; } }
    for (int i = 0; i < 16; i++) { ww(n, ROM, 3); delay_us(4); v = (u16)(v << 1 | (rw(n, ROM) >> 3 & 1)); ww(n, ROM, 2); delay_us(4); }
    ww(n, ROM, 0); delay_us(4); return v;
}
static void e_stop(struct nic *n) { wl(n, PORT, 2); delay_us(50); wl(n, PORT, 0); delay_us(50); wb(n, MASK, 1); }
static void arm(struct nic *n, u32 i) {                 // this one's the end of the list now, the one before isn't any more
    volatile u32 *d = fd(n, i), *b = fd(n, (i + n->nrx - 1) % n->nrx); d[1] = (u32)rxa(n, (i + 1) % n->nrx); d[2] = ~0u; d[3] = 1520u << 16; fence(); d[0] = 0xC000u << 16; fence(); b[0] &= ~(0xC000u << 16);
}
static int done(struct nic *n, u32 i) { for (int k = 0; k < 500 && !(cb(n, i)[0] & 0x8000); k++) delay_us(20); return cb(n, i)[0] & 0x8000 ? 0 : -1; }
static int e_start(struct nic *n) {
    // how we want it, in the order the manual lists it
    static const u8 how[24] = { 22, 8, 0, 0, 0, 0, 0x32, 3, 1, 0, 0x2E, 0, 0x60, 0, 0xF2, 0x48, 0, 0x40, 0xF2, 0x80, 0x3F, 0x0D };
    for (u32 i = 0; i < n->nrx; i++) { fd(n, i)[0] = 0; } for (u32 i = 0; i < n->nrx; i++) arm(n, i);
    memset(n->td.virt, 0, n->ntx * 32); u32 a = n->ntx - 2, b = n->ntx - 1;      // the last two, since frames start at the front
    order(n, 0x60, 0); order(n, 0x06, 0);
    cb(n, a)[0] = 1u << 16; cb(n, a)[1] = cba(n, b); memcpy(cb(n, a) + 2, n->nif.mac, 6);
    cb(n, b)[0] = 0x4002u << 16; cb(n, b)[1] = cba(n, 0); memcpy(cb(n, b) + 2, how, 22); fence();
    order(n, 0x10, cba(n, a)); if (done(n, a) || done(n, b)) return -1;
    ((struct own *)n->x)->last = b; order(n, 1, (u32)rxa(n, 0)); mii_find(n); mii_go(n); wb(n, MASK, 0); return 0;
}
static void e_send(struct nic *n, u32 i, u32 len) {
    struct own *o = n->x; u32 *c = cb(n, i); c[1] = cba(n, (i + 1) % n->ntx); c[2] = cba(n, i) + 16; c[3] = 1u << 24 | 0x20u << 16; c[4] = (u32)txa(n, i); c[5] = len | B(16); fence();
    c[0] = 0x400Cu << 16; fence(); __atomic_and_fetch(cb(n, o->last), ~(0x4000u << 16), __ATOMIC_SEQ_CST); o->last = i; order(n, 0x20, 0);      // stop here for now, and don't stop there any more
}
static int e_sent(struct nic *n, u32 i) { return cb(n, i)[0] >> 15 & 1; }
static void e_poll(struct nic *n) {
    for (u32 k = 0; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx, s = fd(n, i)[0]; if (!(s & 0x8000)) break; fence(); nic_in(n, rxb(n, i) + HEAD, s & 0x2000 ? (int)(fd(n, i)[3] & 0x3FFF) : 0); arm(n, i); }
    if ((rb(n, STATUS) >> 2 & 15) != 4 && !(fd(n, n->rp % n->nrx)[0] & 0x8000)) order(n, 1, (u32)rxa(n, n->rp % n->nrx));       // ran out of places and stopped
}
static int e_irq(struct nic *n) { u32 s = rb(n, ACK); if (!s || s == 0xFF) return 0; wb(n, ACK, s); return NIC_WORK; }
static int e_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "status %04x cmd %04x ptr %08x next %08x, phy %d: %x %x %x", rw(n, STATUS), rw(n, CMD), rl(n, PTR), fd(n, n->rp % n->nrx)[0], n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "e100", e_start, e_stop, e_send, e_sent, e_poll, e_irq, mii_look, e_tell };
static const struct { u16 id; const char *s; } names[] = {
#define X(v, d, s) { d, s },
    NIC_E100(X)
#undef X
};
static int probe(struct device *d) {
    const char *s = "Intel PRO/100"; for (u32 i = 0; i < ARRLEN(names); i++) if (names[i].id == d->pci.device) s = names[i].s;
    struct nic *n = nic_new(d, &ops, s, sizeof(struct own)); if (!n) return -1; if (nic_map(n, 0) && nic_port(n, 1)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; e_stop(n); int bits = 0; rom(n, 0, &bits); if (!bits) bits = 6;
    for (u32 i = 0; i < 3; i++) { u16 v = rom(n, i, &bits); n->nif.mac[i * 2] = (u8)v; n->nif.mac[i * 2 + 1] = (u8)(v >> 8); }
    return nic_go(n, 64, 4, 64, 32);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_E100(X)
#undef X
};
static const struct driver e100 = { "e100", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(e100);
