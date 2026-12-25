// Intel's gigabit cards, from the ones in Pentium 4 PCs to the 2.5 gigabit ones of today. Twenty years, and the registers barely moved.
#include "nic.h"
#include "nicids.h"
enum { E1000, E1000E, ICH, PCH, IGB, IGC };             // ICH and PCH live in the chipset and share their flash and their wire with Intel's own firmware
enum { CTRL = 0, STATUS = 8, EECD = 0x10, EERD = 0x14, CTRL_EXT = 0x18, MDIC = 0x20, KABGTXD = 0x3004, FEXTNVM3 = 0x3C, ITR = 0xC4, RCTL = 0x100, TCTL = 0x400, TIPG = 0x410, MANC = 0x5820, SWFLAG = 0xF00, IOSFPC = 0xF28, TARC0 = 0x3840, H2ME = 0x5B50, FWSM = 0x5B54, MTA = 0x5200, RAL = 0x5400, RAH = 0x5404 };
#define CAUSES (B(7) | B(6) | B(4) | B(2))              // a frame, no room for one, room is getting scarce, the cable
struct own { u32 rq, tq, icr, ims, imc; int kicked; };  // where this one keeps its queues and its interrupts
static struct own *O(struct nic *n) { return n->x; }
static int adv(struct nic *n) { return n->kind >= IGB; }

// The chipset ones share the wire to the cable chip with the management engine, so ask first
static int grab(struct nic *n) { if (n->kind != ICH && n->kind != PCH) return 1; if (!until(n, SWFLAG, B(5), 0, 100)) return 0; wl(n, SWFLAG, rl(n, SWFLAG) | B(5)); return until(n, SWFLAG, B(5), B(5), 100); }
static void drop(struct nic *n) { if (n->kind == ICH || n->kind == PCH) wl(n, SWFLAG, rl(n, SWFLAG) & ~B(5)); }
static int phy(struct nic *n, int reg, int v) {         // v < 0 reads
    if (!grab(n)) return -1;
    wl(n, MDIC, (v < 0 ? 2u << 26 : 1u << 26 | (u32)v) | (u32)n->phy << 21 | (u32)reg << 16);
    int ok = until(n, MDIC, B(28), B(28), 5); u32 r = rl(n, MDIC); drop(n); return !ok || r & B(30) ? -1 : (int)(r & 0xFFFF);
}
static int  mdr(struct nic *n, int reg) { return phy(n, reg, -1); }
static void mdw(struct nic *n, int reg, int v) { phy(n, reg, v); }

