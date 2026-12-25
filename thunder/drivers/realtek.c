// Realtek's gigabit cards and everything after them: 8169, 8168, 8111, 8101, 8106, and the 2.5, 5 and 10 gigabit ones.
// Half the PCs and laptops out there have one of these. The registers grew over the years, the idea stayed.
#include "nic.h"
#include "nicids.h"
enum { IDR = 0, MAR = 8, TNPDS = 0x20, THPDS = 0x28, CMD = 0x37, TXPOLL = 0x38, IMR = 0x3C, ISR = 0x3E, TCR = 0x40, RCR = 0x44, LOCK = 0x50, CFG1 = 0x52, CFG2 = 0x53, CFG5 = 0x56, PHYAR = 0x60, PHYST = 0x6C, PMCH = 0x6F, MACOCP = 0xB0, PHYOCP = 0xB8, MCU = 0xD3, RMS = 0xDA, CPCR = 0xE0, COAL = 0xE2, RDSAR = 0xE4, MTPS = 0xEC, MISC = 0xF0,
       IMR2 = 0x38, ISR2 = 0x3C, TXPOLL2 = 0x90, TIMERS2 = 0xA00 };
enum { OLD, PCIE, GATED, FAST };                        // PCI; PCI Express; the ones since 2012 with a gate in front of the receiver; 2.5 gigabit and up
#define OWN B(31)
#define END B(30)
#define WHOLE (B(29) | B(28))

