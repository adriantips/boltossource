// A pretend Intel Wi-Fi card, all four generations. It reads the real firmware file from the host (PRETEND_FW=folder) and checks that every byte of it
// arrives where it should. Then it plays that firmware: every question has to have the right size, come at the right time and be about something that exists.
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
#undef ADD
#undef DEL
#include "iwl.h"
typedef struct Iw {
    Air air; int fam; const char *file; u8 *fw; long fwn; u32 flags, rev, rf; GHashTable *pr, *sr; u32 mr, mw, prr, prw; int held, awake, hello, alive, starts, inited, nvmdone, base, isinit;
    u64 rfree, rused, rstat, cring, bcs; u32 closed, rwr, rn; u32 fill; int filln; struct { u64 ring, bc; u32 rd; int on, sta, tid, primed; } q[32]; struct { int on, ch, wide, pos; } phy[3]; int mac, bound, sta, link, air_, assoc, tlc, cfg, dqa, quota, bas, rates, power, ant, badq, pnvm;
    u8 *pend; int npend; QEMUTimer *t; int looking, look5, look2, named; int64_t beat; u32 loaded[2]; u8 m[8192]; u8 *big;
} Iw;
#define W ((Iw *)c->w)
#define KEY(x) GUINT_TO_POINTER(x)
static u32 g_get(GHashTable *h, u32 a) { return GPOINTER_TO_UINT(g_hash_table_lookup(h, KEY(a))); }
static void g_set(GHashTable *h, u32 a, u32 v) { g_hash_table_insert(h, KEY(a), GUINT_TO_POINTER(v)); }
#define LOW(x) (((x) & 0xFFFFF) | (W->fam == 210 && ((x) >> 20 & 15) == 13 ? 0x300000 : 0))      // the chip only looks at this much of an address
#define PR(x) g_get(W->pr, (x) & 0xFFFFF)
static int iw_irq(C *c) { return (g4(c, 8) & g4(c, 0xC)) != 0; }
static void iw_say(C *c, u32 b) { p4(c, 8, g4(c, 8) | b); ring(c); }
static u32 iw_room(C *c) { return (W->rwr - W->closed) & (W->rn - 1); }
static void iw_close(C *c) {      // this buffer's full, next
    if (!W->filln) return; W->filln = 0; W->closed = (W->closed + 1) & (W->rn - 1); u8 s[2]; stw_le_p(s, W->closed); put(c, W->rstat, s, 2); p4(c, 0x10, g4(c, 0x10) | 0x40030000); iw_say(c, 1u << 31);
}
static void iw_tell(C *c, int id, int qid, int idx, const void *d, u32 n) {
    u8 b[4096]; if (!W->rn) { BAD("nowhere to put an answer"); return; } if (!iw_room(c)) { static int told; if (!told++) BAD("no buffers left"); return; } memset(b, 0, 8); stl_le_p(b, n + 4); b[4] = id; b[5] = id >> 8; b[6] = idx; b[7] = qid; if (n > 4080) abort(); memcpy(b + 8, d, n);
    u32 i = W->closed; u64 to; if (W->fam == 7 || W->fam == 8) to = (u64)gd(c, W->rfree + i * 4) << 8; else if (W->fam == 210) { if (gd(c, W->rfree + i * 16) != i) BAD("buffer %u has the wrong name", i); to = gd(c, W->rfree + i * 16 + 8) | (u64)gd(c, W->rfree + i * 16 + 12) << 32; } else { to = gd(c, W->rfree + i * 8) | (u64)gd(c, W->rfree + i * 8 + 4) << 32; if (W->fam == 22 && (to & 4095) != i) BAD("buffer %u has the wrong name", i); to &= ~4095ull; }
    if (!to || to & 255) { BAD("buffer %u is at %llx", i, (unsigned long long)to); return; } u32 at = W->filln, k = (n + 8 + 63) & ~63u; if (at + k > 4096) { iw_close(c); iw_tell(c, id, qid, idx, d, n); return; } put(c, to + at, b, n + 8); W->filln = at + k; if (W->filln < 4096) pd(c, to + W->filln, 0x55550000); if (W->fam == 210) iw_close(c);
}
static void iw_note(C *c, int id, const void *d, u32 n) { iw_tell(c, id, 0x80, 0, d, n); }
static void iw_later(C *c, int ms) { timer_mod(W->t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + ms); }

// ---- the radio
static int iw_tuned(C *c) { return W->phy[0].on ? W->phy[0].ch : 0; }
static void iw_air(C *c, u8 *f, int n) {
    u8 b[2400], *d = b; if (!W->mac && !W->looking) return; int five = W->looking ? f[24 + 8 + 4] == 5 : 0, h = (f[0] & 0x0C) == 8 && f[0] & 0x80 ? 26 : 24; (void)five;
    if (W->fam < 9) { memset(b, 0, 68); stl_le_p(b + 4, us()); stl_le_p(b + 28, 52); stl_le_p(b + 56, 0x4100); iw_note(c, C_RXPHY, b, 68); stw_le_p(b, n); stw_le_p(b + 2, 0); memcpy(b + 4, f, n); stl_le_p(b + 4 + n, 3); iw_note(c, C_RX, b, n + 8); }
    else { int k = W->fam == 210 ? 64 : 48, v = W->fam == 210 ? 36 : 28, pad = h & 3 ? 2 : 0; memset(b, 0, k); stw_le_p(b, n + pad); if (pad) b[3] = 0x20; stl_le_p(b + 12, 3); b[v + 4] = 52; b[v + 5] = 60; stl_le_p(b + v + 8, us()); d += k; memcpy(d, f, h); memset(d + h, 0xEE, pad); memcpy(d + h + pad, f + h, n - h); iw_note(c, C_RX, b, k + n + pad); }
    iw_close(c);
}
static void iw_tick(void *o) {
    C *c = o; if (!W->alive) return; int64_t t = us();
    if (W->looking) { static const u8 none[24]; if (W->look5) air_beacon(c, 0, 0x80, all_); if (W->look2) air_beacon(c, 1, 0x80, all_); W->looking = 0; iw_note(c, W->fam == 7 ? C_LSCANDONE : W->fam < 22 ? C_SCANITER : C_SCANITER, none, 24); iw_note(c, W->fam == 7 ? C_LSCANDONE : C_SCANDONE, none, 24); iw_close(c); }
    if (W->mac && t - W->beat > 90000) { W->beat = t; int ch = iw_tuned(c); for (int i = 0; i < 2; i++) if (aps[i].ch == ch) air_beacon(c, i, 0x80, all_); } iw_later(c, 20);
}

