// Pretend network cards for the chips the emulator doesn't have. They do what the drivers think the real ones do, and complain on stderr
// about everything a real one would choke on. That finds slips, not misunderstandings: only a real card can do that.
// -device nic-pretend,chip=rtl8168h,netdev=net
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/core/qdev-properties.h"
#include "net/net.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qom/object.h"
#define TYPE_CARD "nic-pretend"
OBJECT_DECLARE_SIMPLE_TYPE(C, CARD)
typedef struct Chip { const char *name; uint16_t v, d; uint8_t rev; int sub; void (*reset)(C *c); uint32_t (*rd)(C *c, uint32_t a, int n); void (*wr)(C *c, uint32_t a, uint32_t v, int n); bool (*rx)(C *c, const uint8_t *b, uint32_t len); int (*irq)(C *c); void (*link)(C *c); int io; } Chip;
#define SPAN 0x40000
struct C { PCIDevice pd; MemoryRegion mem, port; NICState *nic; NICConf conf; char *chip; const Chip *k; int moan, gig; uint8_t r[SPAN]; uint16_t phy[32]; uint32_t x[32]; uint8_t *sram; uint8_t buf[4096]; void *w; };
#define BAD(...) do { if (c->moan++ < 20) { fprintf(stderr, "pretend %s: ", c->chip); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
static uint32_t g4(C *c, uint32_t a) { return ldl_le_p(c->r + a); }
static uint32_t g2(C *c, uint32_t a) { return lduw_le_p(c->r + a); }
static void p4(C *c, uint32_t a, uint32_t v) { stl_le_p(c->r + a, v); }
static void p2(C *c, uint32_t a, uint32_t v) { stw_le_p(c->r + a, v); }
static void keep(C *c, uint32_t a, uint32_t v, int n) { if (a + n <= SPAN) { if (n == 1) c->r[a] = v; else if (n == 2) p2(c, a, v); else p4(c, a, v); } }
static int cable(C *c) { return !qemu_get_queue(c->nic)->link_down; }
static uint32_t phy_rd(C *c, int r) { switch (r) { case 1: return 0x7949 | (cable(c) && c->phy[0] & 0x1000 ? 0x24 : 0); case 2: return 0x1C; case 3: return 0xC915; case 5: return 0x45E1; case 10: return c->gig ? 0x3800 : 0; default: return c->phy[r & 31]; } }
static void phy_wr(C *c, int r, uint32_t v) { if (r == 0) v &= ~0x8200; c->phy[r & 31] = v; if (r == 0 && c->k->link) c->k->link(c); }
static int speed(C *c) { return !cable(c) ? 0 : c->gig && c->phy[9] & 0x200 ? 1000 : 100; }
static void get(C *c, uint64_t a, void *b, uint32_t n) { pci_dma_read(&c->pd, a, b, n); }
static void put(C *c, uint64_t a, const void *b, uint32_t n) { pci_dma_write(&c->pd, a, b, n); }
static uint32_t gd(C *c, uint64_t a) { uint32_t v; get(c, a, &v, 4); return le32_to_cpu(v); }
static void pd(C *c, uint64_t a, uint32_t v) { v = cpu_to_le32(v); put(c, a, &v, 4); }
static void out(C *c, uint32_t len) { if (len < 60 || len > 1518) BAD("sending %u bytes", len); else qemu_send_packet(qemu_get_queue(c->nic), c->buf, len); }
static void ring(C *c) { int on = !!c->k->irq(c); if (msi_enabled(&c->pd)) { if (on) msi_notify(&c->pd, 0); } else pci_set_irq(&c->pd, on); }
static void room(C *c) { qemu_flush_queued_packets(qemu_get_queue(c->nic)); }

