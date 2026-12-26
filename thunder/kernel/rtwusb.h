// What's different about an RTL8821C on a stick: every register is a question over USB, and frames travel in bundles.
#include "usb.h"
#define NAME "Realtek RTL8821CU"
#define BUS 2
#define THERE (D != 0)
#define reach(on) ((void)0)
#define DEEP 128
#define SLOT 2048u
#define ROOM 16384u
struct way { struct usb_pipe *p; u8 *b; u32 w, r, seen; int still; u16 n[DEEP]; };      // a door into the stick, and who's waiting in front of it
static struct usbdev *D; static struct usb_pipe *ear; static struct way way[4]; static int nway, inside, sick, polling; static u32 bulk, ntrips, nmoans;
#define PQ (nway == 2 ? 0xFEA0 : nway == 3 ? 0xF5A0 : 0xC5A0)      // which queue goes through which door, and how much room is behind each
#define PLOW (nway == 2 ? 0 : 16)
#define PEXTRA (nway == 4 ? 14 : 0)

// A stick that's been pulled out doesn't answer at all, a grumpy one maybe the second time
static int gone, ones;
static int reg(u8 type, u32 a, void *b, u32 n) {
    struct usbdev *d = D; int r = -1; if (gone || !d) return -1; inside++;
    for (int i = 0; i < 3 && r < 0 && !gone; i++) { r = usb_control(d, type, 5, (u16)a, 0, b, (u16)n); if (r >= 0 && r != (int)n) r = -1; }
    if (r >= 0 && !gone && (a < 0x100 || a >> 8 == 0x10)) usb_control(d, 0x40, 5, 0x4E0, 0, b, 1);      // the part that never sleeps wants a nudge after every word
    inside--; if (r >= 0) { ones = 0; return 0; } nmoans++; if (++ones >= 4) { gone = 1; me.bad = 1; } return -1;
}
static u32 r32(u32 a) { u32 v = ~0u; return reg(0xC0, a, &v, 4) ? ~0u : v; } static u16 r16(u32 a) { u16 v = 0xFFFF; return reg(0xC0, a, &v, 2) ? 0xFFFF : v; } static u8 r8(u32 a) { u8 v = 0xFF; return reg(0xC0, a, &v, 1) ? 0xFF : v; }
static void w32(u32 a, u32 v) { reg(0x40, a, &v, 4); } static void w16(u32 a, u32 v) { u16 x = (u16)v; reg(0x40, a, &x, 2); } static void w8(u32 a, u32 v) { u8 x = (u8)v; reg(0x40, a, &x, 1); }

