// A pretend Atheros card of the AR9300 family. No firmware here, so it watches the driver instead: is it awake, is the clock running, is it tuned to something
// that exists, does every note about a frame add up. And now and then a frame gets lost on the way, like in real life.
typedef struct At { Air air; int ver, rev, fuses, nss; u32 hp[16], lp[128]; int hh, hn, lh, ln; u32 ts; int sat, woken, reset, shifted; QEMUTimer *t; int64_t beat; u32 n; int next, hl[64]; u8 mem[4096], hold[64][2048]; } At;
#define A9 ((At *)c->w)
#define F9(a, m) ((g4(c, a) & (m)) >> __builtin_ctz(m))
static int a9_up(C *c) { return g4(c, 0x7040) & 1 && g4(c, 0x704C) & 1; }
static int a9_ears(C *c) { return a9_up(c) && g4(c, 0xA20C) & 1 && !(g4(c, 0x8048) & 0x2000020) && !(g4(c, 8) & 0x20) && g4(c, 0x803C); }
static int a9_tuned(C *c) {       // work back from the numbers in the tuner
    u32 v = g4(c, 0x16098); int two = g4(c, 0xA340) >> 29 & 1, one = A9->ver == 0x240 || A9->ver == 0x2C0; double x = v >> 2 & 0xFFFFFFF, f = !two ? x * 2 * 15 / 32768 : one ? x * 30 / 131072 : x * 15 / 65536; if (v >> 30 != 3 || !(g4(c, 0x1608C) & 2)) return 0;
    int m = f + 0.5, wide = g4(c, 0xA204) >> 2 & 1, k = m < 3000 ? m == 2484 ? 14 : (m - 2407) / 5 : (m - 5000) / 5; if (f - m > 0.01 || m - f > 0.01 || k < 1 || k > 177 || (one && k > 14)) { BAD("tuned to %.3f MHz", f); return 0; } if (wide != (int)(g4(c, 0x8318) & 1)) BAD("half of it thinks it's a wide channel");
    if (((g4(c, 0xA208) & 0x100) != 0) != (k > 14)) BAD("in the wrong mode for channel %d", k); return !wide ? k : g4(c, 0xA204) & 16 ? k - 2 : k + 2;
}
static int a9_irq(C *c) { return g4(c, 0x80) & g4(c, 0xA0) && g4(c, 0x24) & 1 && g4(c, 0x403C) & 2 && (!msi_enabled(&c->pd) || (g4(c, 0x40D4) & 7 && g4(c, 0x40A4) & 1)); }
static void a9_note(C *c, u32 b) { p4(c, 0x80, g4(c, 0x80) | b); ring(c); }
static void a9_say(C *c, u8 *f, int n, int bent) {
    static const u8 bc[6] = { 255, 255, 255, 255, 255, 255 }; u32 flt = g4(c, 0x803C); int k = f[0], q = (k & 0x0C) == 8, h = q && k & 0x80 ? 26 : 24, pad = h & 2, hp = k == 0x50; u8 b[2400]; u32 s[12] = { 0 }, me[2] = { g4(c, 0x8000), g4(c, 0x8004) & 0xFFFF }, at; if (!a9_ears(c)) return;
    if (f[4] & 1 ? memcmp(f + 4, bc, 6) ? !(flt & 2) : !(flt & 4) && k != 0x80 : memcmp(f + 4, me, 6) || !(flt & 1)) return; if (k == 0x80 && !(flt & 0x10) && !(flt & 0x200 && !memcmp(f + 16, c->r + 0x8008, 6))) return;
    if (hp ? !A9->hn : !A9->ln) { static int told; if (!told++) BAD("no buffers left"); return; } if (hp) { at = A9->hp[A9->hh]; A9->hh = (A9->hh + 1) & 15; A9->hn--; } else { at = A9->lp[A9->lh]; A9->lh = (A9->lh + 1) & 127; A9->ln--; }
    int all = n + pad + 4; if (all > (int)g4(c, 0x60)) { BAD("a frame of %d doesn't fit", all); return; } s[0] = 0x168C0000 | 12; s[1] = (q ? 0x87u : 0x0Bu) << 24 | 0x202020; s[2] = all; s[3] = us(); s[5] = 45u << 24 | 0x808080; s[11] = 3; if (bent) s[11] = 1 | 4;
    memcpy(b + 48, f, h); memset(b + 48 + h, 0x5A, pad); memcpy(b + 48 + h + pad, f + h, n - h); memset(b + 48 + n + pad, 0xCC, 4); put(c, at + 48, b + 48, all); put(c, at, s, 48); a9_note(c, hp ? 1 : 0x81000000);
}
static void a9_air(C *c, u8 *f, int n) { if (++A9->n % 997 == 0 && (f[0] & 0x0C) == 8 && A9->ln > 4) a9_say(c, f, n, 1); a9_say(c, f, n, 0); }      // that one got bent, so it's sent again
static void a9_sort(C *c, int to) { for (; A9->next != to; A9->next = (A9->next + 1) & 4095) { int i = A9->next & 63; if (A9->hl[i]) air_hear(c, A9->hold[i], A9->hl[i]); A9->hl[i] = 0; } }
static int a9_in(C *c, u8 *f, int n) {      // one of a row. They only go on in the right order
    int sq = lduw_le_p(f + 22) >> 4, d; if (A9->air.st != 2 || !A9->air.ba || (f[0] & 0xFC) != 0x88 || f[24] & 7) { A9->next = -1; return air_hear(c, f, n); } if (A9->next < 0) { A9->next = sq; memset(A9->hl, 0, sizeof A9->hl); } d = (sq - A9->next) & 4095; if (d > 2047) return 1; if (d > 63) { BAD("skips ahead by %d", d); a9_sort(c, (sq - 63) & 4095); }
    memcpy(A9->hold[sq & 63], f, n); A9->hl[sq & 63] = n; while (A9->hl[A9->next & 63]) a9_sort(c, (A9->next + 1) & 4095); return 1;
}
static void a9_buf(C *c, int hp, u32 a) {
    int n = hp ? A9->hn : A9->ln; if (!a || a & 3) BAD("a buffer at %x", a); if (n >= (hp ? 16 : 128)) { BAD("too many buffers"); return; } if (gd(c, a) >> 16 == 0x168C) BAD("a used buffer, with the old note still on it"); if (hp) A9->hp[(A9->hh + A9->hn++) & 15] = a; else A9->lp[(A9->lh + A9->ln++) & 127] = a; if (!hp) room(c);
}
static void a9_send(C *c, int q, u32 at) {
    u32 w[24], ba[2] = { 0, 0 }, first = 0; int n = 0, bytes = 0, want = 0, agg = 0, ok = 0, id = 0, noack = 0, five; static u32 told, drops; int ch = a9_tuned(c), len = A9->ver == 0x240 || A9->ver == 0x1C0 ? 0x17 : 0x18; five = ch > 14;
    if (!a9_up(c) || !(g4(c, 0xA20C) & 1)) { BAD("sending with the radio off"); return; } if (g4(c, 0x880) >> q & 1) return; if (!ch) BAD("sending on no channel"); if (g4(c, 0x1000 + q * 4) != 1u << q) BAD("queue %d isn't connected", q); if (!A9->ts) { BAD("nowhere to report"); return; }
    if (!(F9(0x1040 + q * 4, 0x3FF)) || F9(0x1040 + q * 4, 0x3FF) > F9(0x1040 + q * 4, 0xFFC00) || !F9(0x1040 + q * 4, 0xFF00000)) BAD("queue %d waits %x", q, g4(c, 0x1040 + q * 4)); if (at & 127) BAD("a job at %x", at);
    for (;; at = w[1]) {
        u32 s = 0; u8 f[2400]; get(c, at, w, 96); for (int i = 0; i < 24; i++) w[i] = le32_to_cpu(w[i]); for (int i = 0; i < 10; i++) s += w[i]; if (w[0] != (0x168C0000u | 0xC000 | q << 8 | len)) BAD("a job that starts with %08x", w[0]); if ((w[10] & 0xFFFF) != ((s & 0xFFFF) + (s >> 16) & 0xFFFF)) BAD("a job that doesn't add up");
        int fl = w[11] & 0xFFF, bl = w[3] >> 16, is = w[12] >> 30 & 1, more = w[12] >> 29 & 1; if (w[3] & 0xF000FFFF || w[5] || w[7] || w[9] || bl > 2000 || bl < 16) { BAD("a frame of %d bytes", bl); return; } get(c, w[2], f, bl); int h = (f[0] & 0x0C) == 8 ? f[0] & 0x80 ? 26 : 24 : (f[0] & 0x0C) == 4 ? 16 : 24, pad = h & 2; id = w[10] >> 16;
        if (fl != bl - pad + 4) BAD("says %d, is %d", fl, bl - pad + 4); if (!n) { agg = is; want = w[17] & 0xFFFF; noack = w[12] >> 24 & 1; } if (is != agg || (more && !is)) BAD("half a bundle"); if (noack != (f[4] & 1)) BAD("waits for an answer from everybody"); if (w[17] >> 26 & 7) BAD("wants help with a secret");
        for (int i = 0; i < 4; i++) { int t = w[13] >> (16 + i * 4) & 15, r = w[14] >> i * 8 & 255, fg = w[18] >> i * 5 & 31; if (!t) continue; if (!(r & 0x80 ? (r & 127) < 8 * A9->nss : (r >= 8 && r < 16) || (!five && r >= 0x18 && r < 0x20))) BAD("speed %02x on channel %d", r, ch); if (is && !(r & 0x80)) BAD("a bundle at an old speed"); if (fg & 1 && (!(g4(c, 0xA204) & 4) || !(r & 0x80))) BAD("wide where it can't be"); if (!(fg >> 2) || fg >> 2 & ~g4(c, 0x832C)) BAD("on antennas %x", fg >> 2); if (!(w[15 + i / 2] >> (i & 1) * 16 & 0x7FFF)) BAD("takes no time"); if ((w[15 + i / 2] >> (i & 1) * 16 & 0x7FFF) > 5500 && is) BAD("a bundle of %u us", w[15 + i / 2] >> (i & 1) * 16 & 0x7FFF); }
        if (!(w[13] >> 16 & 15)) BAD("doesn't even try"); u8 g[2400]; memcpy(g, f, h); memcpy(g + h, f + h + pad, bl - h - pad); if (agg) { int del = w[17] >> 18 & 255, sq = lduw_le_p(g + 22) >> 4; if (!n) first = sq; u32 d = (sq - first) & 4095; if (d > 63 && d < 4033) BAD("a bundle that spans %u", d); bytes += 4 + fl; if (more) { bytes += (4 - (fl & 3)) % 4 + del * 4; if (fl + del * 4 < 256) BAD("no time to breathe after %d bytes", fl); }
            if (++told % 701 == 0) drops++; else if (d < 64) { a9_in(c, g, bl - pad); ba[d >> 5] |= 1u << (d & 31); ok = 1; } } else if (f[0] == 0x84) { ok = 1; int to = lduw_le_p(f + 18) >> 4; if (bl != 20) BAD("a strange goodbye"); if (A9->next >= 0 && ((to - A9->next) & 4095) < 2048) a9_sort(c, to); } else ok = a9_in(c, g, bl - pad) || noack;
        if (++n > 32) { BAD("a bundle without an end"); return; } if (!more) { if (w[1]) BAD("a loose end"); break; } if (!w[1]) { BAD("a bundle that just stops"); return; }
    }
    if (agg && bytes != want) BAD("a bundle of %d that says %d", bytes, want); if (agg && bytes > 65535) BAD("too much at once"); u32 s[9] = { 0x168C8000 | q << 8 | 9, (u32)id << 16, agg && ok ? 1u << 30 : 0, ok ? 1 : 2, us(), ba[0], ba[1], 40u << 24, 1 | first << 1 }; u32 to = A9->ts + A9->sat * 36; if (gd(c, to + 32) & 1) BAD("the driver doesn't read its mail"); put(c, to, s, 36); A9->sat++; if (A9->ts + A9->sat * 36 + 36 > g4(c, 0x834)) A9->sat = 0; a9_note(c, 0x40);
}
static void a9_zero(C *c, int cold) { memset(c->r, 0, 0x2000); memset(c->r + 0x8000, 0, 0x800); memset(c->r + 0x9000, 0, 0x3000); if (cold) memset(c->r + 0x8800, 0xA5, 0x800); A9->hn = A9->ln = A9->hh = A9->lh = A9->sat = 0; A9->ts = 0; A9->reset++; A9->shifted = 0; if (A9->ver == 0x240) p4(c, 0xA644, 1u << 31); }
static void a9_tick(void *o) {
    C *c = o; int64_t t = us(); if (a9_ears(c) && t - A9->beat > 90000) { int ch = a9_tuned(c); A9->beat = t; for (int i = 0; i < 2; i++) if (aps[i].ch == ch) air_beacon(c, i, 0x80, all_); } timer_mod(A9->t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 20);
}
static u32 a9_rd(C *c, u32 a, int n) {
    if (n != 4) BAD("half a register, %x", a); int core = a < 0x2000 || (a >= 0x8000 && a < 0x14000) || (a >= 0x16000 && a < 0x17000); if (core && !a9_up(c)) { BAD("reads %x while it's asleep", a); return 0xDEADBEEF; }
    if (a >= 0x2000 && a < 0x4000) { u32 o = (a - 0x2000) / 4 * 2; p4(c, 0x4084, A9->fuses ? 0xFFFF : lduw_le_p(A9->mem + (o & 4095))); return 0; } if (a >= 0x14000 && a < 0x15000) { p4(c, 0x15F1C, A9->fuses ? ldl_le_p(A9->mem + (a & 4095)) : 0); p4(c, 0x15F18, 4); return 0; }
    switch (a) {
    case 0x4020: return A9->ver << 12 | A9->rev << 8 | 0xFF; case 0x7044: return !(g4(c, 0x7040) & 1) ? 1 : g4(c, 0x704C) & 1 ? 2 : 4; case 0x4038: return a9_irq(c) ? 2 : 0; case 0x840: return 0; case 0xC0: { u32 v = g4(c, 0x80); p4(c, 0x80, 0); return v; }
    case 0x4028: return 0; case 8: return g4(c, 8) & 0x20 ? g4(c, 8) & ~0xCu : A9->ln ? 0xC : 0; case 0x806C: return 0; case 0xFC: return 0;
    } if (a >= 0x9B00 && a < 0x9C00 && !(a & 0)) { static const u32 t[6] = { 1500 << 12 | 300 | (150u & 255) << 24, 0 | (100u & 0xFFF) << 4, 1500 | 80 << 12 | (250u & 255) << 24, 0 | 1500 << 4, 40 | 120 << 12 | (1500u & 255) << 24, 1500 >> 8 | 60 << 4 }; int i = (a - 0x9B00) / 4 % 3; return t[i * 2 + (g4(c, 0xA370) >> 3 & 1)]; } if ((a >= 0xAB00 && a < 0xAC00) || (a >= 0xBB00 && a < 0xBC00)) return a9_rd(c, 0x9B00 | (a & 255), n);
    return g4(c, a);
}
static void a9_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (n != 4) BAD("half a register, %x", a); if (a + 4 > SPAN) return; int core = a < 0x2000 || (a >= 0x8000 && a < 0x14000) || (a >= 0x16000 && a < 0x17000); if (core && !a9_up(c)) { BAD("writes %x while it's asleep", a); return; }
    if (a >= 0x800 && a < 0x828) { a9_send(c, (a - 0x800) / 4, v); return; } if (a >= 0x16000 && a < 0x17000 && a >> 4 != 0x1618 && !(g4(c, 0x7014))) BAD("sets up the radio before its clock"); if (a >= 0x16100) A9->shifted++;
    switch (a) {
    case 0x7000: if (v & 1) a9_zero(c, v >> 1 & 1); break; case 0x7040: if (!(v & 1)) { a9_zero(c, 1); p4(c, 0x7014, 0); } break; case 0x74: case 0x78: a9_buf(c, a == 0x74, v); return; case 0x80: p4(c, 0x80, g4(c, 0x80) & ~v); ring(c); return; case 0x830: A9->ts = v; A9->sat = 0; break;
    case 0xA20C: if (v & 1) { if (!g4(c, 0x7014)) BAD("on without a clock"); if (A9->shifted < 20) BAD("on with nothing set up, %d", A9->shifted); if (!a9_tuned(c)) BAD("on, but tuned to nothing"); if (!g4(c, 0xA2A0) || !g4(c, 0x832C)) BAD("on without antennas"); for (int i = 0; i < 128; i++) if (g4(c, 0x8814 + i * 32) != 7) { BAD("somebody's old keys are still in there"); break; } } break;
    case 0xA2C4: if (v & 1) { if (!(g4(c, 0xA20C) & 1)) BAD("measuring with the radio off"); for (int i = 0; i < 3; i++) p4(c, 0xA68C + i * 0x1000, 6 << 1); v &= ~1u; } if (v & 2) { v &= ~2u; if (v & 0x8000) for (int i = 0; i < 3; i++) { p4(c, 0x9E1C + i * 0x1000, (g4(c, 0x9E1C + i * 0x1000) & 0xFFFFF) | (u32)(-112 & 0x1FF) << 20); p4(c, 0x9830 + i * 0x1000, (g4(c, 0x9830 + i * 0x1000) & 0xFFFF) | (u32)(-112 & 0x1FF) << 16); } } break;
    case 0xA640: v &= ~1u; break; case 0x980C: if (v & 0x10000) { v &= ~0x10000u; for (int i = 0; i < 3; i++) { p4(c, 0x98C0 + i * 0x1000, 40000000); p4(c, 0x98C4 + i * 0x1000, 39000000); p4(c, 0x98C8 + i * 0x1000, (u32)-900000); } } break;
    case 0x24: case 0xA0: case 0x403C: case 0x40D4: case 0x40A4: { int was = a9_irq(c); p4(c, a, v); if (!was || !msi_enabled(&c->pd)) ring(c); return; }
    } keep(c, a, v, n);
}
static bool a9_rx(C *c, const uint8_t *b, uint32_t len) { if (A9->air.st == 2 && a9_ears(c) && A9->ln < 16) return false; if (a9_ears(c)) air_wire(c, b, len); return true; }
static void a9_piece(C *c, int *at, int code, int ref, const u8 *d, int n) { u8 h[4] = { code << 5 | (ref & 31), (ref & 32) << 2 | n >> 4, (n & 15) << 4 | 2, 1 }; u32 s = 0; for (int i = 0; i < 4; i++) A9->mem[(*at)--] = h[i]; for (int i = 0; i < n; i++) { A9->mem[(*at)--] = d[i]; s += d[i]; } A9->mem[(*at)--] = s; A9->mem[(*at)--] = s >> 8; }
static void a9_reset(C *c) {
    static const struct { const char *n; int ver, rev, fuses, nss, tmpl, chains; } k[] = { { "9485", 0x240, 1, 1, 1, 2, 0x11 }, { "9462", 0x280, 2, 1, 2, 2, 0x33 }, { "9462b", 0x280, 3, 1, 2, 2, 0x33 }, { "9565", 0x2C0, 1, 1, 1, 15, 0x11 }, { "9380", 0x1C0, 3, 0, 2, 4, 0x77 }, { "9580", 0x1C0, 4, 0, 2, 3, 0x77 } };
    if (!c->w) { c->w = g_malloc0(sizeof(At)); A9->t = timer_new_ms(QEMU_CLOCK_VIRTUAL, a9_tick, c); A9->air.say = a9_air; A9->air.tuned = a9_tuned; }
    for (int i = 0; i < ARRAY_SIZE(k); i++) if (!strcmp(k[i].n, c->chip)) {
        A9->ver = k[i].ver; A9->rev = k[i].rev; A9->fuses = k[i].fuses; A9->nss = k[i].nss; memset(A9->mem, k[i].fuses ? 0 : 255, 4096); int at = !k[i].fuses ? 4095 : k[i].ver == 0x240 ? 0x1FF : 0x3FF; u8 d[16] = { 2, 6 }; memcpy(d + 2, c->conf.macaddr.a, 6); a9_piece(c, &at, 3, k[i].tmpl, d, 8);
        u8 e[4] = { 32, 2, k[i].chains, k[i].nss > 1 ? 3 : 2 }; a9_piece(c, &at, 3, 0, e, 4); d[2] ^= 0x40; int bad = at; a9_piece(c, &at, 3, 0, d, 8); A9->mem[bad - 6] ^= 1;      // the last one got damaged, it shouldn't believe that one
    }
    memset(c->r, 0, SPAN); p4(c, 0x4004, 0x40000); timer_mod(A9->t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 20);
}
#define AT9(n, d) { n, 0x168C, d, 1, 0, a9_reset, a9_rd, a9_wr, a9_rx, a9_irq }
#define ATHEROS AT9("9485", 0x32), AT9("9462", 0x34), AT9("9462b", 0x34), AT9("9565", 0x36), AT9("9380", 0x30), AT9("9580", 0x33)