// ---- its firmware
static const u8 *iw_sec(C *c, int kind, int n, u32 *to, u32 *len) { const u8 *p = W->fw + 88, *e = W->fw + W->fwn; while (p + 8 <= e) { u32 t = ldl_le_p(p), l = ldl_le_p(p + 4); p += 8; if (t == kind && !n--) { *to = ldl_le_p(p); *len = l - 4; return p + 4; } p += (l + 3) & ~3u; } return NULL; }
static u32 iw_word(C *c, int kind, int bit) { const u8 *p = W->fw + 88, *e = W->fw + W->fwn; while (p + 8 <= e) { u32 t = ldl_le_p(p), l = ldl_le_p(p + 4); p += 8; if (t == kind && (bit < 0 || ldl_le_p(p) == bit >> 5)) return bit < 0 ? ldl_le_p(p) : ldl_le_p(p + 4) >> (bit & 31) & 1; p += (l + 3) & ~3u; } return 0; }
static int iw_ver(C *c, int id) { const u8 *p = W->fw + 88, *e = W->fw + W->fwn; while (p + 8 <= e) { u32 t = ldl_le_p(p), l = ldl_le_p(p + 4); p += 8; if (t == 48) for (u32 i = 0; i + 4 <= l; i += 4) if (p[i] == (id & 255) && p[i + 1] == (id >> 8 ? id >> 8 : 1)) return p[i + 2]; p += (l + 3) & ~3u; } return -1; }
#define CAN(n) iw_word(c, 30, n)
#define API(n) iw_word(c, 29, n)
static void iw_load(C *c) {       // the old way: one piece at a time
    u32 v = g4(c, 0x1E20), to = g4(c, 0x19C8), n = g4(c, 0x194C) & 0xFFFFFFF; u64 a = g4(c, 0x1948) | (u64)(g4(c, 0x194C) >> 28) << 32; if (!(v >> 31)) return; if (!n || n > 0x20000 || a & 255) BAD("carrying %x bytes from %llx", n, (unsigned long long)a); if (g4(c, 0x1E28) != (1 << 20 | 1 << 12 | 3)) BAD("carrying without saying how");
    if (to >= 0x40000 && to < 0x58000 && !(PR(0xA01FF8) & 1)) BAD("the far memory isn't open"); if (W->fam == 8 && !(PR(0x300C) & 0x1000000)) BAD("the processors are still held");
    if (!W->big) W->big = g_malloc0(1 << 24); if (to + (u64)n <= 1 << 24) get(c, a, W->big + to, n); W->loaded[0] += n; p4(c, 0x10, g4(c, 0x10) | 3); iw_say(c, 1 << 27);
}
static void iw_check(C *c) {      // did all of it arrive?
    for (int kind = 19; kind < 21; kind++) { u32 to, n, sum = 0; int bad = 0, any = 0, stop = 0; const u8 *p; for (int i = 0; (p = iw_sec(c, kind, i, &to, &n)); i++) { if (to == 0xAAAABBBB) stop = 1; if (to == 0xFFFFCCCC || stop) continue; sum += n; any = 1; if (to + (u64)n <= 1 << 24 && memcmp(W->big + to, p, n)) bad++; } if (any && sum == W->loaded[0] && !bad) { W->isinit = kind == 20; W->loaded[0] = 0; return; } } BAD("%x bytes of firmware, and they're neither the first nor the second one", W->loaded[0]); W->loaded[0] = 0;
}
static void iw_wake(C *c) {
    u8 a[144] = { 0 }; W->alive = 1; W->starts++; stw_le_p(a, 0xCAFE); stl_le_p(a + 20, 0x800000);
    if (W->fam < 22) { iw_check(c); W->rn = W->fam == 9 ? 512 : 256; if (W->fam == 9) { W->rfree = PR(0xA08000) | (u64)PR(0xA08004) << 32; W->rstat = PR(0xA08200) | (u64)PR(0xA08204) << 32; if (!(PR(0xA09820) >> 31) || PR(0xA0980C) != 0x10001) BAD("the receiver is off"); } else { W->rfree = (u64)g4(c, 0x1BC4) << 8; W->rstat = (u64)g4(c, 0x1BC0) << 4; if (!(g4(c, 0x1C00) >> 31)) BAD("the receiver is off"); }
        W->rwr = g4(c, W->fam == 9 ? 0x1C80 : 0x1BC8); stl_le_p(a + 40, 0xA00000); if (!W->rwr) BAD("no buffers for the first hello"); for (int i = 0; i < 32; i++) W->q[i].ring = (u64)g4(c, 0x19D0 + 4 * i) << 8; iw_tell(c, C_ALIVE, 0x80, 0, a, 56); }
    else { W->rn = 512; W->rwr = 0; W->hello = 1; iw_say(c, 1); return; }      // the receiver's ready, and once there are buffers it says hello
    iw_close(c); iw_say(c, 1); iw_later(c, 20);
}
static void iw_hello(C *c) { u8 a[144] = { 0 }; W->hello = 0; stw_le_p(a, 0xCAFE); stl_le_p(a + 20, 0x800000); stl_le_p(a + 116, W->fam == 210 ? 0x1234 : 0); stl_le_p(a + 120, W->fam == 210 ? 7 : 0); iw_tell(c, C_ALIVE, 0x80, 0, a, W->fam == 210 ? 144 : 128); iw_close(c); iw_later(c, 20); }
static void iw_parts(C *c, u64 um, u64 lm, u64 vm) { u64 at[3] = { lm, um, vm }; int part = 0, k = 0; u32 to, n; const u8 *p; u8 *b = g_malloc(1 << 20); for (int i = 0; (p = iw_sec(c, 19, i, &to, &n)); i++) { if (to == 0xFFFFCCCC || to == 0xAAAABBBB) { part++; k = 0; continue; } u64 a = gd(c, at[part] + k * 8) | (u64)gd(c, at[part] + k * 8 + 4) << 32; k++; if (!a) { BAD("part %d.%d is missing", part, k); continue; } get(c, a, b, MIN(n, 1 << 20)); if (memcmp(b, p, n)) BAD("part %d.%d isn't what it should be", part, k); } g_free(b); }
static void iw_boot(C *c) {       // the new way: it all lies in memory, and there's a note
    if (W->fam == 22) { struct m_ctx x; u64 a = g4(c, 0x40) | (u64)g4(c, 0x44) << 32; get(c, a, &x, sizeof x); if (x.size != sizeof x / 4 || x.flags != (1 << 8 | 9 << 4 | 4 << 9) || x.mac != (u16)W->rev) BAD("a strange note (%u %x %x)", x.size, x.flags, x.mac); W->rfree = x.rfree; W->rused = x.rused; W->rstat = x.rstat; W->q[0].ring = x.cmdq; if (x.cmdn != 5) BAD("its question ring has %d", x.cmdn); a += offsetof(struct m_ctx, umac); iw_parts(c, a, a + 512, a + 1024); }
    else { struct m_ctx3 x; struct m_scratch s; u64 a = g4(c, 0x118) | (u64)g4(c, 0x11C) << 32, l = g4(c, 0x120) | (u64)g4(c, 0x124) << 32; get(c, a, &x, sizeof x); get(c, x.scratch, &s, sizeof s); if (!(g4(c, 0) & 2)) BAD("nobody told it to start by itself"); if (x.scratchn != sizeof s || s.size != sizeof s / 4 || !(s.flags & 1 << 16) || !(s.flags & 1 << 17)) BAD("a strange note"); if (x.mtrn != 5 || x.mcrn != 9 || !x.info || !x.trtail || !x.crtail) BAD("rings of an odd size"); W->rfree = s.rfree; W->rused = x.mcr; W->rstat = x.crhead; W->q[0].ring = x.mtr; W->bcs = x.scratch;
        u32 to, n = g4(c, 0x128); const u8 *p = iw_sec(c, 52, 0, &to, &n); if (!p || g4(c, 0x128) != n + 4) BAD("the little loader has %u bytes", g4(c, 0x128)); else { u8 *b = g_malloc(n + 4); get(c, l, b, n + 4); if (memcmp(b, p - 4, n + 4)) BAD("the little loader isn't what it should be"); g_free(b); } a = x.scratch + offsetof(struct m_scratch, umac); iw_parts(c, a, a + 512, a + 1024); }
    if (W->rfree & 255 || W->rstat & 15 || W->q[0].ring & 255 || !W->rused) BAD("something isn't on a round address"); iw_wake(c);
}
static void iw_down(C *c) { W->alive = W->hello = W->inited = W->nvmdone = W->mac = W->bound = W->sta = W->link = W->air_ = W->assoc = W->cfg = W->dqa = W->bas = W->looking = W->rates = W->ant = W->power = W->tlc = W->pnvm = 0; W->closed = W->filln = W->rn = 0; memset(W->q, 0, sizeof W->q); memset(W->phy, 0, sizeof W->phy); W->loaded[0] = 0; W->air.st = 0; g_hash_table_remove_all(W->pr); memset(c->r, 0, 0x2000); }

