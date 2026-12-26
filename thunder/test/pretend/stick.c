// A pretend Wi-Fi stick with Realtek's RTL8821C. It wants to be woken up in the right order, compares the firmware it's given with the real file
// (PRETEND_RTW), adds up every note in front of a frame, and knows which queue belongs to which door. It gets full like a real one, too.
// -device stick-pretend,chip=8821cu,netdev=net    8811cu: two doors. 8821cu: three, and Bluetooth. 8821cu4: four. 8811cd: pretends to be a CD first
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/usb/usb.h"
#include "hw/usb/desc.h"
#include "hw/core/qdev-properties.h"
#include "net/net.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qom/object.h"
#define TYPE_STICK "stick-pretend"
OBJECT_DECLARE_SIMPLE_TYPE(C, STICK)
struct C {
    USBDevice dev; NICState *nic; NICConf conf; char *chip; void *w; int kind, doors, first, cd, up, moan, on, fw, nudge, want, ra, full, strict; uint8_t r[65536], eb[1024], page[4400], out[4][65536], in[65536]; uint32_t rf[256], lte[256], outn[4], got[3]; uint8_t *file; gsize fl;
    struct { int n, rate, c2h; uint8_t b[2400]; } q[128]; int qh, qn; USBEndpoint *ei, *eo[4]; QEMUTimer *t, *cdt; int64_t beat; int csw, dir; uint8_t cs[13], cdb[16]; uint32_t more;
};
#define BAD(...) do { if (c->moan++ < 20) { fprintf(stderr, "pretend %s: ", c->chip); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
#include "air.h"
typedef struct Rs { Air air; } Rs;
static const uint8_t outs[4] = { 5, 6, 8, 9 };
static uint32_t g4(C *c, uint32_t a) { return ldl_le_p(c->r + a); }
static uint32_t g2(C *c, uint32_t a) { return lduw_le_p(c->r + a); }
static void p4(C *c, uint32_t a, uint32_t v) { stl_le_p(c->r + a, v); }

