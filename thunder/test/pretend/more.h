// The older and rarer ones.
// Two wires to the cable side, by the book: 32 ones, start, read or write, who, what, a pause, sixteen bits
static struct { int clk, ones, n; uint32_t w, d; } bb;
static int wire(C *c, int clk, int oe, int in, int phy) {
    if (clk && !bb.clk) {
        if (!bb.n) { if (oe && in) bb.ones++; else if (oe && bb.ones >= 32) { bb.n = 1; bb.w = 0; } else bb.ones = 0; }
        else { bb.n++; if (bb.n <= 14 || !(bb.w >> 11 & 1 && bb.n > 14)) bb.w = bb.n <= 14 ? bb.w << 1 | (oe && in) : bb.w; if (bb.n == 14) { bb.d = (bb.w >> 10 & 3) == 2 ? ((bb.w >> 5 & 31) == phy ? phy_rd(c, bb.w & 31) : 0xFFFF) : 0; if ((bb.w >> 12 & 1) != 1) BAD("that's not how a message starts (%x)", bb.w); }
            if (bb.n > 16 && (bb.w >> 10 & 3) == 1) bb.d = bb.d << 1 | (oe && in); if (bb.n == 32) { if ((bb.w >> 10 & 3) == 1 && (bb.w >> 5 & 31) == phy) phy_wr(c, bb.w & 31, bb.d & 0xFFFF); bb.n = bb.ones = 0; } }
    }
    bb.clk = clk; return bb.n >= 16 && (bb.w >> 10 & 3) == 2 ? bb.d >> (31 - bb.n) & 1 : bb.n == 15 ? 0 : 1;
}

// ---- Marvell Yukon 2. x: 0 rx at, 1 tx at, 2 status at. sub: chip id
static int mv_irq(C *c) { return c->x[4] && g4(c, 12) >> 30 & 1 && !c->x[5]; }
static void mv_reset(C *c) { uint8_t *m = c->conf.macaddr.a; memset(c->r, 0, 0x4000); memcpy(c->r + 0x100, m, 6); c->r[0x11A] = 0x20; c->r[0x11B] = c->k->sub; c->r[0x11C] = c->k->sub == 0xB6 ? 12 : 0; p4(c, 0x1C40, 3 << 26); c->x[0] = c->x[1] = c->x[2] = c->x[4] = c->x[5] = 0; }
static void mv_say(C *c, uint32_t st, uint32_t ctl) { if (!(g4(c, 0xE80) & 8)) { BAD("the status list is off"); return; } uint64_t a = (g4(c, 0xE88) | (uint64_t)g4(c, 0xE8C) << 32) + c->x[2] * 8; if (gd(c, a + 4) >> 31) { BAD("status list is full"); return; } pd(c, a, st); pd(c, a + 4, 1u << 31 | ctl); c->x[2] = c->x[2] >= g2(c, 0xE84) ? 0 : c->x[2] + 1; p2(c, 0xE9C, c->x[2]); c->x[4] = 1; ring(c); }
static int mv_q(C *c, uint32_t q) { return g4(c, 0x450 + q) & 8 && (g4(c, 0x434 + q) & 0x188) == 0x188; }
static void mv_tx(C *c) {
    uint32_t to = g2(c, 0x450 + 0x280 + 0x14), last = g2(c, 0x450 + 0x280 + 4); uint64_t b = g4(c, 0x458 + 0x280) | (uint64_t)g4(c, 0x45C + 0x280) << 32; if (!(g2(c, 0x2804) & 0x1000)) return; if (!mv_q(c, 0x280)) { BAD("send list is off"); return; } if (!(g4(c, 0xD48) & 8)) BAD("send fifo is off"); if (to == c->x[1]) return;
    while (c->x[1] != to) { uint32_t e = gd(c, b + c->x[1] * 8 + 4); if (e >> 24 != 0xC1 || !(e >> 23 & 1)) BAD("strange thing to send %08x", e); get(c, gd(c, b + c->x[1] * 8), c->buf, MIN(e & 0xFFFF, 4096)); out(c, e & 0xFFFF); c->x[1] = c->x[1] >= last ? 0 : c->x[1] + 1; } mv_say(c, c->x[1], 0x68u << 24);
}
static bool mv_rx(C *c, const uint8_t *b, uint32_t len) {
    if (!(g2(c, 0x2804) & 0x800)) return true; if (!mv_q(c, 0) || !(g4(c, 0xC48) & 8)) { BAD("receive side is off"); return true; } uint64_t a = (g4(c, 0x458) | (uint64_t)g4(c, 0x45C) << 32) + c->x[0] * 8; if (c->x[0] == g2(c, 0x464)) return false;
    uint32_t e = gd(c, a + 4); if (e >> 24 != 0xC1 || (e & 0xFFFF) < len) BAD("strange place %08x", e); put(c, gd(c, a), b, len); c->x[0] = c->x[0] >= g2(c, 0x454) ? 0 : c->x[0] + 1; mv_say(c, len << 16 | 0x100, 0x60u << 24 | len); return true;
}
static uint32_t mv_rd(C *c, uint32_t a, int n) { if (a == 0x1C) { uint32_t v = c->x[4] ? 1u << 30 : 0; if (v) c->x[5] = 1; return v; } return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void mv_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 4 && n == 1 && v & 1) { mv_reset(c); return; } if (a == 0x2C && v & 2) { c->x[5] = 0; ring(c); return; } if (a == 0xE80 && v & 0x10) { c->x[4] = 0; return; } if (a >= 0x1C00 && a < 0x2000 && !(c->r[0x158] & 2)) BAD("config space is locked");
    if (a == 0x2880) { if (g4(c, 0x1C40) >> 26 & 1) BAD("the phy has no power"); int r = v >> 6 & 31; if (v & 0x20) { p2(c, 0x2884, v >> 11 ? 0xFFFF : phy_rd(c, r)); v |= 0x10; } else { phy_wr(c, r, g2(c, 0x2884)); v &= ~8; } }
    if (a == 0x2804 && v & 0x1800) { int s = speed(c); if ((v & 0x88) != (s == 1000 ? 0x88 : 8)) BAD("wrong speed %x at %d", v, s); } if (a == 0x434 || a == 0x434 + 0x280) { uint32_t o = g4(c, a); if (v & 0x2) o &= ~4; if (v & 0x10) o &= ~0x20; v |= o; if (v & 4 && !(v & 8)) v &= ~8; }
    if (a == 0xC48 || a == 0xD48) { uint32_t o = v & 1 ? 0 : g4(c, a); v = (o | v) & ~(v & 4 ? 8 : 0); }
    keep(c, a, v, n); if (a == 0x450 + 0x280 + 0x14 || a == 0x2804) mv_tx(c); if (a == 0x464 || a == 0x2804) room(c); if (a == 12) ring(c);
}