// ---- Realtek. sub: 0 PCI, 1 PCI Express, 2 with the gate, 3 2.5 gigabit
#define NEW (c->k->sub >= 2)
#define FAST (c->k->sub == 3)
static const uint32_t rt_id[4] = { 0x18000000, 0x3C000000, 0x54100000, 0x64100000 };
static void rt_say(C *c, uint32_t b) { if (FAST) p4(c, 0x3C, g4(c, 0x3C) | b); else p2(c, 0x3E, g2(c, 0x3E) | b); ring(c); }
static int rt_irq(C *c) { return FAST ? (g4(c, 0x38) & g4(c, 0x3C)) != 0 : (g2(c, 0x3C) & g2(c, 0x3E)) != 0; }
static void rt_link(C *c) { int s = speed(c); uint32_t v = !s ? 0 : 3 | (s == 1000 ? 0x10 : 8); if (FAST) p2(c, 0x6C, v); else c->r[0x6C] = v; rt_say(c, 0x20); }
static void rt_reset(C *c) { uint8_t m[6]; memcpy(m, c->conf.macaddr.a, 6); memset(c->r, 0, 0x100); memcpy(c->r, m, 6); p4(c, 0x40, rt_id[c->k->sub]); c->r[0x56] = 1; c->r[0x53] = 0x80; if (NEW) { c->r[0xD3] = c->x[2]++ ? 2 : 0x80; p4(c, 0xF0, 1 << 19); } c->x[0] = c->x[1] = 0; rt_link(c); }
static void rt_tx(C *c) {
    uint64_t base = g4(c, 0x20) | (uint64_t)g4(c, 0x24) << 32; if (!(c->r[0x37] & 4)) { BAD("told to send while the sender is off"); return; } if (base & 255) BAD("list at %llx", (unsigned long long)base);
    for (int k = 0; k < 1024; k++) { uint64_t d = base + c->x[1] * 16; uint32_t s = gd(c, d); if (!(s >> 31)) break; if ((s >> 28 & 3) != 3) BAD("half a frame (%08x)", s); get(c, gd(c, d + 8) | (uint64_t)gd(c, d + 12) << 32, c->buf, MIN(s & 0xFFFF, 4096)); out(c, s & 0xFFFF); pd(c, d, s & 0x40000000); c->x[1] = s >> 30 & 1 ? 0 : c->x[1] + 1; }
    rt_say(c, 4);
}
static bool rt_rx(C *c, const uint8_t *b, uint32_t len) {
    if (!(c->r[0x37] & 8) || !(g4(c, 0x44) & 0xF)) return true; if (NEW && (g4(c, 0xF0) >> 19 & 1 || c->r[0xD3] & 0x80)) { BAD("the gate's shut"); return true; }
    uint64_t d = (g4(c, 0xE4) | (uint64_t)g4(c, 0xE8) << 32) + c->x[0] * 16; uint32_t s = gd(c, d); if (!(s >> 31)) { rt_say(c, 0x10); return false; }
    if (len + 4 > g2(c, 0xDA) || len + 4 > (s & 0x3FFF)) { BAD("no room for %u", len); return true; } put(c, gd(c, d + 8) | (uint64_t)gd(c, d + 12) << 32, b, len); pd(c, d + 4, 0); pd(c, d, (s & 0x40000000) | 3u << 28 | (len + 4)); c->x[0] = s >> 30 & 1 ? 0 : c->x[0] + 1; rt_say(c, 1); return true;
}
static void rt_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a < 6 || (a >= 0x51 && a <= 0x56)) if ((c->r[0x50] & 0xC0) != 0xC0) { BAD("writing %x while it's locked", a); return; }
    if (a == 0x37) { if (v & 0x10) { rt_reset(c); return; } c->r[0x37] = v & 0xC; room(c); return; }
    if (!FAST && a == 0x38) { if (v & 0x40) rt_tx(c); return; } if (FAST && a == 0x90) { if (v & 1) rt_tx(c); return; }
    if (!FAST && a == 0x3E) { p2(c, 0x3E, g2(c, 0x3E) & ~v); ring(c); return; } if (FAST && a == 0x3C) { p4(c, 0x3C, g4(c, 0x3C) & ~v); ring(c); return; }
    if (a == 0x40) v = (v & ~0x7CF00000) | (rt_id[c->k->sub] & 0x7CF00000);
    if (a == 0x60) { if (NEW) BAD("the old way to the phy"); if (v >> 31) { phy_wr(c, v >> 16 & 31, v & 0xFFFF); v &= ~(1u << 31); } else v = 1u << 31 | (v & 0x1F0000) | phy_rd(c, v >> 16 & 31); }
    if (a == 0xB0) { if (!NEW) BAD("there's no %x here", a); uint32_t o = (v >> 15 & 0xFFFF) & 0xFFFE; if (v >> 31) { p2(c, 0x10000 + o, v & 0xFFFF); if (o == 0xE8DE && v & 0x8000) c->r[0xD3] |= 2; } v = g2(c, 0x10000 + o); }
    if (a == 0xB8) { if (!NEW) BAD("there's no %x here", a); uint32_t o = v >> 15 & 0xFFFF; int r = (o - 0xA400) / 2; if (v >> 31) { if (o >= 0xA400 && o < 0xA440) phy_wr(c, r, v & 0xFFFF); v = 0; } else v = 1u << 31 | (o >= 0xA400 && o < 0xA440 ? phy_rd(c, r) : 0); }
    keep(c, a, v, n); if (a == 0x38 || a == 0x3C) ring(c); if (a == 0xF0) room(c);
}

