// A few access points made of nothing, so Wi-Fi can be tried where there is none. Only in a kernel built with TH_SIM=1, never in a real one.
// Behind them is the machine's own network card, so everything past the "air" is real. They shuffle, repeat and lose packets on purpose.
#define netif boltnif
#include "netif.h"
#undef netif
#include "../kernel/net.h"
#include "../kernel/wl.h"
#include "wpa.h"
#define LE(p) ((u32)((p)[0] | (p)[1] << 8))
static struct ap { const char *ssid, *pass; u8 ch, mid, sec, ht; int dbm; } aps[] = { { "ThunderTest", "hunter2 hunter2", 36, 42, 1, 2, -52 }, { "ThunderTest", "hunter2 hunter2", 6, 6, 1, 1, -40 }, { "Cafe \xE2\x98\x95 Free", "", 11, 11, 0, 1, -60 }, { "Dads Old Router", "x", 1, 1, 2, 0, -70 }, { "Office", "x", 44, 46, 4, 2, -66 }, { "Neighbour 6E", "x", 149, 155, 3, 2, -75 }, { "ThunderTest", "", 3, 3, 0, 1, -30 } };
static struct boltnif *real; static int ch, mid, brk, st, tx4, loud = 1; static u64 mute, lastb, born, keyed; static u8 buf[6][2300], ptk[48], an[32], gt[16], gix = 1, rep; static struct ap *on; static u16 sn, ssn; static u64 pn, gpn; static int ba, sent, got, agg, dup, shuf, lost, badmic, nr, amsdu; static u64 rpn;
static struct qq { struct qq *next; u32 n; int how; u8 b[]; } *inq, *outq, *airq; static int nair;
static void add(struct qq **q, const u8 *b, u32 n, int how) { struct qq *x = kmalloc(sizeof *x + n + 8); x->next = 0; x->n = n; x->how = how; memcpy(x->b, b, n); while (*q) q = &(*q)->next; *q = x; net_kick(); }
static void bid(struct ap *a, u8 *m) { m[0] = 2; m[1] = 0x77; m[2] = 0x57; m[3] = 0; m[4] = a->ch; m[5] = (u8)(a - aps); }
static u8 *hdr(struct ap *a, u8 *f, int k, const u8 *to) { memset(f, 0, 24); f[0] = (u8)k; memcpy(f + 4, to, 6); bid(a, f + 10); bid(a, f + 16); return f + 24; }
static const u8 ff[6] = { 255, 255, 255, 255, 255, 255 };
static void beacon(struct ap *a, int k, const u8 *to) {
    u8 f[400], *p = hdr(a, f, k, to); memset(p, 0, 12); p[8] = 100; p[10] = 1 | (a->sec ? 16 : 0); p[11] = 4; p += 12; *p++ = 0; *p++ = (u8)strlen(a->ssid); memcpy(p, a->ssid, strlen(a->ssid)); p += strlen(a->ssid);
    int five = a->ch > 14; memcpy(p, five ? "\x01\x08\x8c\x12\x98\x24\xb0\x48\x60\x6c" : "\x01\x08\x82\x84\x8b\x96\x0c\x12\x18\x24", 10); p += 10; if (!five) { memcpy(p, "\x03\x01", 2); p[2] = a->ch; p += 3; memcpy(p, "\x32\x04\x30\x48\x60\x6c", 6); p += 6; }
    if (a->sec == 1) { memcpy(p, "\x30\x14\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x02\x00\x00\x0f\xac\x02\x00\x0f\xac\x08\x80\x00", 26); p[1] = 24; p += 26; } if (a->sec == 3 || a->sec == 4) { memcpy(p, "\x30\x14\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x08\xc0\x00", 22); if (a->sec == 4) p[19] = 1, p[20] = 0; p += 22; }
    if (a->ht) { *p++ = 45; *p++ = 26; memset(p, 0, 26); p[0] = 0x6E; p[2] = 0x17; p[3] = 0xFF; p += 26; *p++ = 61; *p++ = 22; memset(p, 0, 22); p[0] = a->ch; if (five) p[1] = 5; p += 22; }
    if (a->ht == 2) { *p++ = 191; *p++ = 12; memset(p, 0, 12); p[0] = 0x20; p[4] = 0xFA; p[5] = 0xFF; p[8] = 0xFA; p[9] = 0xFF; p += 12; *p++ = 192; *p++ = 5; p[0] = 1; p[1] = a->mid; p[2] = 0; p[3] = 0xFA; p[4] = 0xFF; p += 5; }
    if (a->ht) { memcpy(p, "\xdd\x18\x00\x50\xf2\x02\x01\x01\x80\x00\x03\xa4\x00\x00\x27\xa4\x00\x00\x42\x43\x5e\x00\x62\x32\x2f\x00", 26); p += 26; }
    wl_rx(f, (u32)(p - f), a->dbm, 0);
}
static u32 seal2(u8 *f, u32 n, const u8 *k, u64 num, int ix) {      // 26 or 24 bytes of header, then what's inside. The other implementation of CCMP, on purpose
    static u8 o[2600]; u32 h = f[0] & 0x80 ? 26 : 24; memcpy(o, f, h); o[1] |= 0x40; u8 *c = o + h; c[0] = (u8)num; c[1] = (u8)(num >> 8); c[2] = 0; c[3] = (u8)(0x20 | ix << 6); for (int i = 0; i < 4; i++) c[4 + i] = (u8)(num >> (16 + 8 * i));
    u8 aad[24], no[13]; aad[0] = o[0] & 0x8F; aad[1] = (o[1] & 0xC7); memcpy(aad + 2, o + 4, 18); aad[20] = o[22] & 15; aad[21] = 0; if (h == 26) { aad[22] = o[24] & 15; aad[23] = 0; } no[0] = h == 26 ? o[24] & 15 : 0; memcpy(no + 1, o + 10, 6); for (int i = 0; i < 6; i++) no[7 + i] = (u8)(num >> (40 - 8 * i));
    aes_ccm_encrypt(k, no, aad, h == 26 ? 24 : 22, f + h, n - h, c + 8, c + 8 + n - h); n += 16; memcpy(f, o, n); return n;
}
static int open2(u8 *f, u32 *n, const u8 *k) {
    static u8 o[2600]; u32 h = f[0] & 0x80 ? 26 : 24; u8 *c = f + h; if (*n < h + 16) return 0; u64 num = c[0] | c[1] << 8 | (u64)LE(c + 4) << 16 | (u64)LE(c + 6) << 32; if (num <= rpn) return 0; rpn = num; u8 aad[24], no[13]; aad[0] = f[0] & 0x8F; aad[1] = f[1] & 0xC7; memcpy(aad + 2, f + 4, 18); aad[20] = f[22] & 15; aad[21] = 0; if (h == 26) { aad[22] = f[24] & 15; aad[23] = 0; }
    no[0] = h == 26 ? f[24] & 15 : 0; memcpy(no + 1, f + 10, 6); for (int i = 0; i < 6; i++) no[7 + i] = (u8)(num >> (40 - 8 * i)); if (aes_ccm_decrypt(k, no, aad, h == 26 ? 24 : 22, c + 8, *n - h - 16, f + *n - 8, o)) return 0; memcpy(c, o, *n - h - 16); *n -= 16; return 1;
}
static void eapol(int info, const u8 *nonce, const u8 *kd, u32 dn) {
    u8 f[400], *p = hdr(on, f, 8, real->mac); f[1] = 2; memcpy(p, "\xAA\xAA\x03\x00\x00\x00\x88\x8E", 8); u8 *k = p + 8; memset(k, 0, 99); k[0] = 2; k[1] = 3; k[4] = 2; p16(k + 5, (u16)info); p16(k + 7, 16); k[16] = ++rep; if (nonce) memcpy(k + 17, nonce, 32); k[65] = (u8)gpn; k[66] = (u8)(gpn >> 8);
    if (dn) { u8 t[128]; memcpy(t, kd, dn); if (dn & 7) { t[dn++] = 0xDD; while (dn & 7) t[dn++] = 0; } aes_key_wrap(ptk + 16, t, dn, k + 99); dn += 8; } p16(k + 97, (u16)dn); p16(k + 2, (u16)(95 + dn)); if (info & KI_MIC) { u8 m[16]; wpa_eapol_mic(ptk, 2, k, 99 + dn, m); memcpy(k + 81, m, 16); }
    u32 n = (u32)(k + 99 + dn - f); if (st >= 4) n = seal2(f, n, ptk + 32, ++pn, 0); wl_rx(f, n, on->dbm, 4);
}
static u32 kde(u8 *d) { memcpy(d, "\xDD\x16\x00\x0F\xAC\x01", 6); d[6] = gix; d[7] = 0; memcpy(d + 8, gt, 16); return 24; }
static void act(const void *d, u32 n) { u8 f[64], *p = hdr(on, f, 0xD0, real->mac); memcpy(p, d, n); wl_rx(f, 24 + n, on->dbm, 4); }
static void hear(u8 *f, u32 n, int how) {      // the station said something
    struct ap *a = 0; u8 m[6]; for (u32 i = 0; i < ARRLEN(aps); i++) if (aps[i].ch == ch || aps[i].mid == ch) { bid(&aps[i], m); if (!memcmp(m, f + 4, 6)) a = &aps[i]; if (f[0] == 0x40) { u8 *me = f + 10; beacon(&aps[i], 0x50, me); } } if (f[0] == 0x40 || !a || (mute && now_ns() < mute)) return;
    u8 r[64], *p;
    if (f[0] == 0xB0) { on = 0; st = 0; p = hdr(a, r, 0xB0, real->mac); memset(p, 0, 6); p[2] = 2; wl_rx(r, 30, a->dbm, 4); on = a; return; } if (a != on) return;
    if (f[0] == 0) { int ok = 0, w = 0, h = 0, v = 0; for (u32 i = 28; i + 2 <= n; i += 2u + f[i + 1]) { if (f[i] == 0) ok = f[i + 1] == strlen(a->ssid); if (f[i] == 48) w = 1; if (f[i] == 45) h = 1; if (f[i] == 191) v = 1; } if (w != (a->sec == 1)) ok = 0; if (loud) kprintf("[sim] %s ch %d: asks to join, ht %d vht %d, middle %d\n", a->ssid, a->ch, h, v, ch);
        p = hdr(a, r, 0x10, real->mac); memset(p, 0, 6); p[2] = ok ? 0 : 1; p[4] = 5; p[5] = 0xC0; wl_rx(r, 30, a->dbm, 4); if (!ok) return; ba = tx4 = 0; pn = gpn = rpn = 0; sn = 0; rep = 0; born = now_ns(); st = a->sec ? 1 : 4; if (a->sec) { krand_bytes(an, 32); krand_bytes(gt, 16); keyed = born; eapol(2 | KI_PAIRWISE | KI_ACK, an, 0, 0); } return; }
    if (f[0] == 0xC0) { on = 0; st = 0; return; } if (f[0] == 0xD0) { if (f[24] == 3 && f[25] == 1 && !LE(f + 27)) { ba = 1; ssn = sn; } else if (f[24] == 3 && !f[25]) { u8 d[9] = { 3, 1, f[26], 0, 0, f[27], f[28], 0, 0 }; act(d, 9); } return; }
    if ((f[0] & 0x0C) != 8 || f[0] & 0x40) return; if (f[1] & 0x40) { if (!open2(f, &n, ptk + 32)) { badmic++; return; } } else if (st >= 4 && on->sec) { badmic++; return; }
    if (how & WF_AGG) agg++; u32 h = f[0] & 0x80 ? 26 : 24; u8 *e = f + h; if (e[6] == 0x88 && e[7] == 0x8E) {
        u8 *k = e + 8; int i = g16(k + 5); u32 kn = 99u + g16(k + 97); if (i & KI_PAIRWISE && !(i & KI_SECURE) && st == 1) { u8 pmk[32]; wpa_pmk(on->pass, on->ssid, pmk); u8 b[6]; bid(on, b); wpa_ptk(pmk, b, real->mac, an, k + 17, ptk); if (!wpa_eapol_mic_ok(ptk, 2, k, kn)) { if (loud) kprintf("[sim] wrong password\n"); if (tx4++ > 2) { p = hdr(on, r, 0xC0, real->mac); p[0] = 15; p[1] = 0; wl_rx(r, 26, on->dbm, 4); on = 0; st = 0; } else eapol(2 | KI_PAIRWISE | KI_ACK, an, 0, 0); return; }
            u8 d[64]; memcpy(d, "\x30\x18\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04\x02\x00\x00\x0f\xac\x02\x00\x0f\xac\x08\x80\x00", 26); u32 dn = 26 + kde(d + 26); st = 2; eapol(2 | KI_PAIRWISE | KI_ACK | KI_MIC | KI_SECURE | KI_INSTALL | KI_ENCRYPTED, an, d, dn); return; }
        if (st == 2 && wpa_eapol_mic_ok(ptk, 2, k, kn)) { st = 4; if (loud) kprintf("[sim] handshake done\n"); } return; }
    if (st < 4) return; u8 *t = e - 6, da[12]; memcpy(da, f + 16, 6); memcpy(da + 6, f + 10, 6); memcpy(t, da, 12); got++; netif_send(real, t, (u16)(n - h + 6));
}
static int hook(struct boltnif *b, const u8 *e, u16 n) { (void)b; if (st < 4 || n < 14 || nr > 300) return 1; nr++; add(&outq, e, n, 0); return 1; }
static void say(const u8 *e, u32 n) {      // something from the wire, for the station
    static u8 f[2600]; int g = e[0] & 1, q = on->ht && !g; hdr(on, f, q ? 0x88 : 8, e); f[1] = 2; memcpy(f + 16, e + 6, 6); f[22] = (u8)(sn << 4); f[23] = (u8)(sn >> 4); sn = (sn + 1) & 4095; u32 h = q ? 26 : 24; f[24] = f[25] = 0; u8 *p = f + h;
    if (q && n < 300 && sn % 3 == 0) { amsdu++; f[24] = 0x80; memcpy(p, e, 12); p16(p + 12, (u16)(n - 14 + 8)); memcpy(p + 14, "\xAA\xAA\x03\x00\x00\x00", 6); memcpy(p + 20, e + 12, n - 12); u32 k = 14 + 6 + n - 12; while (k & 3) p[k++] = 0; memcpy(p + k, e, 6); memset(p + k + 6, 2, 6); p16(p + k + 12, 20); memcpy(p + k + 14, "\xAA\xAA\x03\x00\x00\x00\x12\x34", 8); n = h + k + 34; }
    else { memcpy(p, "\xAA\xAA\x03\x00\x00\x00", 6); memcpy(p + 6, e + 12, n - 12); n = h + n - 6; }
    if (on->sec) n = seal2(f, n, g ? gt : ptk + 32, g ? ++gpn : ++pn, g ? gix : 0); sent++; add(&airq, f, n, 0); nair++;
}
static void poll(void) {
    u64 t = now_ns(); if (brk) return; if (t - lastb > 100000000 && !(mute && t < mute)) { lastb = t; for (u32 i = 0; i < ARRLEN(aps); i++) if (aps[i].ch == ch || (aps[i].mid == ch && &aps[i] == on)) beacon(&aps[i], 0x80, ff); }
    for (struct qq *x; (x = inq);) { inq = x->next; hear(x->b, x->n, x->how); kfree(x); }
    if (!on || (ch != on->ch && ch != on->mid) || st < 4) return;
    for (struct qq *x; (x = outq);) { outq = x->next; nr--; say(x->b, x->n); kfree(x); }
    if (on->ht && !ba && sent > 5) { ba = 2; u8 d[9] = { 3, 0, 7, 2, 0x10, 0, 0, (u8)(sn << 4), (u8)(sn >> 4) }; act(d, 9); }
    if (on->sec && t - keyed > 20000000000ull) { keyed = t; gix ^= 3; krand_bytes(gt, 16); gpn = 0; u8 d[32]; u32 n = kde(d); eapol(2 | KI_ACK | KI_MIC | KI_SECURE | KI_ENCRYPTED, 0, d, n); }
    while (airq) {      // out of order in little heaps, some twice, a few never
        struct qq *h[8]; int n = 0; while (airq && n < (ba == 1 ? 8 : 1)) { h[n++] = airq; airq = airq->next; } if (n > 1) shuf++; for (int i = n - 1; i > 0; i--) { int j = (int)(krand() % (u32)(i + 1)); struct qq *y = h[i]; h[i] = h[j]; h[j] = y; }
        for (int i = 0; i < n; i++) { u8 *f = h[i]->b; if (krand() % 400 == 0) lost++; else { static u8 two[2600]; int d = krand() % 50 == 0; if (d) memcpy(two, f, h[i]->n); wl_rx(f, h[i]->n, on->dbm, 11); if (d && !(two[4] & 1)) { dup++; two[1] |= 8; wl_rx(two, h[i]->n, on->dbm, 11); } } kfree(h[i]); }
    }
}
static u8 *slot(int q) { return buf[q]; }
static void send(int q, u32 n, int tid, int how) { (void)tid; u8 *f = buf[q]; if (!memcmp(f + 10, real->mac, 6)) add(&inq, f, n, how); else kprintf("[sim] a frame from nobody\n"); }
static int start(void) { u64 e = now_ns() + 300000000; while (now_ns() < e) sleep_on(0, e); brk = 0; return 0; }
static void stop(void) { on = 0; st = 0; }
static int chan(int c, int w, int s, int k) { (void)w; (void)s; (void)k; ch = c; return 0; } static int tune(void) { return 0; } static void none(int v) { (void)v; } static void np(const struct wlpeer *p) { (void)p; } static int rate(void) { return 53; }
static int tell(char *b, int n) { return snprintf(b, (u64)n, "sim_sent=%d\nsim_got=%d\nsim_agg=%d\nsim_dup=%d\nsim_shuffled=%d\nsim_lost=%d\nsim_amsdu=%d\nsim_badmic=%d\nsim_ba=%d\n", sent, got, agg, dup, shuf, lost, amsdu, badmic, ba); }
static struct wl sim = { .chip = "Pretend Wi-Fi", .wide = 2, .start = start, .stop = stop, .chan = chan, .tune = tune, .scan = none, .aim = np, .join = np, .tick = none, .slot = slot, .send = send, .poll = poll, .tell = tell, .rate = rate };
static long c_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[40] = { 0 }; u64 n = MIN(u->left, 39ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; u8 r[32], *p;
    if (!strncmp(b, "kick", 4) && on) { p = hdr(on, r, 0xC0, real->mac); p[0] = 6; p[1] = 0; wl_rx(r, 26, on->dbm, 4); on = 0; st = 0; } else if (!strncmp(b, "mute", 4)) mute = now_ns() + (u64)atoi(b + 5) * 1000000000; else if (!strncmp(b, "break", 5)) { brk = 1; sim.bad = 1; } return (long)n;
}
struct wl *wlsim_find(void) {
    for (struct boltnif *b = netif_list(); b && !real; b = b->next) if (b->name[0] != 'w') real = b; if (!real) return 0; real->rx_hook = hook; memcpy(sim.mac, real->mac, 6); for (int i = 1; i < NIFS; i++) if (g_nif[i].on && g_nif[i].b == real) nif_del(&g_nif[i]);
    static const struct fops c = { .write = c_wr }; sys_add("/sys/kernel/thunder/wlsim", ""); struct dentry *k = path_walk(g_root, "sys/kernel/thunder/wlsim", 0, 0); if (!IS_ERR(k)) { k->i->fop = &c; d_put(k); } kprintf("[sim] pretending there is Wi-Fi\n"); return &sim;
}
