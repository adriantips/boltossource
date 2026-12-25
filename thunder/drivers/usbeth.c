// Network over USB: adapters, docks, and phones that share their connection. They come and go whenever they like.
// Most of them speak one of four languages the USB people wrote down. A few older chips insist on their own.
#include "nic.h"
#include "nicids.h"
#include "usb.h"
struct un;
struct talk {                                           // one way of saying things
    const char *name; u32 room; int plain;              // plain: nothing around the frame
    int  (*start)(struct un *u, const struct usb_iface *f);
    u32  (*wrap)(struct un *u, u8 *b, const u8 *p, u32 len);       // how long it got
    void (*in)(struct un *u, u8 *b, u32 len);
    void (*look)(struct un *u);                         // once a second: is there a cable?
    void (*news)(struct un *u, u8 *b, u32 len);         // it has something to say about itself
};
struct un { struct nic n; const struct talk *t; struct usbdev *d; struct usb_pipe *rx, *tx, *irq; int ready, sick, inside, fresh; u8 comm, data; u32 mps, seq, div, rem, id; u64 later; char name[64]; };
static struct un *U(struct nic *n) { return (struct un *)n; }
static u32 g4(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u32 g2(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static void p4(u8 *p, u32 v) { memcpy(p, &v, 4); }
static void p2(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static int ask(struct un *u, u8 r, u32 v, u32 i, void *b, u32 len) { return usb_control(u->d, 0xC0, r, (u16)v, (u16)i, b, (u16)len); }
static int tell(struct un *u, u8 r, u32 v, u32 i, const void *b, u32 len) { u8 c[8]; if (len) memcpy(c, b, len); return usb_control(u->d, 0x40, r, (u16)v, (u16)i, len ? c : 0, (u16)len); }
static void in(struct un *u, u8 *p, u32 len) { nic_in(&u->n, p, len > 1518 ? 0 : (int)len); }

static int pipes(struct un *u, const struct usb_iface *f, u8 data, u8 alt) {
    struct usb_ep e[8], i[4], w[3]; int k = usb_find_eps(f, data, alt, e, 8), m = 2; struct usb_ep *bi = usb_pick_ep(e, k, 2, 1), *bo = usb_pick_ep(e, k, 2, 0); if (!bi || !bo) return -1;
    w[0] = *bi; w[0].depth = u->t->room > 4096 ? 4 : 16; w[0].bufsz = u->t->room; w[1] = *bo; w[1].depth = 16; w[1].bufsz = 2048;
    k = usb_find_eps(f, f->num, 0, i, 4); struct usb_ep *ii = usb_pick_ep(i, k, 3, 1); if (ii) { w[2] = *ii; w[2].depth = 1; w[2].bufsz = ii->mps > 16 ? ii->mps : 16; m = 3; }
    if (usb_open(u->d, w, m)) return -1;
    u->rx = w[0].pipe; u->tx = w[1].pipe; u->irq = ii ? w[2].pipe : 0; u->mps = bo->mps ? bo->mps : 64; return 0;
}
static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
// What the USB people agreed on: one interface to talk about it, another for the frames, and a note saying which
static int cdc(struct un *u, const struct usb_iface *f) {
    u8 mac = 0, alt = 0xFF, data = (u8)(f->num + 1); const u8 *end = f->cfg + f->cfglen; char s[20]; struct usb_ep e[4];
    for (const u8 *x = f->cfg + f->at + f->cfg[f->at]; x + 2 < end && x[0] && x[1] != 4; x += x[0]) if (x[1] == 0x24) { if (x[2] == 6 && x[0] >= 5) data = x[4]; if (x[2] == 15 && x[0] >= 4) mac = x[3]; }
    for (u8 a = 0; a < 4 && alt == 0xFF; a++) if (usb_find_eps(f, data, a, e, 4) >= 2) alt = a;
    u->comm = f->num; u->data = data; if (alt == 0xFF || pipes(u, f, data, alt)) return -1;
    int ok = mac && usb_string(u->d, mac, s, sizeof s) >= 12; for (int i = 0; ok && i < 6; i++) { int a = hex(s[i * 2]), b = hex(s[i * 2 + 1]); if (a < 0 || b < 0) ok = 0; else u->n.nif.mac[i] = (u8)(a << 4 | b); }
    usb_claim(u->d, data, "usbnet"); return alt;
}
static int cdc_on(struct un *u, int alt) { usb_set_interface(u->d, u->data, 0); if (alt && usb_set_interface(u->d, u->data, (u8)alt)) return -1; usb_control(u->d, 0x21, 0x43, 0xE, u->comm, 0, 0); return 0; }       // off, on, and everything meant for us, please
static void cdc_news(struct un *u, u8 *b, u32 len) {
    if (len < 8 || b[0] != 0xA1) return;
    if (b[1] == 0) { int up = b[2] != 0; if (!up) u->n.mbps = 0; else if (!u->n.mbps) u->n.mbps = u->fresh ? u->fresh : 100; }
    if (b[1] == 0x2A && len >= 16) { u32 m = g4(b + 8) / 1000000; if (m) { u->fresh = (int)m; if (u->n.mbps) u->n.mbps = (int)m; } }
}
// ---- ECM: just the frame
static int ecm_start(struct un *u, const struct usb_iface *f) { int a = cdc(u, f); if (a < 0 || cdc_on(u, a)) return -1; u->n.mbps = 100; return 0; }
// ---- NCM: many frames in a block, with a list of where they are
static int ncm_start(struct un *u, const struct usb_iface *f) {
    int a = cdc(u, f); u8 p[28]; if (a < 0) return -1; memset(p, 0, 28); usb_set_interface(u->d, u->data, 0);
    if (usb_control(u->d, 0xA1, 0x80, 0, u->comm, p, 28) < 28) return -1;
    u->div = g2(p + 20); u->rem = g2(p + 22); if (!u->div || u->div > 512) u->div = 4; u->rem %= u->div;
    if (g4(p + 4) > u->t->room) { u8 q[4]; p4(q, u->t->room); if (usb_control(u->d, 0x21, 0x86, 0, u->comm, q, 4) < 0) return -1; }
    if (g2(p + 2) & 2) usb_control(u->d, 0x21, 0x84, 0, u->comm, 0, 0);                  // the short kind of list
    u->n.mbps = 100; return cdc_on(u, a);
}
static u32 ncm_wrap(struct un *u, u8 *b, const u8 *p, u32 len) {
    u32 at = 28; while (at % u->div != u->rem) at++;
    memset(b, 0, at); p4(b, 0x484D434E); p2(b + 4, 12); p2(b + 6, u->seq++); p2(b + 8, at + len); p2(b + 10, 12); p4(b + 12, 0x304D434E); p2(b + 16, 16); p2(b + 20, at); p2(b + 22, len); memcpy(b + at, p, len); return at + len;
}
static void ncm_in(struct un *u, u8 *b, u32 len) {
    if (len < 12 || g4(b) != 0x484D434E) { u->n.nif.rx_dropped++; return; }
    u32 d = g2(b + 10); for (int k = 0; k < 8 && d >= 12 && d + 16 <= len; k++) {
        u32 s = g4(b + d), l = g2(b + d + 4); if ((s & 0xFEFFFFFF) != 0x304D434E || d + l > len) break; u32 crc = s >> 24 & 1 ? 4 : 0;
        for (u32 q = 8; q + 4 <= l; q += 4) { u32 o = g2(b + d + q), n = g2(b + d + q + 2); if (!o || !n) break; if (o + n > len || n < 14 + crc) { u->n.nif.rx_dropped++; continue; } in(u, b + o, n - crc); }
        d = g2(b + d + 6);
    }
}
// ---- EEM: two bytes in front of each frame, and that's it
static int eem_start(struct un *u, const struct usb_iface *f) { u->comm = u->data = f->num; if (pipes(u, f, f->num, 0)) return -1; u->n.mbps = 100; return 0; }
static u32 eem_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { (void)u; p2(b, len + 4); memcpy(b + 2, p, len); p4(b + 2 + len, 0xEFBEADDE); return len + 6; }
static void eem_in(struct un *u, u8 *b, u32 len) {
    for (u32 o = 0; o + 2 <= len;) {
        u32 h = g2(b + o), n = h & 0x3FFF; o += 2;
        if (h & 0x8000) { n = h & 0x7FF; if ((h >> 11 & 7) == 1 && o + n <= len && n < 1024) { u8 *t = usb_txbuf(u->tx); if (t) { p2(t, 0x9000 | n); memcpy(t + 2, b + o, n); usb_submit(u->tx, 0, n + 2); } } if ((h >> 11 & 7) < 3) o += n; continue; }       // "are you there?" Yes
        if (!n) continue; if (o + n > len || n < 18) { u->n.nif.rx_dropped++; return; } in(u, b + o, n - 4); o += n;
    }
}
// ---- RNDIS: Microsoft's, and what Android phones do
static int rn_ask(struct un *u, u8 *m, u32 len, u8 *r, u32 cap) {
    u32 t = g4(m) | 0x80000000u, id = ++u->id; p4(m + 4, len); p4(m + 8, id); if (usb_control(u->d, 0x21, 0, 0, u->comm, m, (u16)len) < 0) return -1;
    for (int i = 0; i < 200; i++) { int g = usb_control(u->d, 0xA1, 1, 0, u->comm, r, (u16)cap); if (g >= 16 && g4(r) == t && g4(r + 8) == id) return g4(r + 12) ? -1 : g; nap(5); }
    return -1;
}
static int rn_start(struct un *u, const struct usb_iface *f) {
    u8 m[80], r[256]; int a = cdc(u, f); if (a < 0) return -1; if (a) usb_set_interface(u->d, u->data, (u8)a);
    memset(m, 0, 80); p4(m, 2); p4(m + 12, 1); p4(m + 20, u->t->room); if (rn_ask(u, m, 24, r, 256) < 0) { kprintf("[usbnet] it doesn't answer to hello\n"); return -1; }
    memset(m, 0, 80); p4(m, 4); p4(m + 12, 0x01010101); p4(m + 16, 48); p4(m + 20, 20); int g = rn_ask(u, m, 76, r, 256); u32 n = g > 24 ? g4(r + 16) : 0, o = g > 24 ? g4(r + 20) : 0; if (n >= 6 && o < 240 && 14 + o <= (u32)g) memcpy(u->n.nif.mac, r + 8 + o, 6);
    memset(m, 0, 80); p4(m, 4); p4(m + 12, 0x00010107); p4(m + 16, 4); p4(m + 20, 20); g = rn_ask(u, m, 32, r, 256); u->n.mbps = u->fresh = g >= 28 && g4(r + 20) == 16 && g4(r + 24) >= 10000 ? (int)(g4(r + 24) / 10000) : 100;
    memset(m, 0, 80); p4(m, 5); p4(m + 12, 0x0001010E); p4(m + 16, 4); p4(m + 20, 20); p4(m + 28, 0xD); return rn_ask(u, m, 32, r, 256) < 0 ? -1 : 0;
}
static u32 rn_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { (void)u; memset(b, 0, 44); p4(b, 1); p4(b + 4, 44 + len); p4(b + 8, 36); p4(b + 12, len); memcpy(b + 44, p, len); return 44 + len; }
static void rn_in(struct un *u, u8 *b, u32 len) { for (u32 o = 0; o + 44 <= len;) { u32 n = g4(b + o + 4), at = g4(b + o + 8), l = g4(b + o + 12); if (g4(b + o) != 1 || n < 44 || n > len - o || l > n || at > n || 8 + at + l > n) { u->n.nif.rx_dropped++; return; } in(u, b + o + 8 + at, l); o += n; } }
static void rn_news(struct un *u, u8 *b, u32 len) {
    u8 r[256]; (void)b; if (len < 8) return; int g = usb_control(u->d, 0xA1, 1, 0, u->comm, r, 256); if (g < 16) return;
    if (g4(r) == 7) { u32 s = g4(r + 8); if (s == 0x4001000B) u->n.mbps = u->fresh ? u->fresh : 100; if (s == 0x4001000C) u->n.mbps = 0; }
    if (g4(r) == 8) { p4(r, 0x80000008); p4(r + 4, 16); p4(r + 12, 0); usb_control(u->d, 0x21, 0, 0, u->comm, r, 16); }       // still here
}

static void phy_look(struct un *u) { mii_look(&u->n); }
static int own(struct un *u, const struct usb_iface *f) { u->comm = u->data = f->num; return pipes(u, f, f->num, 0); }
// ---- ASIX AX88772: 100 megabit, Apple's little white one among them
static int ax_mdr(struct nic *n, int r) { u8 b[2] = { 0, 0 }; tell(U(n), 6, 0, 0, 0, 0); int e = ask(U(n), 7, (u32)n->phy, (u32)r, b, 2); tell(U(n), 0xA, 0, 0, 0, 0); return e < 2 ? -1 : (int)g2(b); }
static void ax_mdw(struct nic *n, int r, int v) { u8 b[2]; p2(b, (u32)v); tell(U(n), 6, 0, 0, 0, 0); tell(U(n), 8, (u32)n->phy, (u32)r, b, 2); tell(U(n), 0xA, 0, 0, 0, 0); }
static int ax_start(struct un *u, const struct usb_iface *f) {
    u8 p[2] = { 0, 0 }; if (own(u, f)) return -1; u->n.mdr = ax_mdr; u->n.mdw = ax_mdw;
    tell(u, 0x1F, 0xB0, 0, 0, 0); nap(5); if (ask(u, 0x19, 0, 0, p, 2) < 2) return -1; u->n.phy = p[1] & 31; int inside = u->n.phy == 16;
    tell(u, 0x22, (u32)inside, 0, 0, 0); tell(u, 0x20, 0x48, 0, 0, 0); nap(150); tell(u, 0x20, 8, 0, 0, 0); nap(100); tell(u, 0x20, inside ? 0x28 : 0xC, 0, 0, 0); nap(150);       // reset the cable side and wait for it
    if (ask(u, 0x13, 0, 0, u->n.nif.mac, 6) < 6) return -1; tell(u, 0x12, 0x0C15, 0x12, 0, 0); tell(u, 0x1B, 0x336, 0, 0, 0); tell(u, 0x10, 0x8A, 0, 0, 0); mii_go(&u->n); return 0;
}
static u32 ax_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { p4(b, len | ~len << 16); memcpy(b + 4, p, len); if ((len + 4) % u->mps) return len + 4; p4(b + 4 + len, 0xFFFF0000); return len + 8; }
static void ax_in(struct un *u, u8 *b, u32 len) { for (u32 o = 0; o + 4 <= len;) { u32 h = g4(b + o), n = h & 0x7FF; if ((~h >> 16 & 0x7FF) != n || o + 4 + n > len) { u->n.nif.rx_dropped++; return; } in(u, b + o + 4, n); o += 4 + ((n + 1) & ~1u); } }
static void ax_look(struct un *u) { int m = u->n.mbps, f = u->n.full; mii_look(&u->n); if (u->n.mbps && (m != u->n.mbps || f != u->n.full)) tell(u, 0x1B, 0x134 | (u->n.full ? 2 : 0) | (u->n.mbps == 100 ? 0x200 : 0), 0, 0, 0); }
// ---- ASIX AX88179: the gigabit one
static void a9w(struct un *u, u32 r, u32 v, u32 n) { u8 b[4]; p4(b, v); tell(u, 1, r, n, b, n); }
static int a9_mdr(struct nic *n, int r) { u8 b[2] = { 0, 0 }; return ask(U(n), 2, 3, (u32)r, b, 2) < 2 ? -1 : (int)g2(b); }
static void a9_mdw(struct nic *n, int r, int v) { u8 b[2]; p2(b, (u32)v); tell(U(n), 2, 3, (u32)r, b, 2); }
static int a9_start(struct un *u, const struct usb_iface *f) {
    if (own(u, f)) return -1; u->n.mdr = a9_mdr; u->n.mdw = a9_mdw; u->n.gig = 1;
    a9w(u, 0x26, 0, 2); nap(20); a9w(u, 0x26, 0x20, 2); nap(300); a9w(u, 0x33, 3, 1); nap(150); if (ask(u, 1, 0x10, 6, u->n.nif.mac, 6) < 6) return -1;      // wake the cable side, then the clocks
    static const u8 q[5] = { 7, 0x80, 1, 14, 0xFF }; tell(u, 1, 0x2E, 5, q, 5);          // send what you have after a moment, or at 14 KB
    a9w(u, 0x54, 0x34, 1); a9w(u, 0x55, 0x52, 1); a9w(u, 0x34, 0, 1); a9w(u, 0x35, 0, 1); a9w(u, 0x0B, 0x3AA, 2); a9w(u, 0x22, 0x13B, 2); mii_go(&u->n); return 0;
}
static u32 a9_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { u32 n = len + 8, pad = !(n % u->mps); p4(b, len); p4(b + 4, pad ? 0x80008000u : 0); memcpy(b + 8, p, len); if (pad) b[n++] = 0; return n; }
static void a9_in(struct un *u, u8 *b, u32 len) {
    if (len < 4) return; u32 t = g4(b + len - 4), c = t & 0xFFFF, h = t >> 16, o = 0; if (h + c * 4 > len - 4) { u->n.nif.rx_dropped++; return; }
    for (u32 i = 0; i < c; i++) { u32 e = g4(b + h + i * 4), n = e >> 16 & 0x1FFF; if (o + n > h) break; if (n > 2 && !(e & 0xA0000000u)) in(u, b + o + 2, n - 2); else if (n) u->n.nif.rx_dropped++; o += (n + 7) & ~7u; }       // two empty bytes first
}
static void a9_look(struct un *u) { int m = u->n.mbps, f = u->n.full; mii_look(&u->n); if (u->n.mbps && (m != u->n.mbps || f != u->n.full)) a9w(u, 0x22, 0x130 | (u->n.full ? 2 : 0) | (u->n.mbps == 1000 ? 9 : u->n.mbps == 100 ? 0x200 : 0), 2); }
// ---- SMSC and Microchip LAN95xx: docks, and an old Raspberry Pi
static u32 smr(struct un *u, u32 r) { u8 b[4] = { 0, 0, 0, 0 }; ask(u, 0xA1, 0, r, b, 4); return g4(b); }
static void smw(struct un *u, u32 r, u32 v) { u8 b[4]; p4(b, v); tell(u, 0xA0, 0, r, b, 4); }
static int smwait(struct un *u, u32 r, u32 m) { for (int i = 0; i < 100; i++) { if (!(smr(u, r) & m)) return 0; nap(2); } return -1; }
static int sm_mdr(struct nic *n, int r) { struct un *u = U(n); smw(u, 0x114, 1u << 11 | (u32)r << 6 | 1); return smwait(u, 0x114, 1) ? -1 : (int)(smr(u, 0x118) & 0xFFFF); }
static void sm_mdw(struct nic *n, int r, int v) { struct un *u = U(n); smw(u, 0x118, (u32)v & 0xFFFF); smw(u, 0x114, 1u << 11 | (u32)r << 6 | 3); smwait(u, 0x114, 1); }
static int sm_start(struct un *u, const struct usb_iface *f) {
    if (own(u, f)) return -1; u->n.mdr = sm_mdr; u->n.mdw = sm_mdw; smw(u, 0x14, 8); if (smwait(u, 0x14, 8)) return -1; smw(u, 0x20, 0x10); if (smwait(u, 0x20, 0x10)) return -1;
    u32 l = smr(u, 0x108), h = smr(u, 0x104); memcpy(u->n.nif.mac, &l, 4); memcpy(u->n.nif.mac + 4, &h, 2); if (!nic_ok(u->n.nif.mac)) { nic_made_up(u->n.nif.mac); memcpy(&l, u->n.nif.mac, 4); h = g2(u->n.nif.mac + 4); smw(u, 0x108, l); smw(u, 0x104, h); }
    smw(u, 0x14, 0x1000); smw(u, 0x38, 0); smw(u, 0x6C, 0x800); smw(u, 8, ~0u); smw(u, 0x24, 0x1110000); smw(u, 0x11C, 0); smw(u, 0x130, 0); smw(u, 0x10, 4); smw(u, 0x100, 0x18000C); mii_go(&u->n); return 0;
}
static u32 sm_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { (void)u; p4(b, len | 0x3000); p4(b + 4, len); memcpy(b + 8, p, len); return len + 8; }
static void sm_in(struct un *u, u8 *b, u32 len) { for (u32 o = 0; o + 4 <= len;) { u32 h = g4(b + o), n = h >> 16 & 0x3FFF; if (n < 18 || o + 4 + n > len) { u->n.nif.rx_dropped++; return; } if (h & 0x8000) u->n.nif.rx_dropped++; else in(u, b + o + 4, n - 4); o += (4 + n + 3) & ~3u; } }
static void sm_look(struct un *u) { int m = u->n.mbps, f = u->n.full; mii_look(&u->n); if (u->n.mbps && (m != u->n.mbps || f != u->n.full)) smw(u, 0x100, 0x8000C | (u->n.full ? 0x100000 : 0x800000)); }
// ---- Davicom DM9601 and its copies: the ten dollar ones
static u32 dmr(struct un *u, u32 r) { u8 b = 0; ask(u, 0, 0, r, &b, 1); return b; }
static void dmw(struct un *u, u32 r, u32 v) { tell(u, 3, v, r, 0, 0); }
static int dm_start(struct un *u, const struct usb_iface *f) {
    static const u8 all[8] = { 255, 255, 255, 255, 255, 255, 255, 255 }; if (own(u, f)) return -1; dmw(u, 0, 1); nap(5); dmw(u, 0x1E, 1); dmw(u, 0x1F, 0); nap(20); if (ask(u, 0, 0, 0x10, u->n.nif.mac, 6) < 6) return -1;
    tell(u, 1, 0, 0x16, all, 8); dmw(u, 5, 0x39); return 0;
}
static u32 dm_wrap(struct un *u, u8 *b, const u8 *p, u32 len) { memcpy(b + 2, p, len); if (!((len + 2) % u->mps)) b[2 + len++] = 0; p2(b, len); return len + 2; }
static void dm_in(struct un *u, u8 *b, u32 len) { if (len < 7) return; u32 n = g2(b + 1); if (b[0] & 0xBF || n < 18 || n + 3 > len) u->n.nif.rx_dropped++; else in(u, b + 3, n - 4); }
static void dm_look(struct un *u) { u32 s = dmr(u, 1); u->n.mbps = !(s & 0x40) ? 0 : s & 0x80 ? 10 : 100; u->n.full = dmr(u, 0) >> 3 & 1; }

enum { ECM, NCM, EEM, RNDIS, AX772, AX179, SMSC, DM };
static const struct talk talks[] = {
    [ECM] = { "ECM", 2048, 1, ecm_start, 0, in, 0, cdc_news }, [NCM] = { "NCM", 16384, 0, ncm_start, ncm_wrap, ncm_in, 0, cdc_news }, [EEM] = { "EEM", 16384, 0, eem_start, eem_wrap, eem_in, 0, 0 }, [RNDIS] = { "RNDIS", 16384, 0, rn_start, rn_wrap, rn_in, 0, rn_news },
    [AX772] = { "AX88772", 2048, 0, ax_start, ax_wrap, ax_in, ax_look, 0 }, [AX179] = { "AX88179", 16384, 0, a9_start, a9_wrap, a9_in, a9_look, 0 }, [SMSC] = { "LAN95xx", 2048, 0, sm_start, sm_wrap, sm_in, sm_look, 0 }, [DM] = { "DM9601", 2048, 0, dm_start, dm_wrap, dm_in, dm_look, 0 } };

static void u_poll(struct netif *f) {
    struct un *u = f->drv; struct nic *n = &u->n; u8 *b; int g; if (!u->ready || u->inside) return; u64 t = now_ns(); if (t < u->later) return;
    u->inside = 1; int was = n->mbps;
    if (u->t->look && t - n->looked > 1000000000ull) { n->looked = t; u->t->look(u); }
    for (int k = 0; k < 64 && u->ready; k++) { g = usb_reap(u->rx, &b); if (g == USB_EAGAIN) break; if (g < 0) { f->rx_dropped++; usb_pipe_reset(u->rx); u->sick++; u->later = t + 50000000; break; } u->sick = 0; if (g > 0) u->t->in(u, b, (u32)g); usb_submit(u->rx, 0, 0); }
    while (u->ready && usb_inflight(u->rx) < usb_depth(u->rx) && !usb_submit(u->rx, 0, 0)) { }
    while (u->ready && (g = usb_reap(u->tx, 0)) != USB_EAGAIN) if (g < 0) { f->tx_errors++; usb_pipe_reset(u->tx); u->later = t + 50000000; break; } else n->dp++;
    if (u->ready && u->irq) { g = usb_reap(u->irq, &b); if (g > 0 && u->t->news) { u8 c[16]; if (g > 16) g = 16; memcpy(c, b, (u64)g); u->t->news(u, c, (u32)g); } else if (g < 0 && g != USB_EAGAIN) usb_pipe_reset(u->irq); if (u->ready && !usb_inflight(u->irq)) usb_submit(u->irq, 0, 0); }
    f->link_up = n->mbps > 0; if (was != n->mbps) { if (n->mbps) kprintf("[usbnet] %s: %d Mbit/s\n", f->name, n->mbps); else kprintf("[usbnet] %s: no cable\n", f->name); }
    u->inside = 0;
}
static int u_send(struct netif *f, const void *p, uint16_t len) {
    struct un *u = f->drv; if (!u->ready || len < 14 || len > 1518) return -1; int g; u8 *b, c[60]; u64 end = now_us() + 20000;
    while (1) { while ((g = usb_reap(u->tx, 0)) != USB_EAGAIN) { if (g < 0) return -1; u->n.dp++; } if (usb_depth(u->tx) - usb_inflight(u->tx) >= 2) break; if (now_us() > end) return -1; cpu_pause(); }
    if (len < 60) { memset(c, 0, 60); memcpy(c, p, len); p = c; len = 60; }
    if (u->t->plain) { u32 r = len % u->mps, w = len - r; if (w) { if (usb_submit(u->tx, p, w)) return -1; u->n.wp++; } u->n.wp++; return usb_submit(u->tx, (const u8 *)p + w, r); }        // whole packets, then a short one to end it
    if (!(b = usb_txbuf(u->tx))) return -1;
    u32 n = u->t->wrap(u, b, p, len); if (usb_submit(u->tx, 0, n)) return -1; u->n.wp++; if (n % u->mps) return 0; u->n.wp++; return usb_submit(u->tx, 0, 0);
}
static int u_tell(struct nic *n, char *b, int cap) { struct un *u = U(n); return snprintf(b, (u64)cap, "%s, packets of %u, %d waiting to come in, %d going out, trouble %d", u->t->name, u->mps, u->ready ? usb_inflight(u->rx) : 0, u->ready ? usb_inflight(u->tx) : 0, u->sick); }
static const struct nicops ops = { .name = "usbnet", .tell = u_tell };
static const struct { u16 v, p; const char *s; } names[] = {
#define X(v, d, s) { v, d, s },
    NIC_USBNAME(X)
#undef X
};
static int probe(const struct usb_iface *f, const struct usb_id *id) {
    struct un *u = kzalloc(sizeof *u); if (!u) return -1; u->t = &talks[id->data]; u->d = f->dev; struct nic *n = &u->n; n->op = &ops; n->line = -100; n->up = 1; n->full = 1;
    snprintf(u->name, 64, "USB network (%s)", u->t->name); for (u32 i = 0; i < ARRLEN(names); i++) if (names[i].v == f->vendor && names[i].p == f->product) strlcpy(u->name, names[i].s, 64);
    n->chip = u->name; if (u->t->start(u, f)) { kprintf("[usbnet] %04x:%04x, %s: that didn't work\n", f->vendor, f->product, u->name); kfree(u); return -1; }
    if (!nic_ok(n->nif.mac)) { static u8 own[6]; if (!own[0]) nic_made_up(own); memcpy(n->nif.mac, own, 6); n->nif.mac[4] ^= (u8)f->product; n->nif.mac[5] ^= (u8)(f->vendor ^ f->product >> 8); }      // the same one every time it's plugged in
    while (usb_inflight(u->rx) < usb_depth(u->rx) && !usb_submit(u->rx, 0, 0)) { }
    if (u->irq) usb_submit(u->irq, 0, 0);
    n->nif.send = u_send; n->nif.poll = u_poll; u->ready = 1; n->nif.link_up = n->mbps > 0;
    for (int k = 0;; k++) { struct nic *q = g_nics; snprintf(n->nif.name, 8, "usb%d", k); while (q && strcmp(q->nif.name, n->nif.name)) q = q->next; if (!q) break; }
    kprintf("[usbnet] %04x:%04x, %s, %s -> %s\n", f->vendor, f->product, u->name, u->t->name, n->nif.name); nic_add(n); return 0;
}
// Pulled out. The little struct stays, since somebody may still be holding on to it
void usbeth_gone(struct usbdev *d) { for (struct nic *n = g_nics, *q; n; n = q) { q = n->next; struct un *u = U(n); if (n->op != &ops || u->d != d) continue; u->ready = 0; for (int i = 0; i < 500 && u->inside; i++) nap(2); kprintf("[usbnet] %s is gone\n", n->nif.name); nic_del(n); u->d = 0; net_kick(); } }
static const struct usb_id ids[] = {                    // the nicest first
    { USB_ANY, USB_ANY, 2, 0x0D, USB_ANY8, NCM }, { USB_ANY, USB_ANY, 2, 6, USB_ANY8, ECM },
#define X(v, d, s) { v, d, 0xFF, USB_ANY8, USB_ANY8, AX772 },
    NIC_AX772(X)
#undef X
#define X(v, d, s) { v, d, 0xFF, USB_ANY8, USB_ANY8, AX179 },
    NIC_AX179(X)
#undef X
#define X(v, d, s) { v, d, 0xFF, USB_ANY8, USB_ANY8, SMSC },
    NIC_LAN95(X)
#undef X
#define X(v, d, s) { v, d, 0xFF, USB_ANY8, USB_ANY8, DM },
    NIC_DM96(X)
#undef X
    { USB_ANY, USB_ANY, 2, 0x0C, 7, EEM }, { USB_ANY, USB_ANY, 2, 2, 0xFF, RNDIS }, { USB_ANY, USB_ANY, 0xE0, 1, 3, RNDIS }, { USB_ANY, USB_ANY, 0xEF, 4, 1, RNDIS }, { USB_ANY, USB_ANY, 0xEF, 1, 1, RNDIS },
};
const struct usb_driver usbnet_driver = { "usbnet", ids, (int)ARRLEN(ids), probe };