// ---- Atheros. sub: 0 AR813x and AR815x, 1 AR816x and Killer
static int at_irq(C *c) { return !(g4(c, 0x1600) >> 31) && g4(c, 0x1600) & g4(c, 0x1604); }
static void at_say(C *c, uint32_t b) { p4(c, 0x1600, g4(c, 0x1600) | b); ring(c); }
static void at_reset(C *c) { uint8_t *m = c->conf.macaddr.a; memset(c->r, 0, 0x2000); p4(c, 0x1488, ldl_be_p(m + 2)); p4(c, 0x148C, lduw_be_p(m)); c->x[0] = c->x[1] = 0; p4(c, 0x140C, c->k->sub ? 0 : 1); }
static void at_tx(C *c) {
    uint32_t to = g4(c, 0x15F0) >> 16, max = g4(c, 0x1584); uint64_t base = g4(c, 0x1580) | (uint64_t)g4(c, 0x1544) << 32; if (!(g4(c, 0x1480) & 1) || !(g4(c, 0x1590) & 32)) { if (to != c->x[1]) BAD("told to send while the sender is off"); return; } if (to >= max) { BAD("place %u of %u", to, max); return; }
    while (c->x[1] != to) { uint64_t d = base + c->x[1] * 16; uint32_t l = gd(c, d) & 0x3FFF; if (!(gd(c, d + 4) >> 31)) BAD("half a frame"); get(c, gd(c, d + 8) | (uint64_t)gd(c, d + 12) << 32, c->buf, MIN(l, 4096)); out(c, l); c->x[1] = (c->x[1] + 1) % max; } p2(c, 0x15F6, c->x[1]); at_say(c, 1 << 15);
}
static bool at_rx(C *c, const uint8_t *b, uint32_t len) {
    if (!(g4(c, 0x1480) & 2) || !(g4(c, 0x15A0) >> 31)) return true; uint32_t i = c->x[0], n = g4(c, 0x1560); if (!n || i == g4(c, 0x15E0)) { at_say(c, 16); return false; }
    uint64_t hi = (uint64_t)g4(c, 0x1540) << 32, f = hi + g4(c, 0x1550) + i * 8, r = hi + g4(c, 0x1568) + i * 16; if (len + 4 > g4(c, 0x1564)) { BAD("no room for %u", len); return true; }
    put(c, gd(c, f) | (uint64_t)gd(c, f + 4) << 32, b, len); if (gd(c, r + 12) >> 31) BAD("nobody read note %u", i); pd(c, r, i << 20 | 1 << 16); pd(c, r + 12, 1u << 31 | (len + 4)); c->x[0] = (i + 1) % n; at_say(c, 1 << 16); return true;
}
static void at_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 0x1400 && v & 1) { uint32_t p = g4(c, 0x140C), m1 = g4(c, 0x1488), m2 = g4(c, 0x148C); at_reset(c); p4(c, 0x140C, p); p4(c, 0x1488, m1); p4(c, 0x148C, m2); return; }
    if (a == 0x1414) { if (v >> 23 & 1) { if (!(g4(c, 0x140C) & 1)) { BAD("the phy is in reset"); v |= 0xFFFF; } else if (v >> 21 & 1) v = (v & ~0xFFFF) | phy_rd(c, v >> 16 & 31); else phy_wr(c, v >> 16 & 31, v & 0xFFFF); v &= ~(1u << 23 | 1u << 27); } }
    if (a == 0x1600) { v = (g4(c, 0x1600) & ~(v & 0x7FFFFFFF) & 0x7FFFFFFF) | (v & 1u << 31); p4(c, a, v); ring(c); return; }
    if (a == 0x1480 && v & 3) { int s = speed(c); if ((v >> 20 & 3) != (s == 1000 ? 2 : 1)) BAD("wrong speed, mac %08x at %d", v, s); }
    if ((a == 0x1550 || a == 0x1568 || a == 0x1580) && v & 7) BAD("list at %x", v);
    keep(c, a, v, n); if (a == 0x15F0 || a == 0x1480) at_tx(c); if (a == 0x15E0 || a == 0x1480 || a == 0x15A0) room(c); if (a == 0x1604) ring(c);
}
static void at_link(C *c) { at_say(c, 1 << 12); }