// ---- questions
#define WANT(x, ...) do { if (!(x)) BAD(__VA_ARGS__); } while (0)
static int iw_nvm(C *c, const u8 *d, u8 *o) {
    static u8 s[16][4096]; int what = lduw_le_p(d + 2), at = lduw_le_p(d + 4), len = lduw_le_p(d + 6), n = 0; const u8 *m = c->conf.macaddr.a; memset(s, 0, sizeof s); u16 ok = 0x0F0F;
    if (W->fam == 7) { if (what == 0) { n = 512; for (int i = 0; i < 6; i++) s[0][42 + (i ^ 1)] = m[i]; } if (what == 1) { n = 3000; stw_le_p(s[1] + 2, 0x3300); stw_le_p(s[1] + 4, 15); if (!strstr(W->file, "3168")) for (int i = 0; i < 39; i++) stw_le_p(s[1] + 64 + i * 2, ok); } if (what == 8 && strstr(W->file, "3168")) { n = 200; for (int i = 0; i < 39; i++) stw_le_p(s[8] + i * 2, ok); } }
    else { if (what == 1) { n = 200; stw_le_p(s[1], 0xE40); } if (what == 3) { n = 3000; for (int i = 0; i < 51; i++) stw_le_p(s[3] + i * 2, ok); stw_le_p(s[3] + 0x507 * 2, 7); } if (what == 12) { n = 64; stl_le_p(s[12], 0x33000000); stl_le_p(s[12] + 4, 15); } if (what == 11) { n = 32; memcpy(s[11] + 2, m, 6); } } if (what == 4 || what == 5) n = 2048;
    if (at >= n && !(at && at == n)) return -1; n = MIN(len, n - at); stw_le_p(o, at); stw_le_p(o + 2, n); stw_le_p(o + 4, what); stw_le_p(o + 6, 0); memcpy(o + 8, s[what] + at, n); return n + 8;
}
static void iw_channels(C *c, int ch, int flags) { if (ch == 36) W->look5 = 1; if (ch == 6) W->look2 = 1; if (ch < 1 || ch > 181 || (ch > 14 && ch < 36)) BAD("channel %d", ch); if (flags) W->named = 1; }
static void iw_probe(C *c, const u8 *p, int newer) { const u16 *h = (const u16 *)p; const u8 *b = p + (newer ? 20 : 16); int all = newer ? 8 : 6; WANT(h[0] == 0 && h[1] == 26, "a question with a header of %d", h[1]); WANT(b[0] == 0x40 && !memcmp(b + 10, c->conf.macaddr.a, 6), "a question from nobody"); for (int i = 1; i <= all / 2; i++) { int o = h[i * 2], n = h[i * 2 + 1], e = o; if (!n) continue; while (e < o + n) e += 2 + b[e + 1]; WANT(e == o + n && e < 512, "band %d of the question doesn't add up", i); } }
static void iw_ask(C *c, int idx, const u8 *b, u32 n) {
    static u8 o[4096]; memset(o, 0, 512); int nw = W->fam >= 22, g = b[1] & 63, wide = nw || g, h = wide ? 8 : 4, id = g > 1 || (g == 1 && !nw) ? g << 8 | b[0] : b[0], on = 0, r = 0, fail = 0; const u8 *d = b + h; if (nw && (id == (C_SCANCFG & 255) || id == (C_SCANREQ & 255))) id |= 0x100; n -= h; if (b[2] != (idx & 255)) BAD("question %x says it's number %d of %d", id, b[2], idx); if (wide && lduw_le_p(b + 4) != n) BAD("question %x: %u bytes, but it says %u", id, n, lduw_le_p(b + 4));
#define SZ(x) do { if (n != (u32)(x)) { BAD("question %x has %u bytes, not %u", id, n, (u32)(x)); fail = 1; } } while (0)
#define L(x) ldl_le_p(d + (x))
    if (W->isinit && id != C_BT && id != C_NVM && id != C_SMART && id != C_TXANT && id != C_PHYCFG) BAD("question %x to the first firmware", id); int pre = id == C_EXTCFG || id == C_NVMDONE || id == C_NVMINFO; if (nw && !W->inited && !pre) BAD("question %x before it's ready", id);
    switch (id) {
    case C_NVM: SZ(8); WANT(L(0) >> 16 != 2, "that part doesn't exist"); r = iw_nvm(c, d, o); if (r < 0) { fail = 2; r = 4; } break;
    case C_BT: SZ(8); WANT(L(0) == 3, "bluetooth %x", L(0)); break; case C_TXANT: SZ(4); WANT(L(0) && L(0) < 4, "antennas %x", L(0)); W->ant = 1; break; case C_SOC: SZ(8); break; case C_DQA: SZ(4); W->dqa = 1; break; case C_BACKOFF: SZ(4); break; case C_HEAT: SZ(20); break; case C_LTR: SZ(32); break; case C_POWER: SZ(4); W->power = 1; break; case C_BEACONS: SZ(W->fam < 9 ? 44 : 60); break;
    case C_PHYCFG: SZ(12); WANT(W->ant, "the radio before its antennas"); if (W->isinit) { u8 k[64] = { 0 }; stw_le_p(k, 1); stw_le_p(k + 2, 40); iw_note(c, C_CALIB, k, 44); stw_le_p(k, 2); iw_note(c, C_CALIB, k, 44); for (int i = 0; i < 9; i++) { stw_le_p(k, 4); stw_le_p(k + 4, i); iw_note(c, C_CALIB, k, 44); stw_le_p(k, 5); iw_note(c, C_CALIB, k, 44); } on = C_INITDONE; } else { WANT(W->cfg == 20, "it only got %d of 20 notes about the radio", W->cfg); } break;
    case C_PHYDB: SZ(44); W->cfg++; break; case C_COUNTRY: SZ(CAN(F_COUNTRIES) || nw ? 28 : 4); WANT(lduw_le_p(d) == 0x5A5A, "country %x", lduw_le_p(d)); break;
    case C_SMART: SZ(sizeof(struct m_smart)); WANT(L(0) == 1 || L(0) == 3, "buffering %u", L(0)); WANT(!API(A_SMART), "buffering is its own business"); break;
    case C_PAGES: { SZ(sizeof(struct m_pages)); struct m_pages m; memcpy(&m, d, sizeof m); u32 to, l, pages = iw_word(c, 32, -1) / 4096; const u8 *p; int i = 0; while ((p = iw_sec(c, 19, i, &to, &l)) && to != 0xAAAABBBB) i++; WANT(m.size == 15 && m.n == (pages + 7) / 8 && (m.flags & 255) == pages - 8 * (m.n - 1), "pages: %x %u of %u", m.flags, m.n, pages); p = iw_sec(c, 19, i + 2, &to, &l); static u8 t[32768]; for (u32 k = 0; p && k < m.n; k++) { u32 z = MIN(32768, l - MIN(l, k * 32768)); get(c, (u64)m.at[k + 1] << 12, t, 32768); if (z && memcmp(t, p + k * 32768, z)) BAD("page block %u isn't right", k); } p = iw_sec(c, 19, i + 1, &to, &l); get(c, (u64)m.at[0] << 12, t, 4096); if (!p || memcmp(t, p, l)) BAD("the page list isn't right"); W->pnvm = 1; break; }
    case C_QUEUE: { SZ(12); struct m_txq m; memcpy(&m, d, 12); WANT(W->dqa, "rings before it knows how"); WANT(m.q < 31 && m.on == 1 && m.win == 64 && W->q[m.q].primed, "ring %d wasn't set back first", m.q); W->q[m.q].on = 1; W->q[m.q].rd = 0; break; }
    case C_ADDSTA: {
        SZ(API(A_STA) || nw ? 48 : 44); struct m_sta m; memset(&m, 0, sizeof m); memcpy(&m, d, MIN(n, 48)); r = 4; stl_le_p(o, 1); WANT(!W->link, "the old way of adding somebody"); if (m.sta == 1 && !nw) { WANT(!m.mod && m.queues == 2 && W->q[1].on, "a strange helper"); break; } WANT(m.sta == 0, "somebody number %d", m.sta);
        if (!m.mod) { WANT(!W->sta && W->bound, "somebody new, but there's no place"); W->sta = 1; WANT(m.addr[0] == 2, "somebody without a name"); } else WANT(W->sta, "changing nobody"); if (m.state & 8) { WANT(n < 48 || (m.win && m.win <= 64), "a window of %d", m.win); W->bas |= 1 << m.addba; stl_le_p(o, 0x8001 | 0 << 8); } if (m.state & 16) W->bas &= ~(1 << m.delba); if (!nw && !m.state && !(m.mask & 1 << 12)) WANT(m.queues == 0x1E0, "rings %x", m.queues); break; }
    case C_DELSTA: SZ(4); WANT(W->sta, "removing nobody"); W->sta = 0; break; case C_FLUSH: SZ(8); WANT(W->sta, "sweeping for nobody"); r = nw ? 132 : 4; if (nw) stw_le_p(o, 0); break;
    case C_PHY: { int i, ch, w, p, act = L(4); if (W->fam < 9) { SZ(36); struct m_phy m; memcpy(&m, d, 36); ch = m.ch; w = m.width; p = m.pos; WANT(m.band == (ch <= 14), "the band and channel %d", ch); WANT(m.rx & 6 && m.tx, "no antennas"); } else if (W->fam == 9) { SZ(40); struct m_phyu m; memcpy(&m, d, 40); ch = m.ch; w = m.width; p = m.pos; WANT(m.band == (ch <= 14), "the band and channel %d", ch); WANT(m.rx & 6 && m.tx, "no antennas"); } else { SZ(32); struct m_phyn m; memcpy(&m, d, 32); ch = m.ch; w = m.width; p = m.pos; WANT(m.band == (ch <= 14), "the band and channel %d", ch); WANT(m.lmac == (CAN(F_CDB) && ch > 14), "the wrong half for channel %d", ch); }
        i = L(0); WANT(i < 3 && act >= 1 && act <= 3, "radio %d, %d", i, act); i %= 3; WANT(act == 1 ? !W->phy[i].on : W->phy[i].on, "radio %d can't do %d now", i, act); W->phy[i].on = act != 3; W->phy[i].ch = ch; W->phy[i].wide = w; W->phy[i].pos = p; if (w == 2) WANT(ch - 42 == (p == 1 ? -6 : p == 0 ? -2 : p == 4 ? 2 : 6), "channel %d sits at %d", ch, p); break; }
    case C_RLC: SZ(32); WANT(W->phy[0].on && L(4), "ears for a radio that's off"); break;
    case C_MAC: { SZ(148); struct m_mac m; memcpy(&m, d, 148); WANT(!W->link && !(CAN(F_MLD) && W->fam == 210), "the old way of joining"); WANT(m.type == 5 && !memcmp(m.me, c->conf.macaddr.a, 6) && m.ap[0] == 2, "who's who?"); WANT(m.action == 1 ? !W->mac : W->mac, "a place that can't do %d now", m.action); if (m.action != 3) { for (int i = 0, k = nw ? 1 : 0; i < 4; i++, k++) WANT(m.ac[k].fifos == 1 << k && m.ac[k].min && m.ac[k].max >= m.ac[k].min && m.ac[k].aifsn >= 2 && m.ac[k].aifsn < 16, "lane %d: %d %d %d %d", k, m.ac[k].min, m.ac[k].max, m.ac[k].aifsn, m.ac[k].fifos); WANT(m.ofdm & 1, "no answers"); WANT(m.assoc || m.filter & 64, "deaf to beacons"); if (m.assoc) { WANT(m.aid == 5 && m.bi == 100 && m.dtim == 200 && m.bi_inv == 0xFFFFFFFFu / 100 && m.heard, "the beat's off: %u %u %u", m.aid, m.bi, m.dtim); WANT(W->air.st == 2, "says it's in, and isn't"); } } W->mac = m.action != 3; W->assoc = m.assoc; if (m.action == 3) WANT(!W->bound && !W->sta, "leaves people behind"); break; }
    case C_BIND: { SZ(CAN(F_CDB) || nw ? 28 : 24); struct m_bind m; memset(&m, 0, sizeof m); memcpy(&m, d, MIN(n, 28)); WANT(m.mac[1] == ~0u && m.mac[2] == ~0u && !m.mac[0], "tied to %x %x", m.mac[1], m.mac[2]); WANT(m.action == 1 ? W->mac && !W->bound : W->bound && !W->sta, "can't tie %d now", m.action); W->bound = m.action == 1; if (CAN(F_CDB)) WANT(m.lmac == (W->phy[0].ch > 14), "tied to the wrong half"); r = 4; break; }
    case C_QUOTA: { SZ(API(A_QUOTA) ? 64 : 48); int k = API(A_QUOTA) ? 16 : 12; WANT(!CAN(F_NOQUOTA) && !L(0) && (L(4) == 128 || !L(4)), "shares %x %u", L(0), L(4)); for (int i = 1; i < 4; i++) WANT(L(i * k) == ~0u, "share %d for %x", i, L(i * k)); W->quota = L(4); break; }
    case C_RATES: { SZ(88); struct m_rates m; memcpy(&m, d, 88); WANT(m.one && m.one < 4 && m.time == 4000, "speeds without antennas"); for (int i = 0; i < 16; i++) { u32 v = m.t[i]; WANT(v & 0xC000 && (v & 0x4000000 ? (v & 15) < 10 : v & 256 ? (v & 0xFF) < 8 : 1), "speed %d is %x", i, v); if (W->phy[0].ch > 14) WANT(!(v & 512), "a slow speed that 5 GHz doesn't have"); WANT((v >> 11 & 3) <= W->phy[0].wide, "wider than the channel: %x", v); } W->rates = 1; break; }
    case C_TIME: { SZ(36); struct m_time m; memcpy(&m, d, 36); r = 16; if (m.action == 1) { WANT(W->mac && W->bound && m.len && m.every && m.times == 1 && m.how & 1 << 11, "a strange appointment"); W->air_ = 1; stl_le_p(o + 8, 77); on = C_TIMENOTE; } else { WANT(m.id == 77, "calls off appointment %u", m.id); W->air_ = 0; } break; }
    case C_PROTECT: { SZ(24); WANT(L(4) == 1 || L(4) == 3, "a strange appointment"); if (L(4) == 1) { WANT(W->mac && L(12), "a strange appointment"); W->air_ = 1; on = C_PROTNOTE; } else W->air_ = 0; break; }
    case C_MCAST: SZ(12); WANT(d[0] == 1 && d[3] == 1, "deaf to the crowd"); break; case C_MACPOWER: SZ(40); WANT(lduw_le_p(d + 6) >= 25, "checks in every %u s", lduw_le_p(d + 6)); break;
    case C_LSCAN: { SZ(764 + 12 * 40 + 528); const u8 *x = d + 764; WANT(d[4] && L(12) & 1, "looking at nothing"); W->look5 = W->look2 = W->named = 0; for (int i = 0; i < d[4]; i++) iw_channels(c, lduw_le_p(x + i * 12 + 4), ldl_le_p(x + i * 12) & 2); WANT(lduw_le_p(x + 6) == 1, "how often?"); iw_probe(c, d + 764 + 480, 0); WANT(W->phy[0].on, "looking without a radio"); W->looking = 1; iw_later(c, 60); break; }
    case C_SCANREQ: { W->look5 = W->look2 = W->named = 0; WANT(!W->looking, "looking twice"); if (nw) { SZ(sizeof(struct m_scan)); struct m_scan *m = (void *)(uintptr_t)d; int v = iw_ver(c, C_SCANREQ); WANT(m->n && m->n < 67 && m->budget && m->passive[0] >= 100 && m->passive[1] >= 100, "looking at nothing"); for (int i = 0; i < m->n; i++) { u32 b5 = m->c[i].ch > 14; iw_channels(c, m->c[i].ch, m->c[i].flags & 1); WANT(m->c[i].b == 1 && (v >= 16 ? m->c[i].flags >> 30 == !b5 && m->c[i].a == 0x80 : m->c[i].a == !b5), "channel %d is in the wrong band", m->c[i].ch); } iw_probe(c, (u8 *)&m->p, 1); WANT(m->plan[0].n == 1, "how often?"); WANT(!m->ssid[0].n == !!(m->flags & 1 << 11), "asks for a name, or doesn't"); }
        else { int k = W->fam == 9 ? 52 : 48, nch = iw_word(c, 31, -1); SZ(k + 8 * nch + 1220); int cnt = d[k - 3]; WANT(cnt && cnt <= nch, "looking at %d channels", cnt); for (int i = 0; i < cnt; i++) { const u8 *x = d + k + i * 8; iw_channels(c, x[4], x[0] & 1); WANT(x[5] == 1, "how often?"); } const struct m_tail *t = (const void *)(d + k + 8 * nch); WANT(t->plan[0].n == 1, "how often?"); iw_probe(c, (const u8 *)&t->p, 0); } W->looking = 1; iw_later(c, 60); break; }
    case C_SCANCFG: if (nw) SZ(12); else { int nch = iw_word(c, 31, -1); SZ(36 + nch); WANT(!memcmp(d + 28, c->conf.macaddr.a, 6) && d[34] == 1 && d[36] == 1 && L(0) >> 26, "a strange plan for looking"); } break;
    case C_EXTCFG: SZ(4); WANT(L(0) == 2, "a strange start"); break; case C_NVMDONE: SZ(4); W->nvmdone = 1; on = C_INITDONE; break;
    case C_NVMINFO: { SZ(4); u8 *i = o; r = 468; i[7] = 1; stl_le_p(i + 8, 15); stl_le_p(i + 12, 3); stl_le_p(i + 16, 3); stl_le_p(i + 20, 1); stl_le_p(i + 24, 51); for (int k = 0; k < 51; k++) stl_le_p(i + 28 + k * 4, 0x0F0F); WANT(W->inited, "asks before it's ready"); break; }
    case C_NQUEUE: { SZ(36); struct m_nqueue m; memcpy(&m, d, 36); WANT(m.sta == 1 && (W->sta || m.op), "a ring for nobody"); if (!m.op) { int k = !W->q[1].on ? 1 : 2; WANT(m.size == 5 && m.bytes && m.ring && !(m.ring & 255), "a strange ring"); WANT(m.tid == (k == 1 ? 15 : 0), "ring %d for %d", k, m.tid); W->q[k].on = 1; W->q[k].rd = 0; W->q[k].ring = m.ring; W->q[k].bc = m.bytes; W->q[k].tid = m.tid; r = 8; stw_le_p(o, k); } else { int k = L(8) == 15 ? 1 : L(8) == 0 ? 2 : 0; WANT(k && W->q[k].on && !L(12), "closes ring %x", L(8)); W->q[k].on = 0; r = 8; } break; }
    case C_TLC: { SZ(28); struct m_tlc m; memcpy(&m, d, 28); WANT(W->sta && m.ht[0][0] && m.chains && m.most >= 2304 && m.width == W->phy[0].wide && (m.mode == 2 ? m.ht[0][0] < 0x400 : m.ht[0][0] < 256), "speeds %x at %d", m.ht[0][0], m.width); W->tlc = 1; on = C_TLCNOTE; break; }
    case C_BAID: SZ(16); if (!L(0)) { WANT(L(4) == 1 && lduw_le_p(d + 14) && lduw_le_p(d + 14) <= 64, "a strange bundle"); W->bas |= 1 << d[8]; } else { WANT(L(0) == 2 && !L(12), "ends a strange bundle"); W->bas &= ~(1 << d[8]); } r = 4; break;
    case C_NMAC: { SZ(52); struct m_nmac m; memcpy(&m, d, 52); W->link |= 4; WANT(CAN(F_MLD), "it's too old for that"); if (m.action == 3) { WANT(W->mac && !W->sta, "leaves people behind"); W->mac = 0; W->link = 0; break; } WANT((m.action == 1) == !W->mac && m.type == 5 && !memcmp(m.me, c->conf.macaddr.a, 6), "who's who?"); WANT(m.assoc ? m.aid == 5 && W->air.st == 2 : m.filter & 8, "deaf to beacons"); W->mac = 1; W->assoc = m.assoc; break; }
    case C_NLINK: { SZ(208); struct m_nlink m; memcpy(&m, d, 208); if (m.action == 1) { WANT(W->mac && !(W->link & 1), "a second link"); W->link |= 1; } else if (m.action == 3) { WANT(W->link & 1 && !(W->link & 2), "cuts a live link"); W->link &= ~1; } else { WANT(W->link & 1 && m.what & 1, "changes no link"); if (m.on) WANT(m.ofdm & 1 && m.ac[1].fifos == 2 && m.ac[4].min && !m.phy, "a strange link"); if (m.what & 16) WANT(m.bi == 100 && m.dtim == 200, "the beat's off: %u %u", m.bi, m.dtim); W->link = m.on ? W->link | 2 : W->link & ~2; W->bound = m.on; } break; }
    case C_NSTA: { SZ(96); struct m_nsta m; memcpy(&m, d, 96); WANT(W->link & 2 && m.addr[0] == 2 && !memcmp(m.addr, m.mld, 6), "somebody new, but there's no place"); if (W->sta) WANT(m.aid == 5, "number %u", m.aid); W->sta = 1; break; } case C_NSTADEL: SZ(4); WANT(W->sta, "removing nobody"); W->sta = 0; break;
    default: BAD("question %x, which nobody ever told it about", id); fail = 1;
    }
    iw_tell(c, id, 0, idx & 255, o, r ? r : 4); if (fail) { u8 f = (id >> 8) | 0x40; u32 i = W->closed; (void)f; (void)i; } W->badq += fail == 1;
    if (on == C_INITDONE) { u8 z[4] = { 0 }; W->inited = 1; iw_note(c, C_INITDONE, z, 4); } if (on == C_TIMENOTE) { u8 z[24] = { 0 }; stl_le_p(z + 8, 77); stl_le_p(z + 16, 1); stl_le_p(z + 20, 1); iw_note(c, C_TIMENOTE, z, 24); } if (on == C_PROTNOTE) { u8 z[16] = { 0 }; stl_le_p(z + 4, 1); stl_le_p(z + 8, 1); iw_note(c, C_PROTNOTE, z, 16); } if (on == C_TLCNOTE) { u8 z[20] = { 0 }; stl_le_p(z + 4, 1); stl_le_p(z + 8, 3 << 8 | 7 | 1 << 14); iw_note(c, C_TLCNOTE, z, 20); } iw_close(c);
}