// The newer ones keep two more worlds of registers behind a single one each
static void mw(struct nic *n, u32 a, u32 v) { wl(n, MACOCP, B(31) | a << 15 | v); }
static u32  mr(struct nic *n, u32 a) { wl(n, MACOCP, a << 15); return rl(n, MACOCP) & 0xFFFF; }
static u32  po(struct nic *n, u32 a, int v) {
    wl(n, PHYOCP, a << 15 | (v < 0 ? 0 : B(31) | (u32)v)); if (!until(n, PHYOCP, B(31), v < 0 ? B(31) : 0, 5)) return 0xFFFF; return rl(n, PHYOCP) & 0xFFFF;
}
static int mdr(struct nic *n, int reg) {
    if (n->kind >= GATED) return (int)po(n, 0xA400 + (u32)reg * 2, -1);
    wl(n, PHYAR, (u32)reg << 16); if (!until(n, PHYAR, B(31), B(31), 5)) return 0xFFFF; int v = (int)(rl(n, PHYAR) & 0xFFFF); delay_us(20); return v;
}
static void mdw(struct nic *n, int reg, int v) {
    if (n->kind >= GATED) { po(n, 0xA400 + (u32)reg * 2, v & 0xFFFF); return; }
    wl(n, PHYAR, B(31) | (u32)reg << 16 | (u32)(v & 0xFFFF)); until(n, PHYAR, B(31), 0, 5); delay_us(20);
}
static void hush(struct nic *n) { if (n->kind == FAST) { wl(n, IMR2, 0); wl(n, ISR2, ~0u); } else { ww(n, IMR, 0); ww(n, ISR, 0xFFFF); } }
static void r_stop(struct nic *n) {
    hush(n); wl(n, RCR, rl(n, RCR) & ~0x3Fu);
    if (n->kind >= GATED) { wl(n, MISC, rl(n, MISC) | B(19)); nap(3); }
    wb(n, CMD, 0x10); for (int i = 0; i < 100 && rb(n, CMD) & 0x10; i++) nap(1);
    hush(n);
}
static void arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; u64 a = rxa(n, i); d[1] = 0; d[2] = (u32)a; d[3] = (u32)(a >> 32); fence(); d[0] = OWN | (i == n->nrx - 1 ? END : 0) | SLOT; }
static int r_start(struct nic *n) {
    if (rl(n, TCR) == ~0u) return -1;
    wb(n, LOCK, 0xC0);
    if (n->kind >= PCIE) { wb(n, CFG5, rb(n, CFG5) & ~1u); wb(n, CFG2, rb(n, CFG2) & ~0x80u); }     // naps on the bus are what makes these hang
    if (n->kind >= GATED) {                             // it may still be answering for the firmware. That's over now
        wb(n, MCU, rb(n, MCU) & ~0x80u); mw(n, 0xE8DE, mr(n, 0xE8DE) & ~0x4000u); for (int i = 0; i < 40 && !(rb(n, MCU) & 2); i++) nap(1);
        mw(n, 0xE8DE, mr(n, 0xE8DE) | 0x8000); for (int i = 0; i < 40 && !(rb(n, MCU) & 2); i++) nap(1);
    }
    if (n->kind == FAST) { mw(n, 0xEB58, mr(n, 0xEB58) & ~1u); for (u32 a = TIMERS2; a < TIMERS2 + 0x100; a += 4) wl(n, a, 0); }       // the short descriptors, please, and don't sit on interrupts
    wb(n, PMCH, rb(n, PMCH) | (n->kind >= GATED ? 0xC0 : 0x80));                                      // power for the cable side
    for (u32 i = 0; i < n->nrx; i++) arm(n, i);
    memset(n->td.virt, 0, n->ntx * 16); ((u32 *)n->td.virt)[(n->ntx - 1) * 4] = END;

    ww(n, CPCR, (rw(n, CPCR) & ~0x60u) | (n->kind == OLD ? 8 : 0)); (void)rw(n, CPCR); if (n->kind != FAST) ww(n, COAL, 0);
    ww(n, RMS, SLOT - 1); wb(n, MTPS, 0x3B);
    wl(n, TNPDS + 4, (u32)(n->td.phys >> 32)); wl(n, TNPDS, (u32)n->td.phys); wl(n, THPDS + 4, 0); wl(n, THPDS, 0); wl(n, RDSAR + 4, (u32)(n->rd.phys >> 32)); wl(n, RDSAR, (u32)n->rd.phys);
    if (n->kind == OLD) wb(n, CMD, 0x0C);
    wl(n, TCR, (rl(n, TCR) & ~(3u << 24 | 7u << 8)) | 3u << 24 | 7u << 8);
    u32 want = 0xE | (n->kind == FAST ? B(30) | 7u << 8 : n->kind == GATED ? B(15) | B(14) | B(11) | 7u << 8 : 7u << 13 | 7u << 8);     // ours, everybody's, and groups
    wl(n, RCR, want & ~0xFu); wl(n, MAR, ~0u); wl(n, MAR + 4, ~0u); wb(n, LOCK, 0);
    if (n->kind >= GATED) wl(n, MISC, rl(n, MISC) & ~B(19));                                         // gate open
    wb(n, CMD, 0x0C); wl(n, RCR, want);
    if (n->kind == FAST) { u32 a = po(n, 0xA5D4, -1); if (a != 0xFFFF && (a & 0x80) == 0) { po(n, 0xA5D4, (int)(a | 0x80)); mdw(n, 0, 0x1200); } }     // 2.5 gigabit counts too
    mii_go(n); if (n->kind == FAST) wl(n, IMR2, 0x33); else ww(n, IMR, 0x33 | (n->kind == OLD ? 0x40 : 0));
    return 0;
}
static void r_send(struct nic *n, u32 i, u32 len) {
    u32 *d = (u32 *)n->td.virt + i * 4; u64 a = txa(n, i); d[1] = 0; d[2] = (u32)a; d[3] = (u32)(a >> 32); fence(); d[0] = OWN | (i == n->ntx - 1 ? END : 0) | WHOLE | len; fence();
    if (n->kind == FAST) ww(n, TXPOLL2, 1); else wb(n, TXPOLL, 0x40);
}
static int r_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 4] & OWN); }
static void r_poll(struct nic *n) {
    for (u32 k = 0; k < n->nrx; k++, n->rp++) {
        u32 i = n->rp % n->nrx, s = ((volatile u32 *)n->rd.virt)[i * 4]; if (s & OWN) break; fence();
        nic_in(n, rxb(n, i), s & B(21) || (s & WHOLE) != WHOLE ? 0 : (int)(s & 0x3FFF) - 4); arm(n, i);
    }
}
static int r_irq(struct nic *n) {
    u32 s; if (n->kind == FAST) { s = rl(n, ISR2); if (!s || s == ~0u) return 0; wl(n, ISR2, s); } else { s = rw(n, ISR); if (!s || s == 0xFFFF) return 0; ww(n, ISR, s); }
    return NIC_WORK | (s & 0x20 ? NIC_LINK : 0);
}
static void r_link(struct nic *n) {
    u32 s = n->kind == FAST ? rw(n, PHYST) : rb(n, PHYST); n->mbps = 0; if (!(s & 2) || s == 0xFFFF) return;
    n->full = s & 1; n->mbps = s & 0x4000 && n->kind == FAST ? 10000 : s & 0x1000 && n->kind == FAST ? 5000 : s & 0x400 && n->kind == FAST ? 2500 : s & 0x10 ? 1000 : s & 8 ? 100 : 10; if (n->mbps >= 1000) n->full = 1;
}
static int r_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "id %03x cmd %02x tcr %08x rcr %08x state %04x cp %04x mcu %02x misc %08x phy %x %x %x %x", rl(n, TCR) >> 20 & 0xFCF, rb(n, CMD), rl(n, TCR), rl(n, RCR), rw(n, PHYST), rw(n, CPCR), rb(n, MCU), n->kind >= PCIE ? rl(n, MISC) : 0, mdr(n, 0), mdr(n, 1), mdr(n, 2), mdr(n, 3)); }
static const struct nicops ops = { "realtek", r_start, r_stop, r_send, r_sent, r_poll, r_irq, r_link, r_tell };