// ---- Broadcom. sub: 0 the BCM575x to BCM578x years, 1 BCM57765 and after
static uint32_t sr(C *c, uint32_t a) { return ldl_le_p(c->sram + (a & 0x1FFFC)); }
static int bc_irq(C *c) { return c->x[4] && !(g4(c, 0x204) & 1) && !(pci_get_long(c->pd.config + 0x68) & 2); }
static void bc_say(C *c, uint32_t w) { uint64_t s = (uint64_t)g4(c, 0x3C38) << 32 | g4(c, 0x3C3C); if (!(g4(c, 0x3C00) & 2) || !s) return; pd(c, s + 16, c->x[1] << 16 | c->x[2]); pd(c, s, gd(c, s) | 1 | w); c->x[4] = 1; ring(c); }
static void bc_reset(C *c) {
    uint8_t *m = c->conf.macaddr.a; if (!c->sram) c->sram = g_malloc0(0x20000); int hello = sr(c, 0xB50) == 0x4B657654; memset(c->r, 0, 0x8000); memset(c->x, 0, sizeof c->x); p4(c, 0x410, lduw_be_p(m)); p4(c, 0x414, ldl_be_p(m + 2)); if (hello) stl_le_p(c->sram + 0xB50, ~0x4B657654u);
    pci_set_long(c->pd.config + 0x68, (c->k->sub ? 0xF0000000u : 0xA0020000u) | 2); if (c->k->sub) pci_set_long(c->pd.config + 0xFC, 0x57785000); pci_set_word(c->pd.config + 4, 0);
}
static void bc_tx(C *c) {
    uint32_t to = g4(c, 0x304) & 511; uint64_t base = (uint64_t)sr(c, 0x100) << 32 | sr(c, 0x104); static const struct { uint32_t a; const char *s; } on[] = { { 0x45C, "tx mac" }, { 0xC00, "send data initiator" }, { 0x1000, "send data completion" }, { 0x1400, "send ring selector" }, { 0x1800, "send initiator" }, { 0x1C00, "send completion" }, { 0x4800, "read dma" }, { 0x4400, "buffers" } };
    if (to == c->x[1]) return; for (int i = 0; i < 8; i++) if (!(g4(c, on[i].a) & 2)) { BAD("%s is off", on[i].s); return; } if (!(g4(c, 0x400) >> 21 & 1)) BAD("no transmit dma"); if ((g4(c, 0x6800) & 0x36) != 0x34) BAD("bytes the wrong way round (%x)", g4(c, 0x6800)); if (sr(c, 0x108) >> 16 != 512) BAD("send list of %u", sr(c, 0x108) >> 16);
    if ((g4(c, 0x400) >> 2 & 3) != (speed(c) == 1000 ? 2 : 1)) BAD("port mode %u at %d", g4(c, 0x400) >> 2 & 3, speed(c));
    while (c->x[1] != to) { uint64_t d = base + c->x[1] * 16; uint32_t f = gd(c, d + 8); if (!(f & 4)) BAD("half a frame"); get(c, (uint64_t)gd(c, d) << 32 | gd(c, d + 4), c->buf, MIN(f >> 16, 4096)); out(c, f >> 16); c->x[1] = (c->x[1] + 1) & 511; } bc_say(c, 0);
}
static bool bc_rx(C *c, const uint8_t *b, uint32_t len) {
    static const struct { uint32_t a; const char *s; } on[] = { { 0x2000, "receive placement" }, { 0x2400, "receive initiator" }, { 0x2800, "receive data completion" }, { 0x2C00, "receive ring initiator" }, { 0x3000, "receive ring completion" }, { 0x4C00, "write dma" }, { 0x4400, "buffers" }, { 0x4000, "arbiter" } };
    if (!(g4(c, 0x468) & 2)) return true; for (int i = 0; i < 8; i++) if (!(g4(c, on[i].a) & 2)) { BAD("%s is off", on[i].s); return true; } if (c->x[3] == (g4(c, 0x26C) & 511) || ((c->x[2] + 1) & 511) == (g4(c, 0x284) & 511)) return false;
    if (len + 4 > g4(c, 0x43C)) { BAD("longer than it's told"); return true; } uint64_t d = ((uint64_t)g4(c, 0x2450) << 32 | g4(c, 0x2454)) + c->x[3] * 32, r = ((uint64_t)sr(c, 0x200) << 32 | sr(c, 0x204)) + c->x[2] * 32; if (!(gd(c, d + 12) & 4) || (gd(c, d + 8) & 0xFFFF) < len + 4) BAD("place %u isn't one", c->x[3]);
    put(c, (uint64_t)gd(c, d) << 32 | gd(c, d + 4), b, len); pd(c, r, gd(c, d)); pd(c, r + 4, gd(c, d + 4)); pd(c, r + 8, (gd(c, d + 8) & 0xFFFF0000) | (len + 4)); pd(c, r + 12, 4); pd(c, r + 28, gd(c, d + 28)); c->x[3] = (c->x[3] + 1) & 511; c->x[2] = (c->x[2] + 1) & 511; bc_say(c, 0); return true;
}
static uint32_t bc_rd(C *c, uint32_t a, int n) { if (a == 0x84) return sr(c, g4(c, 0x7C)); if (a < 0x100) return pci_get_long(c->pd.config + (a & 0xFC)); return g4(c, a & ~3u); }
static void bc_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 0x84) { stl_le_p(c->sram + (g4(c, 0x7C) & 0x1FFFC), v); return; }
    if (a == 0x6804 && v & 1) { if (!(g4(c, 0x7020) >> 9 & 1)) BAD("reset without asking for the settings first"); bc_reset(c); return; }
    if (a == 0x7020) v = v & 2 ? 0x202 : 0; if (a == 0x3C00 && !v) c->x[4] = 0;
    if (a == 0x44C && v >> 29 & 1) { if ((v >> 21 & 31) != 1) v |= 0xFFFF | 1 << 28; else if ((v >> 26 & 3) == 2) v = (v & ~0xFFFF) | phy_rd(c, v >> 16 & 31); else phy_wr(c, v >> 16 & 31, v & 0xFFFF); v &= ~(1u << 29); }
    keep(c, a, v, n); if (a == 0x204) { if (v & 1) c->x[4] = 0; ring(c); } if (a == 0x304) bc_tx(c); if (a == 0x26C || a == 0x284 || a == 0x468) room(c);
}
static void bc_link(C *c) { bc_say(c, 2); }