static void heal(struct usb_pipe *p) { inside++; usb_pipe_reset(p); inside--; nmoans++; if (++sick > 20) { sick = 0; me.bad = 1; } }
static struct way *door(int k) { return &way[k == WQ_VO || k == WQ_VI ? 1 : k == WQ_BE ? nway == 2 ? 1 : 2 : k == WQ_BK ? nway == 2 ? 0 : 2 : k == WQ_MGMT && nway == 4 ? 3 : 0]; }
static void sum(u32 *t) { u16 x = 0, *h = (u16 *)t; t[7] &= 0xFFFF0000; for (int i = 0; i < 16; i++) x ^= h[i]; t[7] |= x; }        // it drops whatever doesn't add up
// Off they go. As long as the door is free that's one at a time, and when it isn't they share a ride. No more than three may start in the same packet
static void push(struct way *y) {
    int g; if (gone || !D) return; while ((g = usb_reap(y->p, 0)) != USB_EAGAIN) { if (g < 0) { heal(y->p); break; } sick = 0; }
    while (!gone && y->r != y->w && usb_depth(y->p) - usb_inflight(y->p) > 1) {
        u8 *b = usb_txbuf(y->p); u32 at = 0, end = 0, num = 0, same = 0, last = ~0u; int sel = 0; if (!b) return;
        for (; y->r != y->w; num++) {
            u32 *t = (u32 *)(y->b + y->r % DEEP * SLOT), n = y->n[y->r % DEEP]; int s = t[1] >> 8 & 31; if (num && (s != sel || s > 7 || at + n > ROOM)) break;
            if (at / bulk != last) { last = at / bulk; same = 0; } if (same++ == 3) break;
            sum(t); memcpy(b + at, t, n); sel = s; end = at + n; at = (end + 7) & ~7u; y->r++;
        }
        if (num > 1) { u32 *t = (u32 *)b; t[7] |= num << 24; sum(t); }
        if (usb_submit(y->p, 0, end)) return; ntrips++; if (!(end % bulk)) usb_submit(y->p, 0, 0);      // a full last packet needs an empty one behind it
    }
}
static u8 *slot(int k) {
    struct way *y = door(k); if (gone || !D || (!live && k != Q_BCN && k != Q_H2C)) return 0;
    if (k == Q_BCN) { push(y); u8 *b = usb_txbuf(y->p); return b ? b + 48 : 0; }
    if (y->w - y->r >= DEEP) push(y); return y->w - y->r >= DEEP ? 0 : y->b + y->w % DEEP * SLOT + 48;
}
static u8 *mine(int k) { struct way *y = door(k); return y->b + y->w % DEEP * SLOT + 48; }
static void kick(int k, u32 n) {
    struct way *y = door(k); n += 48;
    if (k == Q_BCN) { u8 *b = usb_txbuf(y->p); if (!b) return; sum((u32 *)b); usb_submit(y->p, 0, n % 512 ? n : n + 1); return; }
    y->n[y->w++ % DEEP] = (u16)n; push(y);
}
static void arm(void) { while (!gone && D && usb_inflight(ear) < usb_depth(ear) && !usb_submit(ear, 0, 0)) { } }
static int rings(void) { for (int i = 0; i < nway; i++) if (!way[i].b && !(way[i].b = big_alloc(DEEP * SLOT))) return -ENOMEM; return 0; }
static void rings_reset(void) { if (gone || !D) return; for (int i = 0; i < nway; i++) { struct way *y = &way[i]; y->w = y->r = 0; y->still = 0; while (usb_reap(y->p, 0) >= 0) { } if (usb_inflight(y->p)) { heal(y->p); sick = 0; } } arm(); g_wlirq++; }

static void unpack(u8 *b, u32 n) {
    while (n >= 24) { u32 w = *(u32 *)b, l = 24 + (w >> 16 & 15) * 8 + (w >> 24 & 3) + (w & 0x3FFF); if (!(w & 0x3FFF) || l > n) { odd++; return; } take(b, n); l = (l + 7) & ~7u; if (l >= n) return; b += l; n -= l; }
}
static void poll(void) {
    u8 *b; int g; if (!live || gone || polling) return; polling = 1;
    for (int i = 0; i < 64 && live && !gone && (g = usb_reap(ear, &b)) != USB_EAGAIN; i++) { if (g < 0) { heal(ear); break; } sick = 0; g_wlirq++; unpack(b, (u32)g); if (!gone) usb_submit(ear, 0, 0); }
    if (live) arm(); for (int i = 0; i < nway && live; i++) push(&way[i]); polling = 0;
}
static void on8(u32 a, u32 b); static int stuck(const char *what);
static void bus_init(void) {
    int three = r8(0xFF) == 0x20; w8(0x290, 14 | (three ? 0 : (r8(0xFE11) & 3) == 1 ? 1 : 2) << 4); w16(0x20C, r16(0x20C) | B(9));
    on8(0x10C, 4); w8(0x283, r8(0x283) & 0x7F); w16(0x280, 5 | (three ? 10 : 32) << 8);      // and coming in: collect about 20 KB, but don't wait long for it
}
static void bus_tick(void) { for (int i = 0; i < nway; i++) { struct way *y = &way[i]; if (y->r == y->w || y->r != y->seen) y->still = 0; else if (++y->still > 2) { me.bad = 1; stuck("sending"); } y->seen = y->r; } }
static int bus_tell(char *b, int n) { int k = snprintf(b, (u64)n, "doors=%d\npacket=%u\ntrips=%u\nmoans=%u\n", nway, bulk, ntrips, nmoans); for (int i = 0; i < nway; i++) k += snprintf(b + k, (u64)(n - k), "door%d=%u+%d\n", i, way[i].w - way[i].r, D && !gone ? usb_inflight(way[i].p) : 0); return k; }
#define COEX_NOTE() w8(0xFE08, share ? ef[0xC3] & 0x40 ? 0 : 1 : 5)        // where Bluetooth finds the antenna