static const struct { u16 id; const char *name; } newer[] = {
#define X(v, d, s) { d, s },
    NIC_RTFAST(X)
#undef X
};
static const char *who(u32 v, u16 dev) {                // the board only says "8168", the chip knows better
    for (u32 i = 0; i < ARRLEN(newer); i++) if (newer[i].id == dev) return newer[i].name;
    static const struct { u16 mask, id; const char *s; } t[] = { { 0xFCF, 0x541, "Realtek RTL8111H" }, { 0xFCF, 0x540, "Realtek RTL8111H" }, { 0xFC8, 0x548, "Realtek RTL8111FP" }, { 0xFCF, 0x5C8, "Realtek RTL8411B" }, { 0xFCF, 0x509, "Realtek RTL8106E" }, { 0xFC8, 0x508, "Realtek RTL8106E" }, { 0xFC8, 0x500, "Realtek RTL8111EP" }, { 0xFC8, 0x4C0, "Realtek RTL8111G" }, { 0xFC8, 0x488, "Realtek RTL8411" },
        { 0xFC8, 0x480, "Realtek RTL8111F" }, { 0xFC8, 0x448, "Realtek RTL8106E" }, { 0xFC8, 0x440, "Realtek RTL8402" }, { 0xFC8, 0x408, "Realtek RTL8105E" }, { 0xFC0, 0x2C0, "Realtek RTL8111E" }, { 0xFC0, 0x280, "Realtek RTL8111D" }, { 0xFC0, 0x3C0, "Realtek RTL8111C" }, { 0xF80, 0x380, "Realtek RTL8111B" }, { 0xF80, 0x300, "Realtek RTL8111B" }, { 0xF80, 0x240, "Realtek RTL8102E" }, { 0xF80, 0x340, "Realtek RTL8101E" } };
    for (u32 i = 0; i < ARRLEN(t); i++) if ((v & t[i].mask) == t[i].id) return t[i].s;
    return dev == 0x8169 || dev == 0x8167 ? "Realtek RTL8169" : "Realtek RTL8168";
}
static int probe(struct device *d) {
    struct nic *n = nic_new(d, &ops, "Realtek", 0); if (!n) return -1;
    int got = -1; for (int i = 0; i < 6 && got; i++) got = nic_map(n, i); for (int i = 0; i < 6 && got; i++) got = nic_port(n, i);
    if (got) return nic_no(n, "no window to it");
    u32 id = rl(n, TCR); if (id == ~0u) return nic_no(n, "it doesn't answer"); u32 v = id >> 20 & 0xFCF; n->chip = who(v, d->pci.device);
    n->kind = v >= 0x600 && v != 0x980 ? FAST : v >= 0x4C0 && v != 0x980 ? GATED : v < 0x200 || v == 0x980 ? OLD : PCIE; n->gig = !strstr(n->chip, "810");
    n->mdr = mdr; n->mdw = mdw; for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, IDR + i);
    return nic_go(n, 256, 16, 256, 16);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_RTL(X) NIC_RTFAST(X)
#undef X
};
static const struct driver realtek = { "realtek", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(realtek);