#include "more.h"
#include "air.h"
#include "intel.h"
#include "atheros.h"
static const Chip chips[] = {
    { "rtl8169", 0x10EC, 0x8169, 0x10, 0, rt_reset, 0, rt_wr, rt_rx, rt_irq, rt_link, 1 }, { "rtl8168c", 0x10EC, 0x8168, 2, 1, rt_reset, 0, rt_wr, rt_rx, rt_irq, rt_link }, { "rtl8168h", 0x10EC, 0x8168, 0x15, 2, rt_reset, 0, rt_wr, rt_rx, rt_irq, rt_link }, { "rtl8125b", 0x10EC, 0x8125, 4, 3, rt_reset, 0, rt_wr, rt_rx, rt_irq, rt_link },
    { "ar8151", 0x1969, 0x1083, 0xC0, 0, at_reset, 0, at_wr, at_rx, at_irq, at_link }, { "e2200", 0x1969, 0xE091, 0x13, 1, at_reset, 0, at_wr, at_rx, at_irq, at_link },
    { "bcm5755", 0x14E4, 0x167B, 2, 0, bc_reset, bc_rd, bc_wr, bc_rx, bc_irq, bc_link }, { "bcm57765", 0x14E4, 0x16B4, 0, 1, bc_reset, bc_rd, bc_wr, bc_rx, bc_irq, bc_link }, MORE, INTEL, ATHEROS };