// ---- VIA Rhine. x: 0 rx place, 1 tx place
static int vi_irq(C *c) { return g2(c, 12) & g2(c, 14); }
static void vi_say(C *c, uint32_t b) { p2(c, 12, g2(c, 12) | b); ring(c); }
static void vi_reset(C *c) { memset(c->r, 0, 256); memcpy(c->r, c->conf.macaddr.a, 6); }
static void vi_tx(C *c) { if (!(c->r[8] & 0x10)) { BAD("the sender is off"); return; } for (int k = 0; k < 256; k++) { uint32_t d = g4(c, 0x1C), f; if (!(gd(c, d) >> 31)) break; f = gd(c, d + 4); if ((f >> 21 & 3) != 3 || !(f >> 15 & 1)) BAD("strange frame %08x", f); get(c, gd(c, d + 8), c->buf, f & 0x7FF); out(c, f & 0x7FF); pd(c, d, 0); p4(c, 0x1C, gd(c, d + 12)); } vi_say(c, 2); }
static bool vi_rx(C *c, const uint8_t *b, uint32_t len) { uint32_t d = g4(c, 0x18); if (!(c->r[8] & 8) || !(c->r[8] & 2)) return true; if (!(gd(c, d) >> 31)) return false; if ((gd(c, d + 4) & 0x7FF) < len + 4) BAD("small place"); put(c, gd(c, d + 8), b, len); pd(c, d, (len + 4) << 16 | 0x8300); p4(c, 0x18, gd(c, d + 12)); vi_say(c, 1); return true; }
static void vi_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 8 && n == 2) { if (v & 0x8000) { vi_reset(c); return; } keep(c, a, v, n); room(c); return; } if (a == 9) { c->r[9] = v & ~0x60; if (v & 0x20) vi_tx(c); if (v & 0x40) room(c); return; } if (a == 12) { p2(c, 12, g2(c, 12) & ~v); ring(c); return; } if (a == 0x74) v &= ~0x20;
    if (a == 0x70) { if (v & 0x40) p2(c, 0x72, c->r[0x6C] == 1 ? phy_rd(c, c->r[0x71] & 31) : 0xFFFF); if (v & 0x20 && c->r[0x6C] == 1) phy_wr(c, c->r[0x71] & 31, g2(c, 0x72)); v &= ~0x60; } keep(c, a, v, n); if (a == 14) ring(c);
}
static void vi_link(C *c) { vi_say(c, 0x4000); }