// ---- sending
static void iw_frame(C *c, int k, int idx, u8 *b, u32 n, int tbs, u32 first) {
    int nw = W->fam >= 22, t = W->fam == 210 ? 28 : nw ? 20 : 56, pad = 0, len, slow; u8 *f; WANT(first == (nw ? 20 : 16), "the first piece has %u bytes", first); if (b[0] != C_TX || b[2] != (idx & 255) || b[3] != k) BAD("a frame that says it's %x, %d of ring %d", b[0], b[2], b[3]); if (n < 4 + t + 24) { BAD("half a frame"); return; }
    len = lduw_le_p(b + 4); f = b + 4 + t; int h = (f[0] & 0x0C) == 8 && f[0] & 0x80 ? 26 : 24; u32 rate, off;
    if (!nw) { struct m_tx m; memcpy(&m, b + 4, 56); off = m.off; pad = m.off >> 13 & 1; slow = !(m.flags & 0x10); rate = m.rate; WANT(!!(m.flags & 1 << 20) == pad, "says two things about its padding"); WANT(!!(m.flags & 8) == !(f[4] & 1), "waits for the wrong answer"); WANT(m.sta == 0 && m.life == ~0u, "sending for %d", m.sta); u64 a = m.back | (u64)m.backhi << 32; WANT(a && !(a & 3), "nowhere to note the tries"); WANT(!!(m.flags & 1 << 13) == !(h == 26), "whose numbers?"); WANT(m.tid == (h == 26 ? f[24] & 7 : 8), "lane %d", m.tid); }
    else if (W->fam == 22) { struct m_tx2 m; memcpy(&m, b + 4, 20); off = m.off; pad = off >> 13 & 1; slow = m.flags & 1; rate = m.rate; WANT(m.flags & 2, "wants it to encrypt"); } else { struct m_tx3 m; memcpy(&m, b + 4, 28); off = m.off; pad = off >> 13 & 1; slow = m.flags & 1; rate = m.rate; WANT(m.flags & 2, "wants it to encrypt"); }
    WANT(pad == !!(h & 3), "padding %d with a header of %d", pad, h); if (nw && pad) WANT((off >> 8 & 31) == h / 2, "a header of %d", off >> 8 & 31); pad *= 2; WANT((int)n == 4 + t + len + pad, "%u bytes for a frame of %d", n, len); u8 z[2300]; if (len > 2300 || (int)n < 4 + t + len + pad) return; memcpy(z, f, h); memcpy(z + h, f + h + pad, len - h);
    u8 e[2]; if (nw) { get(c, W->q[k].bc + (idx & 255) * 2, e, 2); int ch = (2 + tbs * 10 + 63) / 64 - 1, w = W->fam == 22 ? (len + 3) / 4 | ch << 12 : len | ch << 14; WANT(lduw_le_p(e) == w, "the length list says %x, not %x", lduw_le_p(e), w); } else { u64 a = ((u64)PR(0xA02C08) << 10) + k * 640 + (idx & 255) * 2; int w = len + 8; if (W->flags & 16) w = (w + 3) / 4; get(c, a, e, 2); WANT(lduw_le_p(e) == w, "the length list says %x, not %x", lduw_le_p(e), w); }
    int data = (f[0] & 0x4C) == 8, five = iw_tuned(c) > 14; if (slow) { u32 want = nw ? (five ? 0x100 : 0) : five ? 13 : 0x200 | 10; WANT((rate & 0x73FF) == (want | 0x4000) || (W->fam == 9 && (rate & 0xB3FF) == (want | 0x8000)), "a careful frame at %x", rate); } else { WANT(data && !(f[4] & 1), "a careful frame in a hurry"); WANT(nw ? W->tlc || 1 : W->rates, "nobody told it how fast"); } WANT(W->sta, "sending before there's anybody"); if (f[0] == 0xB0) WANT(W->air_, "says hello without having the air"); if (nw && k == 2) WANT(h == 26 && !(f[24] & 7), "the wrong lane");
    int ok = air_hear(c, z, len); u8 r[64] = { 0 }; u32 at = nw ? 40 : 36; int nx = (idx + 1) & (W->fam == 210 ? 65535 : 255);
    if (nw && k == 2) { u8 a[48] = { 0 }; stw_le_p(a + 28, 1); stw_le_p(a + 30, 1); stw_le_p(a + 36, 2); stw_le_p(a + 38, nx & 255); iw_note(c, C_BA, a, 44); } else { r[0] = 1; stl_le_p(r + 4, rate ? rate : 0x4100); stw_le_p(r + at, ok || f[4] & 1 ? 1 : 0x83); stl_le_p(r + at + 4, nx & 4095); iw_tell(c, C_TX, k, idx & 255, r, at + 8); } iw_close(c);
}
static void iw_bell(C *c, u32 v) {
    int nw = W->fam >= 22, k = nw ? v >> 16 : v >> 8, to = nw ? v & 0xFFFF : v & 255, all = W->fam == 210 ? 65536 : 256; if (k > 31) { BAD("ring %d", k); return; } if (!nw && !W->alive) return; if (!nw && !W->q[k].on && k) { W->q[k].primed = 1; if (to) BAD("ring %d isn't open", k); return; } if (!nw && !k && !(PR(0xA02E54) & 1)) return; if (!W->alive || (nw && k && !W->q[k].on)) { BAD("ring %d isn't open", k); return; }
    if (W->fam == 7 && !W->held && !k) BAD("a question while it may be asleep"); if (to >= all) { BAD("%d of %d", to, all); return; }
    for (int pat = 0; W->q[k].rd != to && pat < 256; pat++) {
        u32 i = W->q[k].rd, s = i & 255, n = 0, first = 0; u8 d[256]; u64 a = W->q[k].ring + s * (nw ? 256 : 128); get(c, a, d, nw ? 256 : 128); int tbs = nw ? lduw_le_p(d) : d[3]; W->q[k].rd = (i + 1) % all; if (tbs < 1 || tbs > 20) { BAD("ring %d place %u has %d pieces", k, s, tbs); continue; }
        for (int t = 0; t < tbs; t++) { u64 p; u32 l; if (nw) { l = lduw_le_p(d + 2 + t * 10); p = ldq_le_p(d + 4 + t * 10); } else { u32 h = lduw_le_p(d + 8 + t * 6); p = ldl_le_p(d + 4 + t * 6) | (u64)(h & 15) << 32; l = h >> 4; } if (!l || !p || n + l > sizeof W->m) { BAD("piece %d of ring %d: %u bytes at %llx", t, k, l, (unsigned long long)p); break; } if (!t) first = l; get(c, p, W->m + n, l); n += l; }
        if (k) iw_frame(c, k, i, W->m, n, tbs, first); else { if (nw && tbs > 1) WANT(first == 20, "a question's first piece has %u bytes", first); u8 q[8192]; memcpy(q, W->m, n); iw_ask(c, i, q, n); }
    }
}

