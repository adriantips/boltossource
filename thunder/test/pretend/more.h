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
static uint32_t tc_rd(C *c, uint32_t a, int n) { uint32_t w = c->x[0]; if (a == 14) return c->x[5] | (tc_irq(c) ? 1 : 0) | w << 13; if (a < 14) { if (w == 4 && a == 8) return c->x[7] << 1; if (w == 4 && a == 10) return g2(c, 0x24A) | (cable(c) && g2(c, 0x24A) & 0x80 && !(g4(c, 0x230) >> 20 & 15) ? 0x800 : 0); return n == 4 ? g4(c, 0x200 + w * 16 + a) : g2(c, 0x200 + w * 16 + a); } return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void tc_wr(C *c, uint32_t a, uint32_t v, int n) {
    uint8_t *m = c->conf.macaddr.a; uint32_t w = c->x[0];
    if (a == 14) { uint32_t p = v & 0x7FF; switch (v >> 11) { case 0: tc_reset(c); break; case 1: c->x[0] = p & 7; break; case 3: case 5: c->x[1] = 0; break; case 4: c->x[1] = 1; room(c); break; case 6: if (p == 1) room(c); if (p == 2) c->x[6] = 1; if (p == 3) { c->x[6] = 0; tc_tx(c); } break; case 9: c->x[2] = 1; tc_tx(c); break; case 10: case 11: c->x[2] = 0; break; case 13: c->x[5] &= ~p; ring(c); break; case 14: c->x[3] = p; ring(c); break; case 15: c->x[4] = p; ring(c); break; case 16: break; default: BAD("command %u", v >> 11); } return; }
    if (a < 14) { if (w == 0 && a == 10) { uint32_t i = (v & 63) - 10; p2(c, 0x20C, i < 3 ? m[i * 2] << 8 | m[i * 2 + 1] : 0); } if (w == 4 && a == 8) { c->x[7] = wire(c, v & 1, v >> 2 & 1, v >> 1 & 1, c->k->d == 0x9000 ? 99 : 24); return; } keep(c, 0x200 + w * 16 + a, v, n); return; }
    if ((a == 0x24 || a == 0x38) && v & 7) BAD("list at %x", v); if (a == 0x24 && !c->x[6] && v) BAD("list changed while it's running"); keep(c, a, v, n);
}
// ---- Broadcom 440x. x: 0 rx at, 1 tx at, 2 awake
#define SB 0x40000000u
static int bf_irq(C *c) { return (g4(c, 0x20) & g4(c, 0x24)) && c->r[0x4000 + 0xF94] & 2; }
static void bf_say(C *c, uint32_t b) { p4(c, 0x20, g4(c, 0x20) | b); ring(c); }
static void bf_reset(C *c) { uint8_t *m = c->conf.macaddr.a; memset(c->r, 0, 0x1000); p4(c, 0, 0x8400); p4(c, 0xF98, 1); for (int i = 0; i < 3; i++) p2(c, 0x104E + i * 2, m[i * 2] << 8 | m[i * 2 + 1]); c->x[0] = c->x[1] = 0; }
static uint32_t bf_win(C *c) { return ldl_le_p(c->pd.config + 0x80); }
static uint32_t bf_rd(C *c, uint32_t a, int n) { if (bf_win(c) == 0x18002000) a += 0x4000; else if (bf_win(c) != 0x18001000) BAD("the window points at %x", bf_win(c)); return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void bf_check(C *c, uint32_t a) { if (a - SB >= SB) BAD("%08x is out of its reach", a); }
static void bf_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (bf_win(c) == 0x18002000) { keep(c, a + 0x4000, v, n); return; } if (n != 4) BAD("%x wants all four bytes", a);
    if (a == 0xF98) { if (v & 1) { bf_reset(c); p4(c, a, v); } else p4(c, a, v); return; } if (g4(c, 0xF98) & 3 || !(g4(c, 0xF98) >> 16 & 1)) { BAD("writing %x while it's in reset", a); return; }
    if (a == 0x20) { p4(c, a, g4(c, a) & ~v); ring(c); return; } if (a == 0x41C) { p4(c, a, g4(c, a) & ~v); return; }
    if (a == 0x414) { int phy = v >> 23 & 31, r = v >> 18 & 31; if (v >> 30 != 1 || (v >> 16 & 3) != 2) BAD("strange message %08x", v); if (!(g4(c, 0x410) & 0x7F)) BAD("no clock for the phy"); if (g4(c, 0) & 0x8000) BAD("the phy is in reset"); if ((v >> 28 & 3) == 2) v = (v & ~0xFFFF) | (phy == 1 ? phy_rd(c, r) : 0xFFFF); else if (phy == 1) phy_wr(c, r, v & 0xFFFF); p4(c, 0x41C, g4(c, 0x41C) | 2); }
    if (a == 0x428) { if (v & 8) { uint8_t *m = c->conf.macaddr.a; if (g4(c, 0x424) != (0x10000u | m[0] << 8 | m[1])) BAD("wrong address"); } v &= ~(1u << 31); } if (a == 0x42C) { if (v & 2) v &= ~3; }
    keep(c, a, v, n); if (a == 0x24) ring(c); if (a == 0x218 || a == 0x42C) room(c);
    if (a == 0x208) { if (!(g4(c, 0x200) & 1) || !(g4(c, 0x42C) & 1)) { BAD("the sender is off"); return; } bf_check(c, g4(c, 0x204)); while (c->x[1] != v / 8) { uint32_t d = g4(c, 0x204) - SB + c->x[1] * 8, k = gd(c, d), b = gd(c, d + 4); bf_check(c, b); if (k >> 30 != 3) BAD("half a frame"); get(c, b - SB, c->buf, k & 0x1FFF); out(c, k & 0x1FFF); c->x[1] = k >> 28 & 1 ? 0 : c->x[1] + 1; } p4(c, 0x20C, c->x[1] * 8 | 0x2000); bf_say(c, 1 << 24); }
}
static bool bf_rx(C *c, const uint8_t *b, uint32_t len) {
    if (!(g4(c, 0x210) & 1) || !(g4(c, 0x42C) & 1)) return true; if (c->x[0] == g4(c, 0x218) / 8) return false; bf_check(c, g4(c, 0x214)); uint32_t d = g4(c, 0x214) - SB + c->x[0] * 8, k = gd(c, d), at = gd(c, d + 4), off = g4(c, 0x210) >> 1 & 127; bf_check(c, at);
    if ((k & 0x1FFF) < off + len + 4) { BAD("small place"); return true; } put(c, at - SB + off, b, len); uint16_t h[2] = { len + 4, 0x800 }; put(c, at - SB, h, 4); c->x[0] = k >> 28 & 1 ? 0 : c->x[0] + 1; p4(c, 0x21C, c->x[0] * 8 | 0x2000); bf_say(c, 1 << 16); return true;
}

// ---- the first Yukon. x: 0 rx at, 1 tx at, 2 what it's asking
static int yk_irq(C *c) { return g4(c, 8) & g4(c, 12); }
static void yk_say(C *c, uint32_t b) { p4(c, 8, g4(c, 8) | b); ring(c); }
static void yk_reset(C *c) { memset(c->r, 0, 0x4000); memcpy(c->r + 0x100, c->conf.macaddr.a, 6); c->r[0x11A] = 0x70; c->r[0x11B] = 0xB1; c->r[0x11C] = 32; p4(c, 0xF04, 1); p4(c, 0xF00, 1); c->x[0] = c->x[1] = 0; }
static void yk_wr(C *c, uint32_t a, uint32_t v, int n) {
    uint32_t *at = a >= 0x680 ? &c->x[1] : &c->x[0]; if (a == 4 && n == 1 && v & 1) { yk_reset(c); return; }
    if (a >= 0x2800 && a < 0x2900 && g4(c, 0xF00) & 1) { BAD("the network side is in reset"); return; } if (a == 0x2880) { if (g4(c, 0xF04) & 1 || !(g4(c, 0x15C) >> 25 & 1) || g4(c, 0x15C) >> 9 & 1) BAD("the phy is asleep"); int r = v >> 6 & 31; if (v & 0x20) { p2(c, 0x2884, v >> 11 ? 0xFFFF : phy_rd(c, r)); v |= 0x10; } else { phy_wr(c, r, g2(c, 0x2884)); v &= ~8; } }
    if (a == 0x2804 && v & 0x1800) { int s = speed(c); if ((v & 0x88) != (s == 1000 ? 0x88 : 8)) BAD("wrong speed %x at %d", v, s); }
    if (a == 0x420 || a == 0x6A0) { *at = v; if (v & 7) BAD("list at %x", v); }
    if (a == 0x434 || a == 0x6B4) { if (v & 2) { p4(c, 8, g4(c, 8) & ~(a == 0x434 ? 1u << 16 : 1u << 7)); ring(c); } if (n == 4) p4(c, a, (v & 0x2AAA00) == 0x2AAA00 ? 0x100 : 0); if (v & 0x10) { if (!(c->r[a + 1] & 1)) BAD("queue %x is still in reset", a); c->r[a] |= 0x10; if (a == 0x434) room(c); } }
    else keep(c, a, v, n); if (a == 12) ring(c); if (a == 0x2804) room(c);
    if ((a == 0x6B4 && v & 0x10) || a == 0x2804) { if (!(g2(c, 0x2804) & 0x1000)) return; if (!(c->r[0x210] & 2)) BAD("nobody lets it send"); if (!(g4(c, 0xD48) & 8) || !(c->r[0x800 + 0x280 + 0x28] & 8)) BAD("send fifo is off"); int k = 0; for (; k < 256 && c->x[1]; k++) { uint32_t d = c->x[1], s = gd(c, d); if (!(s >> 31)) break; if ((s >> 29 & 3) != 3 || (s >> 16 & 0xFF) != 0x55) BAD("strange thing to send %08x", s); get(c, gd(c, d + 8) | (uint64_t)gd(c, d + 12) << 32, c->buf, MIN(s & 0xFFFF, 4096)); out(c, s & 0xFFFF); pd(c, d, s & ~(1u << 31)); c->x[1] = gd(c, d + 4); } if (k) yk_say(c, 1 << 7); }
}
static bool yk_rx(C *c, const uint8_t *b, uint32_t len) {
    if (!(g2(c, 0x2804) & 0x800)) return true; if (!(c->r[0x434] & 0x10) || !(g4(c, 0xC48) & 8) || !(c->r[0x828] & 8)) { BAD("receive side is off"); return true; } uint32_t d = c->x[0], s = gd(c, d); if (!(s >> 31)) return false; if ((s & 0xFFFF) < len || !(g2(c, 0x280C) & 0x2000)) BAD("small place");
    put(c, gd(c, d + 8) | (uint64_t)gd(c, d + 12) << 32, b, len); pd(c, d + 16, len << 16 | 0x100); pd(c, d, 3u << 29 | 1 << 25 | len); c->x[0] = gd(c, d + 4); yk_say(c, 1 << 16); return true;
}

// ---- VIA Velocity. x: 0 rx at, 1 tx at, 2 places it may use, 3 control bits
static int ve_irq(C *c) { return c->x[3] >> 25 & 1 && g4(c, 0x24) & g4(c, 0x28); }
static void ve_say(C *c, uint32_t b) { p4(c, 0x24, g4(c, 0x24) | b); ring(c); }
static void ve_link(C *c) { int s = speed(c); c->r[0x6E] = c->r[0x70] & 0x80 && s ? 0x60 | (s == 1000 ? 0x10 : 0) : 0; ve_say(c, 0x8000); }
static void ve_reset(C *c) { memset(c->r, 0, 256); memcpy(c->r, c->conf.macaddr.a, 6); memset(c->x, 0, 16); c->r[0x6D] = 0x80; }
static uint32_t ve_rd(C *c, uint32_t a, int n) { if (a == 8) return n == 1 ? c->x[3] & 255 : c->x[3]; if (a == 0x6E) { int s = speed(c); return c->r[0x70] & 0x80 && s && c->phy[0] & 0x1000 ? 0x60 | (s == 1000 ? 0x10 : 0) : 0; } return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void ve_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (a == 8) { if (v & 0xC000) { ve_reset(c); return; } if (v & 1 && c->x[3] & 2) BAD("told to go while it's stopped"); c->x[3] |= v; if (v & 4) room(c); ring(c); return; } if (a == 12) { c->x[3] &= ~v; ring(c); return; } if (a == 0x24) { p4(c, a, g4(c, a) & ~v); ring(c); return; } if (a == 0x93) v &= ~0x20;
    if (a == 0x70) { if (v & 0x60 && c->r[0x70] & 0x80) BAD("asking the phy while it's watching it"); if (v & 0x40) p2(c, 0x72, phy_rd(c, c->r[0x71] & 31)); if (v & 0x20) phy_wr(c, c->r[0x71] & 31, g2(c, 0x72)); v &= ~0x60; c->r[0x6D] = v & 0x80 ? 0 : 0x80; }
    if (a == 0x5E) { if (v & 3) BAD("%u places, it wants fours", v); c->x[2] += v; if (c->x[2] > g2(c, 0x50) + 1) BAD("more places than there are"); room(c); return; } if (a == 0x34 || a == 0x36) { c->r[a - 4] &= ~v; return; } if (a == 0x32) { c->r[0x32] |= v & 3; room(c); return; } if (a == 0x54) c->x[1] = v; if (a == 0x3C) c->x[0] = v;
    if (a == 0x30) { p2(c, 0x30, g2(c, 0x30) | (v & 0x1111)); if (!(v & 4)) return; if (!(c->x[3] & 8) || !(g2(c, 0x30) & 1)) { BAD("the sender is off"); return; } int k = 0; for (; k < 256; k++) { uint64_t t = g4(c, 0x40), d = t + c->x[1] * 64; uint32_t s = gd(c, d), l; if (!(s >> 31)) break; l = gd(c, d + 12); if (gd(c, d + 4) >> 24 != 0x23) BAD("strange thing to send"); if ((l >> 16 & 0x3FFF) != (s >> 16 & 0x3FFF)) BAD("two lengths"); uint32_t was = c->x[1] ? c->x[1] - 1 : g2(c, 0x52); if (!(gd(c, t + was * 64 + 12) >> 31)) break; get(c, gd(c, d + 8) | (uint64_t)(l & 0xFFFF) << 32, c->buf, l >> 16 & 0x3FFF); out(c, l >> 16 & 0x3FFF); pd(c, t + was * 64 + 12, gd(c, t + was * 64 + 12) & ~(1u << 31)); pd(c, d, s & ~(1u << 31)); c->x[1] = c->x[1] >= g2(c, 0x52) ? 0 : c->x[1] + 1; } if (k) ve_say(c, 0x10); return; }
    keep(c, a, v, n); if (a == 0x28) ring(c);
}
static bool ve_rx(C *c, const uint8_t *b, uint32_t len) { if ((c->x[3] & 7) != 5 || !(c->r[0x32] & 1)) return true; if (!c->x[2]) return false; uint32_t d = g4(c, 0x38) + c->x[0] * 16, l; if (!(gd(c, d) >> 31)) { BAD("a place that isn't its own"); return true; } l = gd(c, d + 12); if ((l >> 16 & 0x3FFF) < len + 4) BAD("small place"); put(c, gd(c, d + 8) | (uint64_t)(l & 0xFFFF) << 32, b, len); pd(c, d, (len + 4) << 16 | 0x8300); c->x[2]--; c->x[0] = c->x[0] >= g2(c, 0x50) ? 0 : c->x[0] + 1; ve_say(c, 4); return true; }

// ---- Sundance. x: 0 rx on, 1 tx on, 7 wire
static int su_irq(C *c) { return g2(c, 0x4E) & g2(c, 0x4C); }
static void su_say(C *c, uint32_t b) { p2(c, 0x4E, g2(c, 0x4E) | b); ring(c); }
static void su_reset(C *c) { memset(c->r, 0, 128); memset(c->x, 0, sizeof c->x); c->x[7] = 1; }
static uint32_t su_rd(C *c, uint32_t a, int n) { if (a == 0x5E) return c->x[7] << 1; return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a); }
static void su_tx(C *c) { int k = 0; for (; k < 256 && c->x[1] && g4(c, 4); k++) { uint32_t d = g4(c, 4), l = gd(c, d + 12); if (!(l >> 31)) BAD("half a frame"); get(c, gd(c, d + 8), c->buf, l & 0x1FFF); out(c, l & 0x1FFF); pd(c, d + 4, gd(c, d + 4) | 1 << 16); p4(c, 4, gd(c, d)); } if (k) su_say(c, 0x200); }
static void su_wr(C *c, uint32_t a, uint32_t v, int n) {
    uint8_t *m = c->conf.macaddr.a; if (a == 0x30) { if (v >> 16) su_reset(c); return; } if (a == 0x36) { uint32_t i = (v & 255) - 16; if (v >> 8 != 2) BAD("strange rom command %x", v); p2(c, 0x34, i < 3 ? m[i * 2] | m[i * 2 + 1] << 8 : 0); return; } if (a == 0x4E) { p2(c, a, g2(c, a) & ~v); ring(c); return; } if (a == 0x5E) { c->x[7] = wire(c, v & 1, v >> 2 & 1, v >> 1 & 1, 1); return; }
    if (a == 0x52) { if (v & 0x800) c->x[0] = 1; if (v & 0x1000) c->x[0] = 0; if (v & 0x100) c->x[1] = 1; if (v & 0x200) c->x[1] = 0; room(c); su_tx(c); return; } if ((a == 4 || a == 0x10) && v & 7) BAD("list at %x", v); if (a == 4 && g4(c, 4)) BAD("list changed while it's running"); keep(c, a, v, n); if (a == 4) su_tx(c); if (a == 0x4C) ring(c);
}
static bool su_rx(C *c, const uint8_t *b, uint32_t len) { if (!c->x[0]) return true; uint32_t d = g4(c, 0x10); if (!d || gd(c, d + 4) & 0x8000) return false; if ((gd(c, d + 12) & 0x1FFF) < len) BAD("small place"); put(c, gd(c, d + 8), b, len); pd(c, d + 4, 0x8000 | len); p4(c, 0x10, gd(c, d)); su_say(c, 0x400); return true; }
#define MORE { "88e8053", 0x11AB, 0x4362, 0x15, 0xB6, mv_reset, mv_rd, mv_wr, mv_rx, mv_irq, 0 }, { "88e8056", 0x11AB, 0x4364, 0x12, 0xB4, mv_reset, mv_rd, mv_wr, mv_rx, mv_irq, 0 }, { "rhine100", 0x1106, 0x3065, 0x74, 0, vi_reset, 0, vi_wr, vi_rx, vi_irq, vi_link, 1 }, \
    { "dp83815-100", 0x100B, 0x0020, 0, 0, na_reset, na_rd, na_wr, na_rx, na_irq, 0, 1 }, { "sis900-100", 0x1039, 0x0900, 2, 1, na_reset, na_rd, na_wr, na_rx, na_irq, 0, 1 }, { "3c900-100", 0x10B7, 0x9000, 0, 0, tc_reset, tc_rd, tc_wr, tc_rx, tc_irq, 0, 1 }, { "3c905-100", 0x10B7, 0x9050, 0, 0, tc_reset, tc_rd, tc_wr, tc_rx, tc_irq, 0, 1 }, { "3c905c-100", 0x10B7, 0x9200, 0x78, 1, tc_reset, tc_rd, tc_wr, tc_rx, tc_irq, 0, 1 }, \
    { "bcm4401", 0x14E4, 0x170C, 2, 0, bf_reset, bf_rd, bf_wr, bf_rx, bf_irq, 0 }, { "88e8001", 0x11AB, 0x4320, 0x13, 0, yk_reset, 0, yk_wr, yk_rx, yk_irq, 0 }, { "vt6122", 0x1106, 0x3119, 0x11, 0, ve_reset, ve_rd, ve_wr, ve_rx, ve_irq, ve_link, 1 }, { "ip100a", 0x13F0, 0x0200, 0x31, 0, su_reset, su_rd, su_wr, su_rx, su_irq, 0, 1 }
