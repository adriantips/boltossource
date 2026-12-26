// Two open access points in thin air, for the pretend Wi-Fi cards. Whatever they let through comes out at the emulator's own network.
typedef struct Air { void (*say)(C *c, uint8_t *f, int n); int on, st, sn, qn, last[9], got, sent, ba, asked, aid; int (*tuned)(C *c); uint8_t sta[6]; int64_t t0; } Air;
static const struct { const char *ssid; int ch, mid, wide; } aps[2] = { { "Pretend 5", 36, 42, 2 }, { "Pretend 2", 6, 6, 0 } };
#define AIR(c) (*(Air *)(c)->w)
static int64_t us(void) { return qemu_clock_get_us(QEMU_CLOCK_VIRTUAL); }
static void ap_id(int i, uint8_t *m) { memcpy(m, "\x02\x50\x52\x45\x54\x00", 6); m[5] = i; }
static uint8_t *air_hdr(int i, uint8_t *f, int k, const uint8_t *to) { memset(f, 0, 24); f[0] = k; memcpy(f + 4, to, 6); ap_id(i, f + 10); ap_id(i, f + 16); return f + 24; }
static void air_seq(C *c, uint8_t *f) { Air *a = &AIR(c); f[22] = a->sn << 4; f[23] = a->sn >> 4; a->sn = (a->sn + 1) & 4095; }
static void air_beacon(C *c, int i, int k, const uint8_t *to) {
    uint8_t f[400], *p = air_hdr(i, f, k, to); int five = aps[i].ch > 14, n = strlen(aps[i].ssid); air_seq(c, f); stq_le_p(p, us()); stw_le_p(p + 8, 100); stw_le_p(p + 10, 0x401); p += 12; *p++ = 0; *p++ = n; memcpy(p, aps[i].ssid, n); p += n;
    memcpy(p, five ? "\x01\x08\x8c\x12\x98\x24\xb0\x48\x60\x6c" : "\x01\x08\x82\x84\x8b\x96\x0c\x12\x18\x24", 10); p += 10; if (!five) { memcpy(p, "\x03\x01\x06\x32\x04\x30\x48\x60\x6c", 9); p += 9; } if (k == 0x80) { memcpy(p, "\x05\x04\x01\x02\x00\x00", 6); p += 6; }
    *p++ = 45; *p++ = 26; memset(p, 0, 26); p[0] = 0x6E; p[2] = 0x17; p[3] = p[4] = 0xFF; p += 26; *p++ = 61; *p++ = 22; memset(p, 0, 22); p[0] = aps[i].ch; if (five) p[1] = 5; p += 22;
    if (five) { *p++ = 191; *p++ = 12; memset(p, 0, 12); p[0] = 0x20; p[4] = 0xFA; p[5] = 0xFF; p[8] = 0xFA; p[9] = 0xFF; p += 12; memcpy(p, "\xC0\x05\x01\x2A\x00\xFA\xFF", 7); p += 7; }
    memcpy(p, "\xdd\x18\x00\x50\xf2\x02\x01\x01\x80\x00\x03\xa4\x00\x00\x27\xa4\x00\x00\x42\x43\x5e\x00\x62\x32\x2f\x00", 26); p += 26; AIR(c).say(c, f, p - f);
}
static const uint8_t all_[6] = { 255, 255, 255, 255, 255, 255 };
static int air_hear(C *c, uint8_t *f, int n) {      // the card sent this. 1: somebody answered it
    Air *a = &AIR(c); uint8_t m[6], r[64], *p; int ch = a->tuned(c), i = ch == aps[0].ch ? 0 : ch == aps[1].ch ? 1 : -1, k = f[0]; if (n < 24) { BAD("sending %d bytes", n); return 0; } if (memcmp(f + 10, c->conf.macaddr.a, 6)) BAD("sending in somebody else's name"); if (i < 0) return 0; ap_id(i, m);
    if (k == 0x40) { air_beacon(c, i, 0x50, f + 10); return 0; } if (memcmp(m, f + 4, 6)) return 0;
    if (k == 0xB0) { a->on = i; a->st = 1; a->qn = a->got = a->sent = a->ba = a->asked = 0; memset(a->last, 255, sizeof a->last); memcpy(a->sta, f + 10, 6); p = air_hdr(i, r, 0xB0, a->sta); memset(p, 0, 6); p[2] = 2; air_seq(c, r); a->say(c, r, 30); return 1; } if (!a->st || a->on != i) return 1;
    if (k == 0) { int ok = 0, ht = 0; for (int j = 28; j + 2 <= n; j += 2 + f[j + 1]) { if (j + 2 + f[j + 1] > n) BAD("a request with frayed edges"); if (f[j] == 0) ok = f[j + 1] == strlen(aps[i].ssid) && !memcmp(f + j + 2, aps[i].ssid, f[j + 1]); if (f[j] == 45) ht = 1; } if (!ht) BAD("asks for a slow connection"); p = air_hdr(i, r, 0x10, a->sta); memset(p, 0, 6); p[2] = !ok; p[4] = a->aid = 5; p[5] = 0xC0; air_seq(c, r); a->say(c, r, 30); if (ok) a->st = 2; return 1; }
    if (k == 0xC0 || k == 0xA0) { a->st = 0; return 1; }
    if (k == 0xD0) { if (f[24] == 3 && f[25] == 1) { if (lduw_le_p(f + 27)) BAD("doesn't want bundles, %u", lduw_le_p(f + 27)); else a->ba = 1; } if (f[24] == 3 && !f[25]) { p = air_hdr(i, r, 0xD0, a->sta); p[0] = 3; p[1] = 1; p[2] = f[26]; p[3] = p[4] = 0; p[5] = f[27]; p[6] = f[28]; p[7] = p[8] = 0; air_seq(c, r); a->say(c, r, 33); } return 1; }
    if ((k & 0x0C) != 8) { BAD("sending a frame of kind %02x", k); return 0; } if (k & 0x40) return 1; if (a->st != 2) { BAD("sending data before being let in"); return 1; } if ((f[1] & 3) != 1) BAD("data in the wrong direction");
    int h = k & 0x80 ? 26 : 24, t = k & 0x80 ? f[24] & 7 : 8, sq = lduw_le_p(f + 22) >> 4; if (sq == a->last[t]) return 1; a->last[t] = sq; if (n < h + 8 || memcmp(f + h, "\xAA\xAA\x03\0\0\0", 6)) { BAD("what's in this frame?"); return 1; }
    uint8_t e[1600]; memcpy(e, f + 16, 6); memcpy(e + 6, f + 10, 6); int l = n - h - 6 + 12; memcpy(e + 12, f + h + 6, l - 12); a->got++; memset(e + l, 0, 60); qemu_send_packet(qemu_get_queue(c->nic), e, MAX(l, 60)); return 1;
}
static void air_wire(C *c, const uint8_t *e, int n) {      // and this wants to go to the card
    Air *a = &AIR(c); uint8_t f[1700]; if (a->st != 2 || a->tuned(c) != aps[a->on].ch) return; if (memcmp(e, a->sta, 6) && !(e[0] & 1)) return;
    if (a->got > 20 && !a->asked) { a->asked = 1; uint8_t r[40], *p = air_hdr(a->on, r, 0xD0, a->sta); air_seq(c, r); memcpy(p, "\x03\x00\x07\x02\x10\x00\x00", 7); stw_le_p(p + 7, a->qn << 4); a->say(c, r, 33); }
    int q = !(e[0] & 1), h = q ? 26 : 24; air_hdr(a->on, f, q ? 0x88 : 8, e); f[1] = 2; memcpy(f + 16, e + 6, 6); if (q) { f[22] = a->qn << 4; f[23] = a->qn >> 4; a->qn = (a->qn + 1) & 4095; } else air_seq(c, f); f[24] = f[25] = 0; memcpy(f + h, "\xAA\xAA\x03\0\0\0", 6); memcpy(f + h + 6, e + 12, n - 12); a->sent++; a->say(c, f, h + 6 + n - 12);
}