// Since 2013 they can sleep so deeply that nothing gets through to the cable chip. Windows leaves them like that.
static void rouse(struct nic *n) {
    if (rl(n, FWSM) & B(15)) {                          // the management engine does it for us
        wl(n, H2ME, (rl(n, H2ME) & ~B(11)) | B(12)); until(n, FWSM, B(10), 0, 1200); wl(n, H2ME, rl(n, H2ME) & ~B(12)); return;
    }
    if (mdr(n, 2) > 0) return;
    if (!grab(n)) return;                               // pull its power pin for a moment
    wl(n, CTRL_EXT, rl(n, CTRL_EXT) | B(11)); wl(n, FEXTNVM3, (rl(n, FEXTNVM3) & ~(B(26) | B(27))) | B(27));
    u32 c = rl(n, CTRL); wl(n, CTRL, (c | B(16)) & ~B(17)); delay_us(20); wl(n, CTRL, c & ~(B(16) | B(17))); until(n, CTRL_EXT, B(2), B(2), 60); nap(30);
    wl(n, CTRL_EXT, rl(n, CTRL_EXT) & ~B(11)); drop(n);
}
static void again(struct nic *n) { int c = mdr(n, 0); if (c < 0 || c == 0xFFFF) return; if (c & 0xC00 || !(c & 0x1000)) kprintf("[intel] %s: the cable side was switched off (%x)\n", n->nif.name, c); mdw(n, 0, 0x1200); }      // agree on a speed, from the top
static void i_stop(struct nic *n) {
    wl(n, O(n)->imc, ~0u); (void)rl(n, O(n)->icr); wl(n, RCTL, 0); wl(n, TCTL, B(3)); (void)rl(n, STATUS); nap(10);
    if (n->kind != E1000) { wl(n, CTRL, rl(n, CTRL) | B(2)); until(n, STATUS, B(19), 0, 80); }        // finish what you're writing to memory
    int had = grab(n); wl(n, CTRL, rl(n, CTRL) | (n->kind == IGC ? B(29) : B(26))); nap(n->kind == E1000 ? 5 : 20); if (had && rl(n, SWFLAG) & B(5)) drop(n);
    if (n->kind == ICH || n->kind == PCH) until(n, STATUS, B(9), B(9), 150); else if (n->kind != E1000) until(n, EECD, B(9), B(9), 50);
    wl(n, O(n)->imc, ~0u); (void)rl(n, O(n)->icr);
}
static void arm(struct nic *n, u32 i) { u64 *d = (u64 *)n->rd.virt + i * 2; d[1] = 0; fence(); d[0] = rxa(n, i); }
static int i_start(struct nic *n) {
    struct own *o = O(n); const u8 *m = n->nif.mac; if (rl(n, STATUS) == ~0u) return -1;
    if (n->kind == PCH) rouse(n);
    if (n->kind == ICH) wl(n, KABGTXD, rl(n, KABGTXD) | 0x50000);
    if (n->kind != E1000) wl(n, CTRL_EXT, rl(n, CTRL_EXT) | B(28));                                   // tell the firmware somebody's home
    u32 c = rl(n, CTRL) & ~(B(2) | B(3) | B(7) | B(11) | B(12)); wl(n, CTRL, c | B(6) | (n->kind == E1000 ? B(5) : 0));      // link up, at whatever speed they agree on
    for (int i = 0; i < 32; i++) wl(n, MTA + i * 4, 0);
    wl(n, RAL, (u32)m[0] | (u32)m[1] << 8 | (u32)m[2] << 16 | (u32)m[3] << 24); wl(n, RAH, (u32)m[4] | (u32)m[5] << 8 | B(31));

    for (u32 i = 0; i < n->nrx; i++) arm(n, i);
    memset(n->td.virt, 0, n->ntx * 16);
    wl(n, o->rq, (u32)n->rd.phys); wl(n, o->rq + 4, (u32)(n->rd.phys >> 32)); wl(n, o->rq + 8, n->nrx * 16); wl(n, o->rq + 0x10, 0); wl(n, o->rq + 0x18, 0);
    wl(n, o->tq, (u32)n->td.phys); wl(n, o->tq + 4, (u32)(n->td.phys >> 32)); wl(n, o->tq + 8, n->ntx * 16); wl(n, o->tq + 0x10, 0); wl(n, o->tq + 0x18, 0);
    if (adv(n)) {
        wl(n, o->rq + 0xC, 2 | B(25));                                                                // 2 KB each, one buffer per frame
        wl(n, o->rq + 0x28, 8 | 8 << 8 | 1 << 16 | B(25)); wl(n, o->tq + 0x28, 8 | 1 << 8 | 1 << 16 | B(25));
        if (!until(n, o->rq + 0x28, B(25), B(25), 20) || !until(n, o->tq + 0x28, B(25), B(25), 20)) return -1;
        wl(n, TCTL, (rl(n, TCTL) & ~0xFF0u) | B(1) | B(3) | 15 << 4 | B(24));
    } else {
        if (n->kind != E1000) wl(n, o->tq + 0x28, (rl(n, o->tq + 0x28) & ~0x3F3F3Fu) | B(24) | B(22) | 1 << 16 | 1 << 8 | 31);
        if (n->kind == PCH && !strncmp(n->chip, "Intel I219", 10)) { wl(n, IOSFPC, rl(n, IOSFPC) | B(16)); wl(n, TARC0, (rl(n, TARC0) & ~(B(28) | B(29))) | B(29)); }      // three reads at once and it chokes. Two are fine
        wl(n, TIPG, 8 | 8 << 10 | 6 << 20); wl(n, TCTL, B(1) | B(3) | 15 << 4 | 63 << 12 | (n->kind == E1000 ? 0 : B(28)));
    }
    if (!adv(n)) wl(n, ITR, 200);                                                                     // 20000 calls a second will do
    wl(n, RCTL, B(1) | B(4) | B(15) | B(26)); wl(n, o->rq + 0x18, n->nrx - 1);                        // broadcast, all multicast, and keep the checksum
    (void)rl(n, o->icr); wl(n, o->ims, CAUSES); o->kicked = 0; if (!until(n, STATUS, B(1), B(1), 40)) again(n); return 0;
}
static void i_send(struct nic *n, u32 i, u32 len) {
    u32 *d = (u32 *)n->td.virt + i * 4; u64 a = txa(n, i); d[0] = (u32)a; d[1] = (u32)(a >> 32);
    if (adv(n)) { d[3] = len << 14; d[2] = len | 3u << 20 | B(24) | B(25) | B(27) | B(29); } else { d[3] = 0; d[2] = len | B(24) | B(25) | B(27); }
    fence(); wl(n, O(n)->tq + 0x18, (i + 1) % n->ntx);
}
static int i_sent(struct nic *n, u32 i) { return ((volatile u32 *)n->td.virt)[i * 4 + 3] & 1; }
static void i_poll(struct nic *n) {
    u32 k = 0;
    for (; k < n->nrx; k++, n->rp++) {
        u32 i = n->rp % n->nrx; volatile u32 *d = (volatile u32 *)n->rd.virt + i * 4; u32 st = adv(n) ? d[2] : d[3]; if (!(st & 1)) break; fence();
        int bad = adv(n) ? !!(st & 0x97000000) || !(st & 2) : !!(st & 0x9700) || !(st & 2); nic_in(n, rxb(n, i), bad ? 0 : (int)((adv(n) ? d[3] : d[2]) & 0xFFFF)); arm(n, i);
    }
    if (k) { fence(); wl(n, O(n)->rq + 0x18, (n->rp - 1) % n->nrx); }
}
static int i_irq(struct nic *n) { u32 c = rl(n, O(n)->icr); if (!c || c == ~0u) return 0; return NIC_WORK | (c & B(2) ? NIC_LINK : 0); }
static void i_link(struct nic *n) {
    u32 s = rl(n, STATUS); n->mbps = 0; if (s == ~0u) return;
    if (s & B(1)) { u32 v = s >> 6 & 3; n->mbps = n->kind == IGC && s & B(22) ? 2500 : v == 0 ? 10 : v == 1 ? 100 : 1000; n->full = s & 1; O(n)->kicked = 0; return; }
    if (O(n)->kicked++ == 7) again(n);
}
static int i_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "ctrl %08x status %08x ext %08x rctl %08x tctl %08x fw %08x manc %08x, crc %u missed %u in %u out %u, phy %x %x", rl(n, CTRL), rl(n, STATUS), rl(n, CTRL_EXT), rl(n, RCTL), rl(n, TCTL), n->kind == ICH || n->kind == PCH ? rl(n, FWSM) : 0, rl(n, MANC), rl(n, 0x4000), rl(n, 0x4010), rl(n, 0x4074), rl(n, 0x4080), mdr(n, 0), mdr(n, 1)); }
static const struct nicops ops = { "intel", i_start, i_stop, i_send, i_sent, i_poll, i_irq, i_link, i_tell };