// ---- National and SiS. sub: 0 National, 1 SiS
static int na_irq(C *c) { return g4(c, 0x18) & 1 && g4(c, 0x10) & g4(c, 0x14); }
static void na_say(C *c, uint32_t b) { p4(c, 0x10, g4(c, 0x10) | b); ring(c); }
static void na_reset(C *c) { memset(c->r, 0, 256); memcpy(c->r + 0x100, c->conf.macaddr.a, 6); c->x[0] = c->x[1] = c->x[2] = 0; }
static uint32_t na_rd(C *c, uint32_t a, int n) { if (a == 0x10) { uint32_t v = g4(c, 16); p4(c, 16, 0); ring(c); return v; } if (a == 0x4C) { uint32_t i = c->k->sub ? g4(c, 0x48) >> 16 & 15 : g4(c, 0x48) / 2 & 15; return i < 3 ? g2(c, 0x100 + i * 2) : 0; } if (a == 8 && c->k->sub) return c->x[3] << 4; if (a >= 0x80 && !c->k->sub) return phy_rd(c, (a - 0x80) / 4); return n == 2 ? g2(c, a) : g4(c, a); }
static bool na_rx(C *c, const uint8_t *b, uint32_t len) { if (!c->x[0] || !(g4(c, 0x48) >> 31)) return true; uint32_t d = g4(c, 0x30), s = gd(c, d + 4); if (s >> 31) { c->x[0] = 0; na_say(c, 0x20); return false; } if ((s & 0xFFF) < len + 4) BAD("small place"); put(c, gd(c, d + 8), b, len); pd(c, d + 4, 1u << 31 | 1 << 27 | (len + 4)); p4(c, 0x30, gd(c, d)); na_say(c, 1); return true; }
static void na_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 0) { if (v & 0x100) { na_reset(c); return; } if (v & 4) { c->x[0] = 1; room(c); } if (v & 1) { for (int k = 0; k < 256; k++) { uint32_t d = g4(c, 0x20), s = gd(c, d + 4); if (!(s >> 31)) break; if (s >> 30 & 1) BAD("half a frame"); get(c, gd(c, d + 8), c->buf, s & 0xFFF); out(c, s & 0xFFF); pd(c, d + 4, 1 << 27 | (s & 0xFFF)); p4(c, 0x20, gd(c, d)); } na_say(c, 0x40); } return; }
    if (a == 0x4C) { uint32_t i = c->k->sub ? g4(c, 0x48) >> 16 & 15 : g4(c, 0x48) / 2 & 15; if (i < 3) p2(c, 0x100 + i * 2, v); return; } if (a == 8 && c->k->sub) { c->x[3] = wire(c, v >> 6 & 1, v >> 5 & 1, v >> 4 & 1, 1); return; } if (a >= 0x80 && !c->k->sub) { phy_wr(c, (a - 0x80) / 4, v); return; }
    if ((a == 0x20 || a == 0x30) && v & 3) BAD("list at %x", v); keep(c, a, v, n); if (a == 0x14 || a == 0x18) ring(c);
}