static int s_tuned(C *c) {
    static const int to[5] = { 0, 2, -2, 6, -6 }; uint32_t v = c->rf[0x18]; int ch = v & 0xFF, w = (v >> 10 & 3) == 3 ? 0 : (v >> 10 & 3) == 2 ? 1 : (v >> 10 & 3) == 1 ? 2 : 3, five = v >> 16 & 1, side = c->r[0x483] & 15; if (!ch) return 0; if (!c->strict) goto out;      // somebody may be halfway through turning the knobs
    if (five != (ch > 14) || five != (int)(v >> 8 & 1)) BAD("channel %d in the wrong band", ch); if (w == 3 || (g4(c, 0x8AC) & 3) != (uint32_t)w) BAD("half of it thinks it's a different width (%x, %x)", v, g4(c, 0x8AC)); if (five != c->r[0x454] >> 7) BAD("told it %d GHz on channel %d", c->r[0x454] >> 7 ? 5 : 2, ch); 
out: if (side > 4) side = 0; return w ? ch + to[side] : ch;
}
static int ears(C *c) { return c->on && c->fw && c->r[0x100] == 0xFF && g4(c, 0x610) && (g4(c, 0x608) & 0xE) && (c->r[2] & 3) == 3; }
static void queue(C *c, const uint8_t *f, int n, int rate, int c2h) { if (c->qn == 128) { c->full++; return; } int i = (c->qh + c->qn++) & 127; memcpy(c->q[i].b, f, n); c->q[i].n = n; c->q[i].rate = rate; c->q[i].c2h = c2h; usb_wakeup(c->ei, 0); }
static void s_say(C *c, uint8_t *f, int n) {
    uint32_t cr = g4(c, 0x608); if (!ears(c)) return; if (!(f[4] & 1) && memcmp(f + 4, c->r + 0x610, 6)) return; if (f[0] == 0x80 && cr >> 7 & 1 && memcmp(f + 16, c->r + 0x618, 6)) return; uint8_t b[2400]; memcpy(b, f, n); memset(b + n, 0xCC, 4); queue(c, b, n + 4, (f[0] & 0x0C) == 8 ? 0x2C + 9 : 4, 0);
}
// what the factory burned in, squeezed the way they do it
static void burn(C *c) {
    uint8_t m[512]; memset(m, 0xFF, 512); for (int i = 0x10; i < 0x3A; i++) m[i] = i < 0x1B || (i >= 0x22 && i < 0x30) ? 0x28 + (i & 3) : 0; m[0xB8] = 0x22; m[0xB9] = 0x20; m[0xC1] = c->kind == 0 || c->kind == 3 ? 0 : 0x20; m[0xC3] = 1; m[0xC6] = m[0xC7] = 0; m[0xCA] = 2; memcpy(m + 0x107, c->conf.macaddr.a, 6); memcpy(m + 0x100, "\xDA\x0B\x11\xC8", 4);
    memset(c->eb, 0xFF, sizeof c->eb); int o = 0; for (int b = 0; b < 64; b++) { int en = 0; for (int k = 0; k < 4; k++) if (m[b * 8 + k * 2] == 0xFF && m[b * 8 + k * 2 + 1] == 0xFF) en |= 1 << k; if (en == 15) continue; if (b < 15) c->eb[o++] = b << 4 | en; else { c->eb[o++] = (b & 7) << 5 | 15; c->eb[o++] = (b >> 3) << 4 | en; } for (int k = 0; k < 4; k++) if (!(en >> k & 1)) { c->eb[o++] = m[b * 8 + k * 2]; c->eb[o++] = m[b * 8 + k * 2 + 1]; } }
}
static void off(C *c) { c->on = c->fw = c->ra = 0; c->qn = 0; memset(c->r + 0x100, 0, 0xF00); memset(c->r + 0x1100, 0, 0xED00); memset(c->rf, 0, sizeof c->rf); memset(c->got, 0, sizeof c->got); AIR(c).st = 0; c->r[0xF5] |= 1; c->r[0xFE11] = 1; p4(c, 0x80, 0); }
static void boot(C *c) {
    if (c->fw || !(c->r[3] & 4) || !(c->r[0x1D] & 1) || !(g2(c, 0x80) & 0x4000)) return; uint32_t want = 0, got = c->got[0] + c->got[1] + c->got[2]; if (c->file) want = ldl_le_p(c->file + 36) + ldl_le_p(c->file + 48) + ldl_le_p(c->file + 52) + 24; if (!c->file || got != want) { BAD("a firmware of %u bytes, should be %u", got, want); return; }
    if (g2(c, 0x80) & 1) BAD("still in download mode"); c->fw = 1; stw_le_p(c->r + 0x80, 0xC078); if (c->r[0x1A0] == 0xFD) c->r[0x1A0] = 0x19;
}
static void copy(C *c, uint32_t v) {      // from the page into its own memory
    uint32_t from = g4(c, 0x1200), to = g4(c, 0x1204), n = v & 0x3FFFF; int at = -1, k; if (from != 0x18780030 || n > 4096) BAD("copying %u bytes from %x", n, from); if (!c->file) return;
    uint32_t pos = 64; static const int ln[3] = { 36, 48, 52 }, ad[3] = { 32, 60, 56 }; for (k = 0; k < 3; k++) { uint32_t a = ldl_le_p(c->file + ad[k]) & 0x7FFFFFFF, l = ldl_le_p(c->file + ln[k]) + 8; if (to >= a && to + n <= a + l) { at = pos + to - a; break; } pos += l; }
    if (at < 0 || memcmp(c->page + 48, c->file + at, n)) { BAD("that isn't the firmware, at %x", to); v |= 1u << 27; } else c->got[k] += n; if (!(v >> 24 & 1) != (to == (ldl_le_p(c->file + ad[k % 3]) & 0x7FFFFFFF))) BAD("lost count of the checksum at %x", to); p4(c, 0x1208, v & 0x7FFFFFFF);
}
static void told(C *c, uint32_t a, uint32_t b) {      // a short note to the firmware
    if (!c->fw) { BAD("telling the firmware %08x, but there isn't one", a); return; } if ((a & 0xFF) == 0x40) { uint8_t t[8] = { 0x0C, 0, 53, 0, 0, 0, 0, 0 }; if (!b) BAD("no speeds left"); c->ra = 1; queue(c, t, 8, 0, 1); }
}
static void s_wr(C *c, uint32_t a, uint32_t v, int n) {
    if (!c->on && a >= 0x100 && a >> 8 != 0x10 && a < 0xFE00) { if (a != 0x4E0) BAD("writes %x while it's off", a); return; } if (a >= 0x800 && a < 0x1000 && (c->r[2] & 3) != 3) BAD("writes %x while the radio's off", a); memcpy(c->r + a, &v, n);
    if (a == 5 && n == 1) { if (v & 1) { if (c->r[0x4A] & 1 || !(c->r[0x20] & 1) || c->r[0] & 0x20 || !(c->r[6] & 1) || !(c->r[0x10C3] & 1)) BAD("woken up in the wrong order"); if (!c->on) { off(c); c->on = 1; } c->r[5] &= ~1; } if (v & 2) { off(c); c->r[5] &= ~2; } }
    if (a <= 3 && a + n > 3) { if (!(c->r[3] & 4)) c->fw = 0; boot(c); } if ((a & ~3u) == 0x80 || (a & ~3u) == 0x1C) boot(c);
    if (a == 0x30 && n == 4 && !(v >> 31)) p4(c, 0x30, (v & ~0xFFu) | 1u << 31 | c->eb[v >> 8 & 0x3FF]);
    if (a == 0x1700 && n == 4) { if (v >> 24 == 0x80) p4(c, 0x1708, c->lte[v & 255]); else if (v >> 24 == 0xC0) c->lte[v & 255] = g4(c, 0x1704); }
    if (a == 0x204 && n == 2) c->r[0x205] &= 0x7F; if (a == 0x208 && v & 1) { if ((v >> 4 & 15) != 3 || c->r[0x20B] != 3 || !(c->r[0x20D] & 2)) BAD("doesn't know how notes are packed over USB (%x %x %x)", v, c->r[0x20B], c->r[0x20D]); int p = g2(c, 0x230) + g2(c, 0x234) + g2(c, 0x238) + g2(c, 0x23C) + g2(c, 0x240); if (p != 459 || (g2(c, 0x23C) && c->doors != 4) || (g2(c, 0x234) && c->doors == 2)) BAD("%d pages for the wrong doors", p); c->r[0x208] &= ~1; }
    if (a == 0x1208 && n == 4 && v >> 31) copy(c, v); if (a == 0xC90) { if (n != 4) BAD("half a note to the radio"); c->rf[v >> 20 & 255] = v & 0xFFFFF; }
    if (a >= 0x1D0 && a < 0x1E0 && n == 4) told(c, v, g4(c, a + 0x20));
}
static uint32_t s_rd(C *c, uint32_t a, int n) {
    uint32_t v; if (!c->on && a >= 0x100 && a >> 8 != 0x10 && a < 0xFE00) return 0xEAEAEAEA; if (a >= 0x2800 && a < 0x2C00) { int i = (a - 0x2800) / 4; v = c->rf[i]; return i == 0x42 ? (v & ~0xFC00u) | 0x1A << 10 : v; }
    if (a == 0x1700 + 3 || a == 0x1700) c->r[0x1703] |= 0x20; if (a <= 6 && a + n > 6) c->r[6] |= 2; v = a + 4 <= 65536 ? g4(c, a) : 0; if (a == 0xF0) v = (v & ~0xF000u) | 0x1000; return v;
}
static void h2c(C *c, const uint8_t *p, int n) {
    int sub = lduw_le_p(p + 2); if (!c->fw) { BAD("a letter to a firmware that isn't there"); return; } if (n != 32 || p[0] != 1 || p[1] != 0xFF) BAD("a strange letter, %02x %02x (%d)", p[0], p[1], n); if (sub == 0x0E) { c->rf[8] = 0xABCDE; p4(c, 0x1BF0, 0); } else if (sub != 0x0D && sub != 0x11) BAD("a letter about %x", sub);
}
static void sent(C *c, int door) {        // one ride: one or more frames, each with its note
    uint8_t *b = c->out[door]; uint32_t n = c->outn[door], at = 0, num = 0, say = 0, block = ~0u, same = 0; c->outn[door] = 0; if (!n) return; if (!c->on) { BAD("%u bytes while it's off", n); return; } if (c->fw && c->rf[0x18] && door == 1 && !(g4(c, 0x608) >> 28 & 1)) BAD("doesn't want to know how loud things are");
    while (at + 48 <= n) {
        uint32_t t[12]; uint16_t x = 0; for (int i = 0; i < 12; i++) t[i] = ldl_le_p(b + at + i * 4); for (int i = 0; i < 16; i++) x ^= lduw_le_p(b + at + i * 2); if (x) { BAD("a note that doesn't add up"); return; }
        int len = t[0] & 0xFFFF, o = t[0] >> 16 & 255, q = t[1] >> 8 & 31, d; uint8_t *f = b + at + 48; if (!num++) say = t[7] >> 24; else if (t[7] >> 24) BAD("two leaders in one ride"); if (at / 512 != block) block = at / 512, same = 0; if (++same > 3) BAD("%d notes in one packet", same); if (at + 48 + len > n) { BAD("a frame of %d in a ride of %u", len, n); return; }
        if (q == 16) { if (door || len > 4096) BAD("firmware through door %d, %d at a time", door, len); memcpy(c->page + 48, f, MIN(len, 4096)); if (lduw_le_p(c->r + 0x204) & 0xFFF) BAD("firmware for page %x", g2(c, 0x204) & 0xFFF); c->r[0x205] |= 0x80; if (n > (uint32_t)len + 49) BAD("more after the firmware"); return; }
        if (q == 19) { if (door) BAD("a letter through door %d", door); h2c(c, f, len); at = (at + 48 + len + 7) & ~7u; continue; }
        static const uint8_t sh[8] = { 8, 10, 10, 8, 6, 6, 4, 4 }, dr[4] = { 3, 2, 1, 0 }; if (q > 7 && q != 18) { BAD("queue %d", q); return; } d = dr[g2(c, 0x10C) >> (q == 18 ? 12 : sh[q]) & 3]; if (d != door) BAD("queue %d belongs at door %d, not %d", q, d, door);
        if (o != 48 || !(t[0] >> 26 & 1)) BAD("a note of %d", o); if (c->r[0x100] != 0xFF || !c->fw || !c->rf[0x18]) { BAD("sending before it's ready"); return; } int five = c->rf[0x18] >> 16 & 1, r = t[4] & 0x7F; if (!(f[4] & 1) != !(t[0] >> 24 & 1)) BAD("doesn't say it's for everybody");
        if (t[3] >> 8 & 1) { if (five && r < 4) BAD("speed %d on 5 GHz", r); } else if (!c->ra) BAD("the firmware was never told which speeds are fine"); if ((f[0] & 0x8C) == 0x88 && (t[9] >> 12) != lduw_le_p(f + 22) >> 4) BAD("counts frames twice, %u and %u", t[9] >> 12, lduw_le_p(f + 22) >> 4); if (q < 8 && (f[0] & 0x80) && (f[24] & 7) != q) BAD("kind %d in queue %d", f[24] & 7, q);
        c->strict = 1; air_hear(c, f, len); c->strict = 0; at = (at + 48 + len + 7) & ~7u;
    }
    if (num > 1 ? say != num : say > 1) BAD("says %u frames, has %u", say, num);
}
static void fill(C *c, USBPacket *p) {
    uint32_t o = 0, top = p->iov.size, lim = c->r[0x10C] & 4 && !(c->r[0x283] & 0x80) ? (uint32_t)(c->r[0x280] & 15) * 4096 : 1; if (top < 24576) BAD("room for only %u", top);
    while (c->qn && o < lim) {
        int i = c->qh, n = c->q[i].n, ph = c->q[i].c2h ? 0 : 32, l = 24 + ph + n; if (o + l > top) break; uint8_t *b = c->in + o; memset(b, 0, 24 + ph); stl_le_p(b, n | (ph / 8) << 16 | (ph ? 1u << 26 : 0)); stl_le_p(b + 8, c->q[i].c2h ? 1u << 28 : 0); stl_le_p(b + 12, c->q[i].rate); if (ph) { b[24] = 1; b[25] = 65; } memcpy(b + 24 + ph, c->q[i].b, n);
        o = (o + l + 7) & ~7u; c->qh = (c->qh + 1) & 127; c->qn--;
    }
    usb_packet_copy(p, c->in, MIN(o, top));
}
static void s_tick(void *o) {
    C *c = o; int64_t t = us(); if (ears(c) && t - c->beat > 95000) { c->beat = t; int ch = s_tuned(c); for (int i = 0; i < 2; i++) if (aps[i].ch == ch) air_beacon(c, i, 0x80, all_); }
    c->full = 0; if (c->want) { c->want = 0; for (int i = 0; i < c->doors; i++) usb_wakeup(c->eo[i], 0); } timer_mod(c->t, qemu_clock_get_us(QEMU_CLOCK_VIRTUAL) + 400);
}
static ssize_t s_rx(NetClientState *nc, const uint8_t *b, size_t len) { C *c = qemu_get_nic_opaque(nc); uint8_t t[1600]; if (len > 1514 || !c->up || !ears(c)) return len; if (c->qn > 100) return 0; memset(t, 0, 64); memcpy(t, b, len); air_wire(c, t, MAX(len, 60)); return len; }