static uint64_t m_rd(void *o, hwaddr a, unsigned n) { C *c = o; if (a + n > SPAN) return ~0ull; if (c->k->rd) return c->k->rd(c, a, n); return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void m_wr(void *o, hwaddr a, uint64_t v, unsigned n) { C *c = o; c->k->wr(c, a, v, n); }
static const MemoryRegionOps mops = { .read = m_rd, .write = m_wr, .endianness = DEVICE_LITTLE_ENDIAN, .valid = { .min_access_size = 1, .max_access_size = 4 }, .impl = { .min_access_size = 1, .max_access_size = 4 } };
static ssize_t n_rx(NetClientState *nc, const uint8_t *b, size_t len) { C *c = qemu_get_nic_opaque(nc); uint8_t t[1600]; if (len > 1514) return len; memset(t, 0, 64); memcpy(t, b, len); if (!(pci_get_word(c->pd.config + 4) & 4)) return len; return c->k->rx(c, t, len < 60 ? 60 : len) ? len : 0; }
static void n_link(NetClientState *nc) { C *c = qemu_get_nic_opaque(nc); if (c->k->link) c->k->link(c); }
static NetClientInfo info = { .type = NET_CLIENT_DRIVER_NIC, .size = sizeof(NICState), .receive = n_rx, .link_status_changed = n_link };
static void c_realize(PCIDevice *p, Error **e) {
    C *c = CARD(p); for (int i = 0; i < ARRAY_SIZE(chips); i++) if (c->chip && !strcmp(c->chip, chips[i].name)) c->k = &chips[i];
    if (!c->k) { error_setg(e, "no such chip"); return; }
    pci_config_set_vendor_id(p->config, c->k->v); pci_config_set_device_id(p->config, c->k->d); p->config[8] = c->k->rev; pci_config_set_interrupt_pin(p->config, 1); c->gig = !strstr(c->chip, "100");
    memory_region_init_io(&c->mem, OBJECT(c), &mops, c, "pretend", SPAN); if (c->k->io) { memory_region_init_io(&c->port, OBJECT(c), &mops, c, "pretend-io", 256); pci_register_bar(p, 0, PCI_BASE_ADDRESS_SPACE_IO, &c->port); pci_register_bar(p, 1, 0, &c->mem); } else pci_register_bar(p, 0, PCI_BASE_ADDRESS_MEM_TYPE_64, &c->mem);
    if (c->k->rx == iw_rx || c->k->rx == a9_rx) { pci_config_set_class(p->config, PCI_CLASS_NETWORK_OTHER); int x = pci_add_capability(p, PCI_CAP_ID_EXP, 0x80, 0x3C, NULL); if (x > 0) { pci_set_word(p->config + x + 2, 2); pci_set_word(p->config + x + 0x28, 1 << 10); } }
    if (!c->k->io) msi_init(p, 0x48, 1, true, false, NULL);
    qemu_macaddr_default_if_unset(&c->conf.macaddr); c->nic = qemu_new_nic(&info, &c->conf, object_get_typename(OBJECT(c)), p->qdev.id, &p->qdev.mem_reentrancy_guard, c); c->phy[0] = 0x3100; c->k->reset(c); pci_set_word(p->config + 4, 0);
}
static void c_exit(PCIDevice *p) { qemu_del_nic(CARD(p)->nic); }
static const Property props[] = { DEFINE_NIC_PROPERTIES(C, conf), DEFINE_PROP_STRING("chip", C, chip) };
static void c_wcfg(PCIDevice *p, uint32_t a, uint32_t v, int l) { pci_default_write_config(p, a, v, l); if (CARD(p)->k->v == 0x14E4 && a >= 0x68 && a < 0x70) { if (a == 0x68) v = (v & 0xFFFF) | (pci_get_long(p->config + 0x68) & 0xFFFF0000); pci_set_long(p->config + a, v); ring(CARD(p)); } }
static void c_class(ObjectClass *o, const void *x) { DeviceClass *d = DEVICE_CLASS(o); PCIDeviceClass *k = PCI_DEVICE_CLASS(o); k->realize = c_realize; k->exit = c_exit; k->config_write = c_wcfg; k->class_id = PCI_CLASS_NETWORK_ETHERNET; set_bit(DEVICE_CATEGORY_NETWORK, d->categories); device_class_set_props(d, props); }
static const TypeInfo type = { .name = TYPE_CARD, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(C), .class_init = c_class, .interfaces = (const InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } } };
static void reg(void) { type_register_static(&type); }
type_init(reg)