static void address(struct nic *n) {
    u8 *m = n->nif.mac; u32 l = rl(n, RAL), h = rl(n, RAH);
    for (int i = 0; i < 4; i++) m[i] = (u8)(l >> 8 * i); m[4] = (u8)h; m[5] = (u8)(h >> 8); if (nic_ok(m) && l != ~0u) return;
    int sh = strstr(n->chip, "82541") || strstr(n->chip, "82547") || n->kind == E1000E ? 2 : 8, done = sh == 2 ? 2 : 16;      // then straight from the EEPROM
    for (u32 i = 0; i < 3; i++) { wl(n, EERD, i << sh | 1); until(n, EERD, (u32)done, (u32)done, 10); u32 v = rl(n, EERD) >> 16; m[i * 2] = (u8)v; m[i * 2 + 1] = (u8)(v >> 8); }
}
static const struct { u16 id; u8 kind; const char *name; } chips[] = {
#define X(v, d, s) { d, E1000, s },
    NIC_E1000(X)
#undef X
#define X(v, d, s) { d, E1000E, s },
    NIC_E1000E(X)
#undef X
#define X(v, d, s) { d, ICH, s },
    NIC_ICH(X)
#undef X
#define X(v, d, s) { d, PCH, s },
    NIC_PCH(X)
#undef X
#define X(v, d, s) { d, IGB, s },
    NIC_IGB(X)
#undef X
#define X(v, d, s) { d, IGC, s },
    NIC_IGC(X)
#undef X
};
static int probe(struct device *d) {
    u32 k = 0; while (k < ARRLEN(chips) && chips[k].id != d->pci.device) k++;
    if (k == ARRLEN(chips)) return -1;
    struct nic *n = nic_new(d, &ops, chips[k].name, sizeof(struct own)); if (!n) return -1; n->kind = chips[k].kind; struct own *o = O(n); if (nic_map(n, 0)) return nic_no(n, "no window to it");
    *o = n->kind == IGC ? (struct own){ 0xC000, 0xE000, 0x1500, 0x1508, 0x150C, 0 } : (struct own){ 0x2800, 0x3800, 0xC0, 0xD0, 0xD8, 0 };
    n->mdr = mdr; n->mdw = mdw; n->phy = n->kind == PCH ? 2 : n->kind == IGC ? 0 : 1; n->gig = 1; address(n);
    return nic_go(n, 256, 16, 256, 16);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_E1000(X) NIC_E1000E(X) NIC_ICH(X) NIC_PCH(X) NIC_IGB(X) NIC_IGC(X)
#undef X
};
static const struct driver intel = { "intel", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(intel);