// ---- 3Com. sub: 0 Boomerang, 1 Tornado. x: 0 window, 1 rx on, 2 tx on, 3 int mask, 4 status mask, 5 int bits, 6 held, 7 wire
static int tc_irq(C *c) { return c->x[5] & c->x[3] & c->x[4]; }
static void tc_say(C *c, uint32_t b) { c->x[5] |= b; ring(c); }
static void tc_reset(C *c) { memset(c->r, 0, 0x1000); memset(c->x, 0, sizeof c->x); c->x[7] = 2; }
static void tc_tx(C *c) { while (c->x[2] && !c->x[6] && g4(c, 0x24)) { uint32_t d = g4(c, 0x24), s = gd(c, d + 4), l = gd(c, d + 12); if (!(l >> 31)) BAD("half a frame"); if (!c->k->sub && (s & 0x1FFF) != (l & 0x1FFF)) BAD("says %u, is %u", s & 0x1FFF, l & 0x1FFF); if (s & 0x8000) BAD("wants a note for every frame, and nobody reads them"); get(c, gd(c, d + 8), c->buf, l & 0x1FFF); out(c, l & 0x1FFF); if (c->k->sub) pd(c, d + 4, s | 1 << 16); p4(c, 0x24, gd(c, d)); if (s >> 31) tc_say(c, 0x200); } }
static bool tc_rx(C *c, const uint8_t *b, uint32_t len) { if (!c->x[1]) return true; uint32_t d = g4(c, 0x38); if (!d || gd(c, d + 4) & 0x8000) return false; if ((gd(c, d + 12) & 0x1FFF) < len) BAD("small place"); put(c, gd(c, d + 8), b, len); pd(c, d + 4, 0x8000 | len); p4(c, 0x38, gd(c, d)); tc_say(c, 0x400); return true; }
static uint32_t tc_rd(C *c, uint32_t a, int n) { uint32_t w = c->x[0]; if (a == 14) return c->x[5] | (tc_irq(c) ? 1 : 0) | w << 13; if (a < 14) { if (w == 4 && a == 8) return c->x[7] << 1; return n == 4 ? g4(c, 0x200 + w * 16 + a) : g2(c, 0x200 + w * 16 + a); } return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void tc_wr(C *c, uint32_t a, uint32_t v, int n) {
    uint8_t *m = c->conf.macaddr.a; uint32_t w = c->x[0];
    if (a == 14) { uint32_t p = v & 0x7FF; switch (v >> 11) { case 0: tc_reset(c); break; case 1: c->x[0] = p & 7; break; case 3: case 5: c->x[1] = 0; break; case 4: c->x[1] = 1; room(c); break; case 6: if (p == 1) room(c); if (p == 2) c->x[6] = 1; if (p == 3) { c->x[6] = 0; tc_tx(c); } break; case 9: c->x[2] = 1; tc_tx(c); break; case 10: case 11: c->x[2] = 0; break; case 13: c->x[5] &= ~p; ring(c); break; case 14: c->x[3] = p; ring(c); break; case 15: c->x[4] = p; ring(c); break; case 16: break; default: BAD("command %u", v >> 11); } return; }
    if (a < 14) { if (w == 0 && a == 10) { uint32_t i = (v & 63) - 10; p2(c, 0x20C, i < 3 ? m[i * 2] << 8 | m[i * 2 + 1] : 0); } if (w == 4 && a == 8) { c->x[7] = wire(c, v & 1, v >> 2 & 1, v >> 1 & 1, 24); return; } keep(c, 0x200 + w * 16 + a, v, n); return; }
    if ((a == 0x24 || a == 0x38) && v & 7) BAD("list at %x", v); if (a == 0x24 && !c->x[6] && v) BAD("list changed while it's running"); keep(c, a, v, n);
}
#define MORE { "88e8053", 0x11AB, 0x4362, 0x15, 0xB6, mv_reset, mv_rd, mv_wr, mv_rx, mv_irq, 0 }, { "88e8056", 0x11AB, 0x4364, 0x12, 0xB4, mv_reset, mv_rd, mv_wr, mv_rx, mv_irq, 0 }, { "rhine100", 0x1106, 0x3065, 0x74, 0, vi_reset, 0, vi_wr, vi_rx, vi_irq, vi_link, 1 }, \
    { "dp83815-100", 0x100B, 0x0020, 0, 0, na_reset, na_rd, na_wr, na_rx, na_irq, 0, 1 }, { "sis900-100", 0x1039, 0x0900, 2, 1, na_reset, na_rd, na_wr, na_rx, na_irq, 0, 1 }, { "3c905-100", 0x10B7, 0x9050, 0, 0, tc_reset, tc_rd, tc_wr, tc_rx, tc_irq, 0, 1 }, { "3c905c-100", 0x10B7, 0x9200, 0x78, 1, tc_reset, tc_rd, tc_wr, tc_rx, tc_irq, 0, 1 }