// ---- registers
static u32 iw_prd(C *c, u32 a) { a = LOW(a); if (a == 0x09808 || a == 0x07824) return 1u << 31; if (a == 0x04068) return 0; if (a == 0x200B0) { if (!(PR(0xA03030) >> 31)) BAD("asks for its edition too early"); return W->fam == 8 ? 3 << 24 : 0; } return g_get(W->pr, a); }
static void iw_pwr(C *c, u32 a, u32 v) {
    u32 u = W->fam == 210 ? 0x300000 : 0; a = LOW(a); g_set(W->pr, a, v); if (W->fam >= 22 && a == 0x05C44 + u && v & 1) iw_boot(c); if (W->fam != 210 || a != 0x05C04 + u || !(v & 1 << 20)) return;
    u8 z[4] = { 0 }; struct m_scratch s; get(c, W->bcs, &s, sizeof s); if (s.pnvm) { u32 n = 0; for (int i = 0; i < 64; i++) { u64 p = gd(c, s.pnvm + i * 8) | (u64)gd(c, s.pnvm + i * 8 + 4) << 32; if (p) n++; } WANT(s.pnvmn && n, "extra settings without anything in them"); W->pnvm = 1; } iw_note(c, C_PNVMDONE, z, 4); iw_close(c);
}
static u32 iw_rd(C *c, u32 a, int n) {
    switch (a) {
    case 0x24: { u32 v = g4(c, 0x24); if (v & 4) v |= 1; return v | 1 << 27; } case 0x28: return W->rev; case 0x9C: return W->rf; case 0x450: { u32 x = W->prr & 0xFFFFFF; if (!W->held && g4(c, 0x24) & 4) BAD("reads %x while it may be asleep", x); WANT(W->prr >> 24 == 3, "reads %x the wrong way", W->prr); return iw_prd(c, x); }
    case 0x41C: { u32 v = g_get(W->sr, W->mr); W->mr += 4; return v; } case 0x1C44: return 1 << 24; case 0x1EB0: return 0xFF0000; case 0x380: case 0x384: return 0; case 0x388: return ldl_be_p(c->conf.macaddr.a); case 0x38C: return lduw_be_p(c->conf.macaddr.a + 4);
    } return n == 1 ? c->r[a] : n == 2 ? g2(c, a) : g4(c, a);
}
static void iw_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (n != 4 && a != 4 && a != 5) BAD("half a register, %x", a);
    switch (a) {
    case 8: p4(c, 8, g4(c, 8) & ~v); ring(c); return; case 0x10: p4(c, 0x10, g4(c, 0x10) & ~v); return; case 0xC: p4(c, 0xC, v); ring(c); return;
    case 0x20: if (v & 0x80) { iw_down(c); W->held = 0; p4(c, 0x20, 0); return; } if (v & 0x200) v |= 0x100; p4(c, 0x20, v); if (!v && W->fam == 7 && W->loaded[0]) iw_wake(c); return;
    case 0x24: if (v & 8 && !(v & 4)) BAD("wants it awake, but its clock's off"); W->held = v >> 3 & 1; p4(c, 0x24, v & ~1u); return; case 0: p4(c, 0, v & ~0x08000000u); return;
    case 0x448: W->prr = v; return; case 0x444: W->prw = v; return; case 0x44C: { u32 x = W->prw & 0xFFFFFF; if (!W->held && g4(c, 0x24) & 4) BAD("writes %x while it may be asleep", x); WANT(W->prw >> 24 == 3, "writes %x the wrong way", W->prw); iw_pwr(c, x, v); return; }
    case 0x40C: W->mr = v; return; case 0x410: W->mw = v; return; case 0x418: if (!W->held) BAD("writes its memory while it may be asleep"); g_set(W->sr, W->mw, v); W->mw += 4; return;
    case 0x1E20: p4(c, a, v); iw_load(c); return; case 0x1AF0: p4(c, a, v); if (W->fam < 22 && W->fam > 7 && v == 0xFFFFFFFF && !W->alive) iw_wake(c); return;
    case 0x1BC8: case 0x1C80: p4(c, a, v); if (v & 7) BAD("gives back %u buffers", v); if (W->alive) { W->rwr = v & (W->rn - 1); if (W->hello) iw_hello(c); room(c); } return;
    case 0x460: iw_bell(c, v); return;
    } keep(c, a, v, n);
}
static bool iw_rx(C *c, const uint8_t *b, uint32_t len) { if (W->alive && W->air.st == 2 && iw_room(c) < 140) return false; if (W->alive) air_wire(c, b, len); return true; }
static void iw_reset(C *c) {
    static const struct { const char *n; int fam; const char *f; u32 rev, rf; } k[] = { { "7260", 7, "7260-17", 0x144, 0 }, { "7265d", 7, "7265D-29", 0x210, 0 }, { "3168", 7, "3168-29", 0x220, 0 }, { "8260", 8, "8000C-36", 0x201, 0 }, { "8265", 8, "8265-36", 0x230, 0 }, { "9260", 9, "9260-th-b0-jf-b0-46", 0x321, 0x105 << 12 }, { "9560", 9, "9000-pu-b0-jf-b0-46", 0x311, 0x105 << 12 },
        { "ax200", 22, "cc-a0-77", 0x340, 0x10A << 12 }, { "ax201", 22, "QuZ-a0-hr-b0-77", 0x354, 0x10A << 12 }, { "ax201c", 22, "Qu-c0-hr-b0-77", 0x332, 0x10A << 12 }, { "ax211", 210, "so-a0-gf-a0-89", 0x370, 0x10D << 12 }, { "ax201so", 210, "so-a0-hr-b0-89", 0x370, 0x10C << 12 } };
    if (!c->w) { c->w = g_malloc0(sizeof(Iw)); W->pr = g_hash_table_new(NULL, NULL); W->sr = g_hash_table_new(NULL, NULL); W->t = timer_new_ms(QEMU_CLOCK_VIRTUAL, iw_tick, c); W->air.say = iw_air; W->air.tuned = iw_tuned; }
    for (int i = 0; i < ARRAY_SIZE(k); i++) if (!strcmp(k[i].n, c->chip)) { W->fam = k[i].fam; W->file = k[i].f; W->rev = k[i].rev; W->rf = k[i].rf; g_autofree char *p = g_strdup_printf("%s/iwlwifi-%s.ucode", getenv("PRETEND_FW") ? getenv("PRETEND_FW") : ".", k[i].f); gsize n; if (!g_file_get_contents(p, (char **)&W->fw, &n, NULL)) { fprintf(stderr, "pretend: no %s\n", p); exit(1); } W->fwn = n; W->flags = iw_word(c, 18, -1); }
    memset(c->r, 0, 0x2000); iw_down(c);
}
#define INTEL { "7260", 0x8086, 0x08B1, 0x73, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "7265d", 0x8086, 0x095A, 0x59, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "3168", 0x8086, 0x24FB, 0x10, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "8260", 0x8086, 0x24F3, 0x3A, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, \
    { "8265", 0x8086, 0x24FD, 0x78, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "9260", 0x8086, 0x2526, 0x29, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "9560", 0x8086, 0xA370, 0x10, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "ax200", 0x8086, 0x2723, 0x1A, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, \
    { "ax201", 0x8086, 0x02F0, 0, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "ax201c", 0x8086, 0xA0F0, 0x20, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "ax211", 0x8086, 0x51F0, 1, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }, { "ax201so", 0x8086, 0x7A70, 0x11, 0, iw_reset, iw_rd, iw_wr, iw_rx, iw_irq }