// ---- and the disguise: a CD drive that nobody asked for
static void cd_go(void *o) { C *c = o; usb_device_detach(&c->dev); c->cd = 0; c->up = 0; usb_device_attach(&c->dev, &error_abort); }
static void cd(C *c, USBPacket *p) {
    if (p->pid == USB_TOKEN_OUT) { uint8_t b[64]; if (p->iov.size != 31) { p->status = USB_RET_STALL; return; } usb_packet_copy(p, b, 31); memcpy(c->cs, "USBS", 4); memcpy(c->cs + 4, b + 4, 4); stl_le_p(c->cs + 8, 0); c->cs[12] = 0; memcpy(c->cdb, b + 15, 16); c->more = b[12] & 0x80 ? ldl_le_p(b + 8) : 0; if (c->cdb[0] == 0) c->cs[12] = 1; if (c->cdb[0] == 0x1B && (c->cdb[4] & 3) == 2) timer_mod(c->cdt, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 300); return; }
    if (c->more) { uint8_t b[256] = { 5, 0x80, 0, 2, 31 }; if (c->cdb[0] == 0x12) memcpy(b + 8, "Realtek Driver Storage  1.00", 28); if (c->cdb[0] == 3) { b[0] = 0x70; b[2] = 2; b[7] = 10; b[12] = 0x3A; } usb_packet_copy(p, b, MIN(MIN(c->more, 256), p->iov.size)); c->more = 0; return; }
    usb_packet_copy(p, c->cs, MIN(13, p->iov.size));
}
static void s_data(USBDevice *d, USBPacket *p) {
    C *c = STICK(d); int nr = p->ep->nr; if (c->cd) { cd(c, p); return; }
    if (p->pid == USB_TOKEN_IN) { if (nr != 4 || !c->qn) { p->status = USB_RET_NAK; return; } fill(c, p); qemu_flush_queued_packets(qemu_get_queue(c->nic)); return; }
    int k = 0; while (k < c->doors && outs[k] != nr) k++; if (k == c->doors) { p->status = USB_RET_STALL; return; } uint32_t l = p->iov.size; if (c->full + l > 60000 && c->full) { c->want = 1; p->status = USB_RET_NAK; return; } c->full += l; if (l > sizeof c->out[k] - c->outn[k]) { BAD("%u bytes in one go", c->outn[k] + l); c->outn[k] = 0; }
    usb_packet_copy(p, c->out[k] + c->outn[k], l); c->outn[k] += l; if (!l || l % 512) sent(c, k);
}
static int describe(C *c, uint8_t *b) {
    int o = 9; const uint8_t cf[] = { 9, 2, 0, 0, c->cd ? 1 : c->first + 1, 1, 0, 0xE0, 250 }; memcpy(b, cf, 9);
    #define PUT(...) do { const uint8_t t_[] = { __VA_ARGS__ }; memcpy(b + o, t_, sizeof t_); o += sizeof t_; } while (0)
    if (c->cd) { PUT(9, 4, 0, 0, 2, 8, 6, 0x50, 0, 7, 5, 0x84, 2, 0, 2, 0, 7, 5, 5, 2, 0, 2, 0); stw_le_p(b + 2, o); return o; }
    if (c->first) PUT(9, 4, 0, 0, 3, 0xE0, 1, 1, 0, 7, 5, 0x81, 3, 16, 0, 1, 7, 5, 2, 2, 0, 2, 0, 7, 5, 0x82, 2, 0, 2, 0, 9, 4, 1, 0, 0, 0xE0, 1, 1, 0);
    PUT(9, 4, c->first, 0, c->doors + 2, 255, 255, 255, 0, 7, 5, 0x84, 2, 0, 2, 0); for (int i = 0; i < c->doors; i++) PUT(7, 5, outs[i], 2, 0, 2, 0); PUT(7, 5, 0x87, 3, 64, 0, 3); stw_le_p(b + 2, o); return o;
}
static void s_ctl(USBDevice *d, USBPacket *p, int req, int v, int i, int len, uint8_t *data) {
    C *c = STICK(d); uint8_t b[512]; int n = -1; memset(b, 0, sizeof b);
    switch (req) {
    case DeviceOutRequest | USB_REQ_SET_ADDRESS: d->addr = v; return;
    case DeviceRequest | USB_REQ_GET_STATUS: b[0] = 1; n = 2; break;
    case DeviceOutRequest | USB_REQ_SET_CONFIGURATION: c->up = v == 1; return;
    case InterfaceOutRequest | USB_REQ_SET_INTERFACE: case EndpointOutRequest | USB_REQ_CLEAR_FEATURE: return;
    case 0xA1FE: if (c->cd) n = 1; break;
    case DeviceRequest | USB_REQ_GET_DESCRIPTOR: { int id = c->cd ? 0x1A2B : c->kind == 0 || c->kind == 3 ? 0xC811 : 0xC820;
        if (v >> 8 == 1) { const uint8_t t[] = { 18, 1, 0, 2, c->first && !c->cd ? 0xEF : 0, c->first && !c->cd ? 2 : 0, c->first && !c->cd ? 1 : 0, 64, 0xDA, 0x0B, id & 255, id >> 8, 0, 2, 0, 0, 0, 1 }; memcpy(b, t, n = 18); } else if (v >> 8 == 2) n = describe(c, b); else if (v >> 8 == 3 && !(v & 255)) { stl_le_p(b, 0x04090304); n = 4; } break; }
    case 0xC005: case 0x4005: if (c->cd) break; if ((len != 1 && len != 2 && len != 4) || i || !c->up) { BAD("a question of %d bytes about %x", len, v); break; }
        if (c->nudge && v != 0x4E0) BAD("no nudge after %x", c->nudge); c->nudge = (v < 0x100 || v >> 8 == 0x10) && v != 0x4E0 ? v | 0x10000 : 0; if (req == 0x4005) { uint32_t w = 0; memcpy(&w, data, len); s_wr(c, v, w, len); return; } stl_le_p(b, s_rd(c, v, len)); n = len; break;
    }
    if (n < 0) { if (req != (DeviceRequest | USB_REQ_GET_DESCRIPTOR)) BAD("no idea what %04x %x %x (%d) means", req, v, i, len); p->status = USB_RET_STALL; return; } n = MIN(n, len); memcpy(data, b, n); p->actual_length = n;
}
static void s_reset(USBDevice *d) { C *c = STICK(d); c->up = 0; c->nudge = 0; memset(c->outn, 0, sizeof c->outn); memset(c->r, 0, 256); memset(c->r + 0x1000, 0, 256); c->r[0x4A] = 1; c->r[0] = 0x20; off(c); }
static void s_cleanup(NetClientState *nc) { C *c = qemu_get_nic_opaque(nc); c->nic = NULL; }
static NetClientInfo info = { .type = NET_CLIENT_DRIVER_NIC, .size = sizeof(NICState), .receive = s_rx, .cleanup = s_cleanup };
static void s_realize(USBDevice *d, Error **e) {
    static const char *const nm[] = { "8811cu", "8821cu", "8821cu4", "8811cd" }; C *c = STICK(d); c->kind = -1; for (int i = 0; i < 4; i++) if (c->chip && !strcmp(c->chip, nm[i])) c->kind = i; if (c->kind < 0) { error_setg(e, "chip= has to be one of 8811cu 8821cu 8821cu4 8811cd"); return; }
    c->doors = c->kind == 2 ? 4 : c->kind == 1 ? 3 : 2; c->first = c->kind == 1 || c->kind == 2 ? 2 : 0; c->cd = c->kind == 3; c->w = g_malloc0(sizeof(Rs)); AIR(c).say = s_say; AIR(c).tuned = s_tuned; const char *fn = getenv("PRETEND_RTW"); if (!fn || !g_file_get_contents(fn, (char **)&c->file, &c->fl, NULL)) c->file = NULL;
    d->speed = USB_SPEED_HIGH; d->speedmask = USB_SPEED_MASK_HIGH; usb_ep_init(d); usb_ep_set_type(d, USB_TOKEN_IN, 4, 2); usb_ep_set_ifnum(d, USB_TOKEN_IN, 4, c->first); usb_ep_set_max_packet_size(d, USB_TOKEN_IN, 4, 512); for (int i = 0; i < c->doors; i++) { usb_ep_set_type(d, USB_TOKEN_OUT, outs[i], 2); usb_ep_set_ifnum(d, USB_TOKEN_OUT, outs[i], c->first); usb_ep_set_max_packet_size(d, USB_TOKEN_OUT, outs[i], 512); c->eo[i] = usb_ep_get(d, USB_TOKEN_OUT, outs[i]); }
    c->ei = usb_ep_get(d, USB_TOKEN_IN, 4); qemu_macaddr_default_if_unset(&c->conf.macaddr); burn(c); c->nic = qemu_new_nic(&info, &c->conf, object_get_typename(OBJECT(c)), d->qdev.id, &d->qdev.mem_reentrancy_guard, c); c->t = timer_new_us(QEMU_CLOCK_VIRTUAL, s_tick, c); c->cdt = timer_new_ms(QEMU_CLOCK_VIRTUAL, cd_go, c); s_reset(d); timer_mod(c->t, qemu_clock_get_us(QEMU_CLOCK_VIRTUAL) + 1000);
}
static void s_unrealize(USBDevice *d) { C *c = STICK(d); timer_free(c->t); timer_free(c->cdt); qemu_del_nic(c->nic); g_free(c->w); g_free(c->file); }
static const Property props[] = { DEFINE_NIC_PROPERTIES(C, conf), DEFINE_PROP_STRING("chip", C, chip) };
static void s_class(ObjectClass *o, const void *x) { DeviceClass *dc = DEVICE_CLASS(o); USBDeviceClass *u = USB_DEVICE_CLASS(o); u->realize = s_realize; u->unrealize = s_unrealize; u->product_desc = "Pretend Wi-Fi stick"; u->handle_reset = s_reset; u->handle_control = s_ctl; u->handle_data = s_data; set_bit(DEVICE_CATEGORY_NETWORK, dc->categories); device_class_set_props(dc, props); }
static const TypeInfo type = { .name = TYPE_STICK, .parent = TYPE_USB_DEVICE, .instance_size = sizeof(C), .class_init = s_class };
static void reg(void) { type_register_static(&type); }
type_init(reg)
