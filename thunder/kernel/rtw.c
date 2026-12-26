// Realtek's RTL8821C, the Wi-Fi card in a lot of PCs. What it wants to hear, and in which order, comes from reading Realtek's
// published driver. The numbers its radio likes are theirs too and live in rtwtab.c. It won't do a thing without its own firmware.
// The same chip also comes on USB sticks. rtwusb.c builds this file a second time for those, with rtwusb.h where the rings are.
#include "wl.h"
#include "rtw.h"
#include "hw.h"
#include "dma.h"
#include "mmio.h"
#include "driver.h"
#include "timeout.h"
int pci_list(struct pci_dev *o, int n);
#define B(n) (1u << (n))
#define FW "/usr/lib/firmware/rtw88/rtw8821c_fw.bin"
static int live, cut, ch = 1, wide, five, joined, looking;
static u8 ef[512]; static int rfe, btg, share, bt; static u32 chp[3]; static u16 bound; static struct wlpeer who;
static struct { int igi, ccklv, cckavg, cckpd, heat, asked, rs, floor, fails; u32 cckfa, ofdmfa; u8 rate, iqk; } dm;
static struct wl me; static char where[40]; static int known;
static void nap(int ms) { sleep_on(0, now_ns() + (u64)ms * 1000000); }
enum { Q_BCN = 5, Q_HI, Q_H2C, NQ };
static u32 nsent[NQ], late, odd; static u16 seq; static int box, nsaid; static u8 said[16]; static void take(u8 *b, u32 room);

#ifdef RTW_USB
#include "rtwusb.h"
#else
static struct pci_dev pd; static volatile void *R; static u32 rsize; static int irqs;
#define NAME "Realtek RTL8821CE"
#define BUS 1
#define THERE (R != 0)
#define PQ 0xC5A0                            // which queue goes through which door, and how much room is behind each
#define PLOW 16
#define PEXTRA 14
#define COEX_NOTE() do { if (rsize > 0xFF1A) w8(0xFF1A, 0); } while (0)
#define bus_init() do { } while (0)
#define bus_tick() do { } while (0)
// A card that's gone reads as all ones, slowly. A few of those in a row and we stop asking
static int gone, ones;
static void missing(void) { if (++ones < 6) return; ones = 0; if (mmio_read32(R, 0xF0) == ~0u) { gone = 1; me.bad = 1; } }
static u32 r32(u32 a) { if (gone) return ~0u; u32 v = mmio_read32(R, a); if (v == ~0u) missing(); else ones = 0; return v; }
static u16 r16(u32 a) { if (gone) return 0xFFFF; u16 v = mmio_read16(R, a); if (v == 0xFFFF) missing(); return v; } static u8 r8(u32 a) { if (gone) return 0xFF; u8 v = mmio_read8(R, a); if (v == 0xFF) missing(); return v; }
static void w32(u32 a, u32 v) { if (!gone) mmio_write32(R, a, v); } static void w16(u32 a, u32 v) { if (!gone) mmio_write16(R, a, (u16)v); } static void w8(u32 a, u32 v) { if (!gone) mmio_write8(R, a, (u8)v); }
#endif
static void on8(u32 a, u32 b) { w8(a, r8(a) | b); } static void off8(u32 a, u32 b) { w8(a, r8(a) & ~b); }
static void on32(u32 a, u32 b) { w32(a, r32(a) | b); } static void off32(u32 a, u32 b) { w32(a, r32(a) & ~b); }
static void m32(u32 a, u32 m, u32 v) { w32(a, (r32(a) & ~m) | (v << __builtin_ctz(m) & m)); }
static void m8(u32 a, u32 m, u32 v) { w8(a, (r8(a) & ~m) | (v << __builtin_ctz(m) & m)); }
static void breathe(void) { static u64 last; if (now_ns() - last > 2000000) { nap(1); last = now_ns(); } }     // long jobs let the others in
static int ready(u32 a, u32 m, u32 want) { for (int i = 0; i < 1000; i++) { if ((r32(a) & m) == want) return 1; if (gone) break; delay_us(10); breathe(); } return 0; }
static int stuck(const char *what) { if (me.away) return -EIO; strlcpy(where, what, 40); kprintf("[wifi] stuck at: %s (cr=%x fw=%x sys=%x)\n", what, r32(0x100), r32(0x80), r32(4)); return -EIO; }

#ifndef RTW_USB
// ---- the rings. Every slot has a buffer of its own for good, so sending is writing into the next one
static const struct { u16 base, num, ix, n; u8 sel; } qr[NQ] = { { 0x330, 0x38A, 0x3AC, 128, 1 }, { 0x328, 0x388, 0x3A8, 256, 0 }, { 0x320, 0x386, 0x3A4, 128, 5 }, { 0x318, 0x384, 0x3A0, 128, 6 },
    { 0x310, 0x380, 0x3B0, 128, 18 }, { 0x308, 0, 0, 1, 16 }, { 0x340, 0x38C, 0x3B8, 128, 17 }, { 0x1320, 0x1328, 0x132C, 128, 19 } };
static struct { struct dma_buf d, b; u32 wp; } q[NQ];
#define NRX 256
#define RXSZ 11478
#define SLOT 2048u
static struct dma_buf rxd; static u8 *rxb[NRX]; static u64 rxp[NRX]; static u32 rp; static u16 rtag;
static u32 slotsz(int k) { return k == Q_BCN ? 8192 : SLOT; }
static int rings(void) {
    for (int k = 0; k < NQ; k++) if (!q[k].d.virt && (dma_alloc(qr[k].n * 16, &q[k].d) || dma_alloc((u64)qr[k].n * slotsz(k), &q[k].b))) return -ENOMEM;
    if (!rxd.virt && dma_alloc(NRX * 8, &rxd)) return -ENOMEM;
    for (int i = 0; i < NRX; i++) if (!rxb[i]) { struct dma_buf b; if (dma_alloc(RXSZ, &b)) return -ENOMEM; rxb[i] = b.virt; rxp[i] = b.phys; }
    return 0;
}
static void rx_arm(u32 i) { u32 *d = (u32 *)rxd.virt + i * 2; d[1] = (u32)rxp[i]; __atomic_store_n(&d[0], RXSZ, __ATOMIC_RELEASE); }
static void rings_reset(void) {
    static const u8 order[] = { Q_H2C, WQ_BK, WQ_BE, WQ_VO, WQ_VI, WQ_MGMT, Q_HI };
    for (u32 i = 0; i < NRX; i++) rx_arm(i);
    on8(0x303, 0xF7); w32(0x308, (u32)q[Q_BCN].d.phys);
    for (u32 i = 0; i < ARRLEN(order); i++) { int k = order[i]; q[k].wp = 0; w16(qr[k].num, qr[k].n); w32(qr[k].base, (u32)q[k].d.phys); }
    rp = 0; w16(0x382, NRX); w32(0x338, (u32)rxd.phys);
    w32(0x39C, 0xFFFFFFFF); on32(0x1330, B(16) | B(8)); on32(0x300, B(20) | B(15)); rtag = 0;
}
static u8 *slot(int k) { if (!live && k != Q_BCN && k != Q_H2C) return 0; u32 hw = k == Q_BCN ? 0 : r32(qr[k].ix) >> 16 & 0xFFF, n = qr[k].n; if (k != Q_BCN && (q[k].wp + 1) % n == hw) return 0; return (u8 *)q[k].b.virt + q[k].wp * slotsz(k) + 48; }
// the 48 bytes in front of a frame are already filled in when this runs
static void kick(int k, u32 n) {
    u32 w = q[k].wp, a = (u32)q[k].b.phys + w * slotsz(k), *d = (u32 *)q[k].d.virt + w * 4;
    d[0] = 48 | ((n + 47) / 128 + 1) << 16 | (k == Q_BCN ? B(31) : 0); d[1] = a; d[2] = n; d[3] = a + 48; __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (k == Q_BCN) on8(0x383, B(4)); else { q[k].wp = (w + 1) % qr[k].n; w16(qr[k].ix, q[k].wp); }
}
static u8 *mine(int k) { return (u8 *)q[k].b.virt + q[k].wp * slotsz(k) + 48; }        // the one slot() gave out
static void rtw_irq(struct registers *r) { (void)r; irqs++; g_wlirq++; w32(0xB0, 0); }
static void reach(int on) { u16 c = pci_read16(&pd, 4); pci_write16(&pd, 4, on ? c | 6 : c & ~4); }     // may it touch our memory
#endif
static void send(int k, u32 n, int tid, int how) {
    u8 *f = mine(k); u32 *t = (u32 *)(f - 48); memset(t, 0, 48);
    int mg = k == WQ_MGMT; u16 sq = (u16)((f[22] | f[23] << 8) >> 4);
    t[0] = n | 48 << 16 | (f[0 + 4] & 1 ? B(24) : 0) | B(26) | (mg ? B(31) : 0); t[1] = (u32)(mg ? 18 : tid) << 8;
    if (mg || how & WF_SAFE) { t[1] |= (five ? 7u : 8u) << 16; t[3] = B(8) | B(10); t[4] = five ? 4 : 0; }
    else {
        int top = who.vht ? R_VHT + 31 - __builtin_clz(who.vht) : who.mcs ? R_HT + 31 - __builtin_clz(who.mcs) : 31 - __builtin_clz(who.rates | 1);
        t[1] |= (u32)(who.vht ? five ? 10 : 11 : who.mcs ? five ? 5 : who.wide ? 1 : 3 : five ? 7 : who.rates & 0xFF0 ? 6 : 8) << 16; t[4] = (u32)top; t[5] = (u32)who.wide << 5;
        if (how & WF_AGG) { t[2] = B(12) | (u32)who.density << 20; t[3] = (how >> 8 ? (u32)how >> 8 & 31 : 31) << 17; }
    }
    if (how & WF_RTS) { t[3] |= B(12); t[4] |= 8 << 24; t[5] |= B(12); }
    if (mg) t[8] = B(15); else t[9] = (u32)sq << 12; nsent[k]++; kick(k, n);
}

// ---- talking to the firmware: short notes go into one of four boxes, longer ones onto a ring
static void h2c(u32 a, u32 b) {
    for (int i = 0; i < 30 && r8(0x1CC) >> box & 1; i++) { delay_us(100); breathe(); }
    if (r8(0x1CC) >> box & 1) { if (++dm.fails == 5) { me.bad = 1; stuck("the firmware stopped answering"); } return; }
    dm.fails = 0; w32(0x1F0 + 4 * (u32)box, b); w32(0x1D0 + 4 * (u32)box, a); box = (box + 1) & 3;
}
static void h2cpkt(u32 sub, u32 len, u32 a, u32 b) {
    u8 *f = slot(Q_H2C); if (!f) { me.bad = 1; return; } memset(f - 48, 0, 80); u32 *p = (u32 *)f, *t = (u32 *)(f - 48); (void)b;
    p[0] = 1 | 0xFF << 8 | sub << 16; p[1] = len | (u32)seq++ << 16; p[2] = a; p[3] = b; t[0] = 32; t[1] = 19 << 8; kick(Q_H2C, 32);
}

// ---- power
struct step { u16 a; u8 m, v, w; };          // w: wait for it instead
#ifdef RTW_USB
static const struct step pon[] = { { 0x4A, 1, 0, 0 }, { 5, 0x98, 0, 0 }, { 0x20, 1, 1, 0 }, { 0, 0x20, 0, 0 }, { 5, 0x1C, 0, 0 }, { 6, 2, 2, 1 }, { 6, 1, 1, 0 }, { 5, 0x80, 0, 0 }, { 5, 0x18, 0, 0 }, { 0x10C3, 1, 1, 0 }, { 5, 1, 1, 0 }, { 5, 1, 0, 1 }, { 0x20, 8, 8, 0 }, { 0x7C, 2, 0, 0 } };
static const struct step poff[] = { { 0x93, 0xFF, 0xC4, 0 }, { 0x1F, 0xFF, 0, 0 }, { 0x49, 2, 0, 0 }, { 6, 1, 1, 0 }, { 2, 2, 0, 0 }, { 0x10C3, 1, 0, 0 }, { 5, 2, 2, 0 }, { 5, 2, 0, 1 }, { 0x20, 8, 0, 0 }, { 0, 0x20, 0x20, 0 }, { 7, 0xFF, 0x20, 0 }, { 0x67, 0x20, 0, 0 }, { 0x4A, 1, 0, 0 }, { 0x81, 0xC0, 0, 0 }, { 5, 0x18, 8, 0 }, { 0x90, 2, 0, 0 } };
#define RPWM 0xFE58
#define ASLEEP() (r8(0x100) == 0xEA || r8(0xF5) & 1)
#else
static const struct step pon[] = { { 5, 0x98, 0, 0 }, { 0x300, 0xFF, 0, 0 }, { 0x301, 0xFF, 0, 0 }, { 5, 0x1C, 0, 0 }, { 0x75, 1, 1, 0 }, { 6, 2, 2, 1 }, { 0x75, 1, 0, 0 }, { 6, 1, 1, 0 }, { 5, 0x80, 0, 0 }, { 5, 0x18, 0, 0 }, { 5, 1, 1, 0 }, { 5, 1, 0, 1 },
    { 0x20, 8, 8, 0 }, { 0x74, 0x20, 0x20, 0 }, { 0x22, 2, 0, 0 }, { 0x62, 0xE0, 0xE0, 0 }, { 0x61, 0xE0, 0, 0 }, { 0x7C, 2, 0, 0 } };
static const struct step poff[] = { { 0x93, 8, 0, 0 }, { 0x1F, 0xFF, 0, 0 }, { 0x49, 2, 0, 0 }, { 6, 1, 1, 0 }, { 2, 2, 0, 0 }, { 5, 2, 2, 0 }, { 5, 2, 0, 1 }, { 0x20, 8, 0, 0 }, { 0x67, 0x20, 0, 0 }, { 5, 4, 4, 0 }, { 0x81, 0xC0, 0, 0 }, { 0x90, 2, 0, 0 } };
#define RPWM 0x3D9
#define ASLEEP() (r8(0x100) == 0xEA)
#endif
static int saw(u32 a, u8 m, u8 v) { for (int i = 0; i < 2000; i++) { if ((r8(a) & m) == v) return 1; if (gone) break; delay_us(10); breathe(); } return 0; }
static int walk(const struct step *s, int n) {
    for (; n--; s++) if (!s->w) w8(s->a, (r8(s->a) & ~s->m) | s->v); else if (!saw(s->a, s->m, s->v)) { on8(4, 8); off8(4, 8); if (!saw(s->a, s->m, s->v)) return -1; }
    return 0;
}
static void pre(void) {
    w8(0x1C, 0); if (BUS == 1) on32(0x74, B(8)); else if (r8(0xFF) == 0x20) on8(0xFE5B, 16); on32(0x64, B(29) | B(28)); off32(0x4C, B(25) | B(26)); on32(0x40, B(2)); off8(2, 3); off8(0x1F, 7); off32(0xEC, B(24) | B(25) | B(26));
}
static int power(int on) {                   // 1: it already was
    u8 w = r8(RPWM); if (r16(0x80) == 0xC078) w8(RPWM, (w ^ 0x80) & 0x80);
    if (!ASLEEP() == on) return 1; if (!on) return walk(poff, ARRLEN(poff)); if (walk(pon, ARRLEN(pon))) return -1; if (BUS == 2) off8(0xF5, 1); return 0;
}
static int power_on(void) {
    pre(); int r = power(1); if (r == 1) { power(0); pre(); r = power(1); } if (r) return stuck("power on");
    on32(0x1080, BUS == 1 ? B(16) | B(8) : B(16)); on8(3, 0xD8); w8(0x1103, (r8(0x1103) & 0xF0) | 0x0C); u32 v = r32(0x80); if (v & B(20)) { w32(0x80, v & ~B(20)); off32(0x40, B(19)); } kprintf("[wifi] powered up (cr=%x fw=%x)\n", r32(0x100), r32(0x80)); return 0;
}

// ---- the firmware. It goes in through the queue meant for beacons, 4 KB at a time
static int lte_r(u32 a, u32 *v) { if (!ready(0x1700, B(29), B(29))) return 0; w32(0x1700, 0x800F0000 | a); *v = r32(0x1708); return 1; }
static int lte_w(u32 a, u32 v) { if (!ready(0x1700, B(29), B(29))) return 0; w32(0x1704, v); w32(0x1700, 0xC00F0000 | a); return 1; }
static int page(u32 pg, const u8 *p, u32 n) {
    u8 bc = r8(0x550), c1, tq; w16(0x204, (pg & 0xFFF) | B(15)); c1 = r8(0x101); w8(0x101, c1 | 1); w8(0x550, (bc & ~8u) | 16); tq = r8(0x422); w8(0x422, tq & ~0x40u);
    u8 *f = slot(Q_BCN); if (!f) return 0; u32 *t = (u32 *)(f - 48); memset(t, 0, 48); memcpy(f, p, n); t[0] = n | 48 << 16 | (p[4] & 1 ? B(24) : 0) | B(26) | B(31); t[1] = 16 << 8 | 7 << 16; t[3] = B(8) | B(10); t[4] = 4; t[8] = B(15);
    kick(Q_BCN, n); int ok = ready(0x204, B(15), B(15)); w16(0x204, bound | B(15)); w8(0x550, bc); w8(0x422, tq); w8(0x101, c1); return ok;
}
static int part(const u8 *p, u32 to, u32 n) {
    on32(0x1208, B(25));
    for (u32 at = 0; at < n; at += 4096) {
        u32 k = MIN(n - at, 4096u); if (!page(0, p + at, k)) return stuck("handing over the firmware"); if (!ready(0x1208, B(31), 0)) return stuck("copying the firmware");
        w32(0x1200, 0x18780000 + 48); w32(0x1204, to + at); w32(0x1208, B(31) | B(29) | k | (at ? B(24) : 0)); if (!ready(0x1208, B(31), 0)) return stuck("copying the firmware"); breathe();
    }
    u8 c = r8(0x80), hi = to >= 0x200000 ? 0x20 : 8; if (r32(0x1208) & B(27)) { w8(0x80, (c | hi) & ~(hi * 2u)); return stuck("the firmware's checksum"); } w8(0x80, c | hi * 3u); return 0;
}
static u8 *fw;
static int fw_read(void) {
    if (fw) return 0; struct file *f = file_open(0, FW, 0, 0); if (IS_ERR(f)) { strlcpy(where, "the firmware file is missing", 40); kprintf("[wifi] no %s\n", FW); return -ENOENT; }
    fw = kmalloc(1 << 18); long n = fw ? file_kread(f, 0, fw, 1 << 18) : -ENOMEM; file_put(f); u32 *h = (u32 *)fw;
    if (n < 64 || (u64)n != 64ull + h[9] + h[12] + 16 + (fw[0x18] & 16 ? h[13] + 8 : 0)) { kfree(fw); fw = 0; strlcpy(where, "the firmware file is damaged", 40); kprintf("[wifi] %s\n", where); return -EINVAL; } return 0;
}
static int fw_load(void) {
    u32 lte, *h = (u32 *)fw; if (!lte_r(0x38, &lte)) return stuck("the antenna switch");
    off8(3, 4); off8(0x1D, 1);
    u8 pq = r8(0x10D); w8(0x10D, 0xC0); u8 cr = r8(0x100); w8(0x100, 5); w32(0x1330, B(31)); u16 hq = r16(0x230); u32 rq = r32(0x22C) | B(31); w16(0x230, 0x200); w32(0x22C, rq); u8 bc = r8(0x550); w8(0x550, (bc & ~8u) | 16);
    off8(0x1082, 1); off8(9, 0x40); on8(0x1082, 1); on8(9, 0x40); w16(0x80, (r16(0x80) & 0x3800) | 1);
    u8 *p = fw + 64; int r = part(p, h[8] & ~B(31), h[9] + 8); p += h[9] + 8; if (!r) r = part(p, h[15] & ~B(31), h[12] + 8); p += h[12] + 8; if (!r && fw[0x18] & 16) r = part(p, h[14] & ~B(31), h[13] + 8);
    if (!r) {
        w8(0x10D, pq); w8(0x100, cr); w32(0x1330, B(31)); w16(0x230, hq); w32(0x22C, rq); w8(0x550, bc);
        w32(0x210, B(2)); u16 c = r16(0x80); if ((c & 0x50) == 0x50) w16(0x80, (c | B(14)) & ~1u);
        on8(0x1D, 1); on8(3, 4); if (!lte_w(0x38, lte)) return stuck("the antenna switch");
        for (int i = 0; i < 200 && !gone && (r16(0x80) & 0xCFFF) != 0xC078; i++) nap(1);
        if ((r16(0x80) & 0xCFFF) != 0xC078) r = stuck("starting the firmware");
    }
    if (r) { off8(0x80, 1); on8(3, 4); return r; }
    kprintf("[wifi] firmware runs (%x)\n", r32(0x80)); rings_reset(); box = 0; seq = 0; h2c(0xD1 | B(8), 0); return 0;
}

// ---- what the factory burned in: its address, how loud it may be, what's soldered on
static int efuse(void) {
    u8 *p = kmalloc(514); memset(ef, 0xFF, 512);
    m32(0x34, 0x300, 0); off8(0x37, 0x80); u32 c = r32(0x30);
    for (u32 a = 0; a < 512; a++) {
        c = (c & ~0x3FFFFu) | a << 8; w32(0x30, c & ~B(31)); int i = 0; while (!((c = r32(0x30)) & B(31))) { if (++i > 50000 || gone) { kfree(p); return stuck("reading its settings"); } delay_us(1); if (!(i & 63)) breathe(); } p[a] = (u8)c; if (!(a & 15)) breathe();
    }
    p[512] = p[513] = 0xFF;
    for (u32 i = 0; i < 416;) {
        u8 h = p[i], h2 = p[i + 1], en = h & 15; u32 blk = h >> 4; if (h == 0xFF || ((h & 31) == 15 && h2 == 0xFF)) break; i++; if ((h & 31) == 15) { blk = (h2 & 0xF0) >> 1 | h >> 5; en = h2 & 15; i++; }
        for (u32 k = 0; k < 4; k++) if (!(en >> k & 1)) { u32 to = blk * 8 + k * 2; if (i + 1 > 416 || to + 1 > 512) { kfree(p); return stuck("making sense of its settings"); } ef[to] = p[i]; ef[to + 1] = p[i + 1]; i += 2; }
    }
    kfree(p); rfe = ef[0xCA] & 31; btg = rfe == 2 || rfe == 4 || rfe == 7 || rfe == 10 || rfe == 12 || rfe == 15; share = ef[0xC3] & 1; bt = (ef[0xC1] & 0xE0) == 0x20;
    memcpy(me.mac, ef + (BUS == 1 ? 0xD0 : 0x107), 6); u8 any = 0; for (int i = 0; i < 6; i++) any |= me.mac[i]; if (me.mac[0] & 1 || !any) { krand_bytes(me.mac, 6); me.mac[0] = (me.mac[0] & ~1u) | 2; kprintf("[wifi] the card has no address of its own, made one up\n"); }
    char hx[2 * 42 + 1]; for (int b = 0; b < 2; b++) { for (int i = 0; i < 42; i++) snprintf(hx + i * 2, 3, "%02x", ef[0x10 + b * 42 + i]); kprintf("[wifi] factory loudness %d: %s\n", b, hx); }      // everything but its address
    for (int i = 0; i < 24; i++) snprintf(hx + i * 2, 3, "%02x", ef[0xB8 + i]); kprintf("[wifi] factory options: %s\n", hx);
    if (rfe != 0 && rfe != 2 && rfe != 4 && rfe != 6) kprintf("[wifi] board type %d is a new one on me, trying anyway\n", rfe);
    return 0;
}

// ---- the packet side
static int mac_init(void) {
    w16(0x10C, PQ); w8(0x100, 0); w8(0x100, 0xFF); w32(0x1330, B(31));
    bound = 460; w16(0x230, 16); w16(0x234, PLOW); w16(0x238, 16); w16(0x23C, PEXTRA); w16(0x240, 460 - 16 - PLOW - 16 - PEXTRA - 1); on32(0x22C, B(31)); w16(0x204, bound); on8(0x422, 0x10); w16(0x424, bound); w16(0x206, bound); w16(0x456, bound);
    w32(0x11C, 16127); if (BUS == 2) { m8(0x208, 0xF0, 3); w8(0x20B, 3); on8(0x20D, 2); } on8(0x208, 1); if (!ready(0x208, 1, 0)) return stuck("setting up its memory"); w8(0x103, 0);
    w32(0x244, (r32(0x244) & 0xFFFC0000) | 64000); w32(0x24C, (r32(0x24C) & 0xFFFC0000) | 64000); w32(0x248, (r32(0x248) & 0xFFFC0000) | 65024); w8(0x254, (r8(0x254) & 0xFC) | 1); w8(0x254, (r8(0x254) & 0xFB) | 4); on8(0x20D, 0x80);
    u32 a = r32(0x10D4) & 0x3FFFF, b = r32(0x10D0) & 0x3FFFF; if ((a >= b ? 1024 - (a - b) : b - a) != 1024) return stuck("the firmware's mailbox");
    w8(0x455, 0x70); on8(0x45E, 4); w8(0x4E5, 0xE4); w8(0x4E6, 9); w32(0x4C8, 0x202008FF); w16(0x4CE, 0x801); w8(0x1448, 6); w8(0x144A, 6); w8(0x144C, 6); w8(0x144E, 6); on8(0x480, 0x20);
    off8(0x5B4, 0x70); w16(0x522, 0); w8(0x51B, 9); w8(0x512, 0x19); w32(0x514, 0x10100E0A); w16(0x502, 0x186); w16(0x506, 0x3BC); w32(0x544, 0x1B0005); w16(0x55E, 0x3030); on8(0x550, 8); w32(0x540, 0x6404); w8(0x558, 4); w8(0x559, 2); off8(0x521, 0x10);
    w32(0x6A0, 0x0FFFFFFF); w16(0x6A4, 0xFFFF); w32(0x608, 0xE400220E); w8(0x60C, 24); w8(0x606, 0x30); w8(0x605, 0x30); w8(0x639, 0x40); on8(0x66C, 2); on8(0x718, 0x40); w32(0x7D8, 0xB0810041); w8(0x7D4, 0x98);
    w8(0x60F, 4); w8(0x115, (r8(0x115) & 0xF0) | 15); on32(0x608, B(28)); off32(0x7D4, B(8) | B(9)); return 0;
}

// ---- the radio side
static u32 rf_r(u32 a) { return r32(0x2800 + (a & 0xFF) * 4) & 0xFFFFF; }
static void rf_w(u32 a, u32 m, u32 v) { if (m != 0xFFFFF) v = (rf_r(a) & ~m) | (v << __builtin_ctz(m) & m); w32(0xC90, ((a & 0xFF) << 20 | (v & 0xFFFFF)) & 0x0FFFFFFF); delay_us(13); }
// The tables have ifs in them, about which board this is
static void table(int kind, const u32 *t, u32 n) {
    u32 is = 0; int hit = 1, had = 0, kc = cut ? cut : 15, kp = ef[0xCA] >> 5 & 1 ? 1 : 15;
    for (u32 i = 0; i < n && !gone; i += 2) {
        u32 a = t[i], v = t[i + 1];
        if (a >> 31) { u32 br = a >> 28 & 3; if (br == 3) { hit = 1; had = 0; } else if (br == 2) hit = !had; else is = a; continue; }
        if (a >> 30) { int c = is >> 24 & 15, p = is >> 12 & 15, f = is >> 8 & 15; hit = !had && (!c || c == kc) && (!p || p == kp) && (!f || f == BUS) && (int)(is & 0xFF) == rfe; had |= hit; continue; }
        if (!hit) continue;
        if (kind == 0) w8(a, v);
        else if (kind == 1) { if (a == 0xFE) nap(50); else if (a == 0xFD) nap(5); else if (a == 0xFC) nap(1); else if (a == 0xFB) delay_us(50); else if (a == 0xFA) delay_us(5); else if (a == 0xF9) delay_us(1); else w32(a, v); }
        else if (a == 0xFFE) nap(50); else if (a == 0xFE) delay_us(100); else { rf_w(a, 0xFFFFF, v); delay_us(1); }
        if (kind != 1 || !(i & 63)) breathe();
    }
}
static void radio_init(void) {
    u8 v = r8(2) | (BUS == 1 ? 0x40 : 4); w8(2, v); w8(2, v | 3); w8(2, v & ~3u); w8(2, v | 3); w8(0x1F, 7); delay_us(10); w8(0xEF, 7); delay_us(10); off32(0x808, B(28) | B(29));
    table(0, rtw_t_mac, rtw_t_mac_n); table(1, rtw_t_bb, rtw_t_bb_n); table(1, rtw_t_agc, rtw_t_agc_n); if (rfe == 2 || rfe == 4) table(1, rtw_t_agc_btg, rtw_t_agc_btg_n); table(2, rtw_t_rf_a, rtw_t_rf_a_n);
    u32 x = ef[0xB9] == 0xFF ? 0 : ef[0xB9] & 0x3F; m32(0x24, 0x7E000000, x); m32(0x28, 0x7E, x); off32(0xA2C, B(18) | B(22)); on32(0x808, B(28) | B(29));
    chp[0] = r32(0xA24); chp[1] = r32(0xA28); chp[2] = r32(0xAAC); dm.igi = r32(0xC50) & 0x7F; dm.ccklv = 0; dm.cckavg = -1; dm.cckpd = r8(0xAAA) & 31;
    // nobody here steers beams, but it wants to be told so
    u32 mu = r32(0x14C0); mu = ((mu | B(16)) & ~0xF0BFu) | 0xA000; w32(0x14C0, mu);
    w8(0x167C, 0x70); w16(0x1680, 0); on32(0x42C, B(30)); w8(0x45F, 0x10); m32(0x6DC, 0x3F000000, 4); w32(0x1C94, 0xAFFFAFFF);
}

// ---- who gets the antenna. Bluetooth sits on the same chip, and nobody here talks to it, so: Wi-Fi does
static int antsw = -1;
static void ant_switch(int pos) {            // 0 Bluetooth, 1 Wi-Fi at 2.4 GHz, 2 Wi-Fi at 5 GHz
    if (rfe == 5 || rfe == 6 || rfe == 13 || rfe == 14) return; if (antsw == pos) return; antsw = pos;
    int inv = rfe == 3 || rfe == 4 || rfe == 11 || rfe == 12, v = pos == 1 ? 2 : 1; if (inv) v = 3 - v;
    if (btg) v = inv ? 2 : rfe == 2 || rfe == 4 ? 2 : 3;
    off32(0x4C, B(23)); on32(0x4C, B(24)); w8(0xCB4, 0x77); m32(0xCB4, 0xF0000000, (u32)v); on8(0x67, 0x20); on8(0x67, 0x10);
}
static void grant(u32 bits, u32 v) { u32 x; if (lte_r(0x38, &x)) lte_w(0x38, (x & ~bits) | (v << __builtin_ctz(bits) & bits)); }
static void antenna(void) { grant(0xC000, five ? 0 : 1); grant(0x0C00, five ? 0 : 1); grant(0x3000, 3); grant(0x0300, 3); on8(0x73, 4); ant_switch(five ? 2 : 1); }
static void coex_table(u32 a, u32 b) { w32(0x6C0, a); w32(0x6C4, b); w32(0x6C8, 0xF0FFFFFF); }
static void coex_init(void) {
    on8(2, 3); antsw = -1; off8(0x73, 4); ant_switch(0); coex_table(0x55555555, 0x55555555); COEX_NOTE();
    off32(0x64, B(20)); off32(0x64, B(24)); off32(0x40, B(19)); off32(0x64, B(15)); off32(0x70, B(18)); off32(0x70, B(27)); h2c(0x69 | 12 << 8 | 1 << 16, 0);
    on8(0x550, 8); on8(0x550, 8); m8(0x790, 0x3F, 5); w8(0x778, 1); on32(0x40, B(5)); on32(0x40, B(9)); on8(0x4C6, 0x10); off8(0x4C6, 0x20); w16(0x762, r16(0x762) | B(12)); m8(0x6CF, 8, 1);
    m8(0x6CC, 8, 1); m8(0x6CC, 16, 1); m8(0x6CF, 8, 1); antenna(); w16(0xAA, 0x8003); coex_table(0x55555555, 0x55555555); h2c(0x60, 0);
}

// ---- how loud. The factory measured this card, the table says how much louder slow rates may be, and the law says stop
static int s4(int v) { return (v & 15) - (v & 8 ? 16 : 0); }
static int group(int c, int cck) {
    if (c < 15) return c < 3 ? 0 : c < 6 ? 1 : c < 9 ? 2 : c < 12 ? 3 : c == 14 && cck ? 5 : 4;
    static const u8 top[] = { 42, 50, 58, 64, 106, 114, 122, 130, 138, 144, 155, 161, 171 }; int g = 0; while (g < 13 && c > top[g]) g++; return g;
}
static int limit(int sec, int c, int w) { if (c < 15) return rtw_lim2[w][sec][c - 1]; for (int i = 0; i < 49; i++) if (rtw_ch5[i] == c) return rtw_lim5[w][sec][i]; return 63; }
static void loudness(void) {
    int main = ch, c40 = ch, c80 = ch; if (wide == 1) c40 = ch; else if (wide == 2) c40 = who.side == 1 || who.side == 3 ? ch + 4 : ch - 4;
    if (wide) main = who.side == 1 ? ch + 2 : who.side == 2 ? ch - 2 : who.side == 3 ? ch + 6 : ch - 6;
    static const u8 first[4] = { 0, 4, R_HT, R_VHT }, count[4] = { 4, 8, 8, 10 }; u32 word = 0; const u8 *p = ef + 0x10 + (!five && (rfe == 2 || rfe == 4) ? 42 : 0);
    for (int s = five; s < 4; s++) for (int i = 0; i < count[s]; i++) {
        int r = first[s] + i, g = group(ch, !s), v, l = 63, top = s < 2 ? 0 : s == 2 ? MIN(wide, 1) : wide;
        if (!five) { v = !s ? p[g] : p[6 + g]; if (s == 1) v += s4(p[11]); if (s > 1 && !wide) v += s4(p[11] >> 4); }
        else { v = p[18 + g]; if (s < 2) v += s4(p[32]); else if (!wide) v += s4(p[32] >> 4); else if (wide == 2) v = (p[18 + g] + p[19 + g]) / 2 + s4(p[38] >> 4); }
        for (int w = 0; w <= top; w++) l = MIN(l, limit(s, w == 0 ? main : w == 1 ? c40 : c80, w)); l = MIN(l, (int)rtw_by[five][r]); v = (v & 0xFF) + l; v &= 0xFF; if (v > 63) v = 63;
        word |= (u32)v << (r & 3) * 8; if ((r & 3) == 3 || r == R_VHT + 9) { w32(0x1D00 + (u32)(r & 0xFC), word); word = 0; }
    }
}

// ---- tuning in. c is the middle of the channel, side says where in it the main 20 MHz are
static int chan(int c, int w, int side, int quick) {
    if (me.bad) return -EIO; ch = c; wide = w; who.side = (u8)side; five = c > 14;
    if (!five) {
        m32(0x808, B(28), 1); m32(0x454, B(7), 0); m32(0xA80, B(18), 0); m32(0x814, 0xFC00, 15); m32(0xC1C, 0xF00, 0); m32(0x860, 0x1FFE0000, 0x96A);
        w32(0xA24, c == 14 ? 0xB81C : chp[0]); m32(0xA28, 0xFFFF, c == 14 ? 0 : chp[1] & 0xFFFF); w32(0xAAC, c == 14 ? 0x3667 : chp[2]);
    } else {
        m32(0xA80, B(18), 1); m32(0x454, B(7), 1); m32(0x808, B(28), 0); m32(0x814, 0xFC00, 15); m32(0xC1C, 0xF00, c <= 64 ? 1 : c <= 144 ? 2 : 3); m32(0x860, 0x1FFE0000, c <= 48 ? 0x494 : c <= 64 ? 0x453 : c <= 116 ? 0x452 : 0x412);
    }
    u32 v; if (w == 1) { if (side == 1) on32(0xA00, 16); else off32(0xA00, 16); }
    v = r32(0x8AC); v = w == 0 ? (v & 0xFFCFFC00) | 0x10010000 : w == 1 ? (v & 0xFF3FF300) | 0x20020001 | (u32)side << 2 : (v & 0xFCFFCF00) | 0x40040002 | (u32)side << 2; w32(0x8AC, v); m32(0x8C4, B(30), 1);
    static const u16 sw[] = { 0x200, 0x16A, 0x101, 0xB6 }; int s = ef[five ? 0xC7 : 0xC6]; if (s == 0xFF || s > 9) s = 0; m32(0xC1C, 0xFFE00000, sw[s / 3]);
    w8(0x483, (u32)side | (w == 2 ? side == 1 || side == 3 ? 9u : 10u : 0) << 4); v = r32(0x668) & ~(B(7) | B(8)); w32(0x668, v | (w == 2 ? B(8) : w == 1 ? B(7) : 0)); w32(0x24, r32(0x24) & ~(B(20) | B(21))); w8(0x55C, 80); w8(0x638, 80); w8(0x454, (r8(0x454) & 0x7F) | (five ? 0x80 : 0));
    u32 f = (rf_r(0x18) & ~(B(16) | B(9) | B(8) | 0xFFu | B(18) | B(17) | B(11) | B(10))) | (five ? B(16) | B(8) : 0) | (u32)c | (c >= 100 && c <= 140 ? B(17) : c > 140 ? B(18) : 0) | (w == 0 ? B(11) | B(10) : w == 1 ? B(11) : B(10));
    on32(0x1080, B(16)); on32(0, B(26)); v = r32(0xCB8);
    if (!five && btg) { v = (v | B(16)) & ~(B(18) | B(20) | B(22) | B(21) | B(23)); m32(0xA84, 0xFF0000, 0x0E); m32(0xA80, 0xFFFF, 0xFC84); }
    else if (!five) { v = (v | B(20) | B(22) | B(21)) & ~(B(16) | B(18) | B(23)); m32(0xA84, 0xFF0000, 0x12); m32(0xA80, 0xFFFF, 0x7532); }
    else v = (v | B(20) | B(22) | B(23)) & ~(B(16) | B(18) | B(21));
    w32(0xCB8, v); rf_w(0xDF, B(6), !five); if (!five) rf_w(0x64, 15, 15); rf_w(0x18, 0xFFFFF, f); rf_w(0xB8, B(19), 0); rf_w(0xB8, B(19), 1);
    m32(0x948, 0x30000000, 2); m32(0x94C, 0x30000000, w == 2 ? 1 : 2); m32(0xC20, B(31), w == 0); m32(0x8F0, B(31), w == 2);
    antenna(); loudness(); (void)quick; return 0;
}
static int tune(void) {                      // the firmware listens to itself and corrects what it hears
    h2cpkt(0x0E, 9, joined ? 2 : 0, 0); int i = 0; for (; i < 60 && !gone && rf_r(8) != 0xABCDE; i++) nap(i < 10 ? 5 : 20);
    rf_w(8, 0xFFFFF, 0); dm.iqk = i < 60 ? (u8)r32(0x1BF0) : 0xEE; if (i < 60) kprintf("[wifi] tuned for channel %d, result %x after %d looks\n", ch, dm.iqk, i); if (i == 60) { kprintf("[wifi] channel %d: the self-tuning never finished\n", ch); return -EIO; } return 0;
}

// ---- up and down
static int up(int full) {
    rings_reset(); int r = power_on(); if (r) return r; if (!full) w8(0x1A0, 0xFD); r = fw_load(); if (r) return r;
    if (!full) {
        r = efuse(); if (r) return r; if (r8(0x1A0) != 0x19) kprintf("[wifi] no word from the firmware about what the card can do (%x)\n", r8(0x1A0)); w8(0x1A0, 0); rings_reset(); power(0); return 0;
    }
    r = mac_init(); if (r) return r; bus_init(); radio_init(); if (gone) return stuck("setting up the radio"); live = 1; kprintf("[wifi] radio set up (rf0=%x rf18=%x agc=%x)\n", rf_r(0), rf_r(0x18), r32(0xC50));
    h2cpkt(0x0D, 12, 48 << 16, 0); h2cpkt(0x11, 16, (u32)rfe | 4 << 8 | (u32)cut << 16 | 1u << 24 | 1u << 28, 0); coex_init();
    w32(0x608, 0xF010400E); w32(0x620, ~0u); w32(0x624, ~0u); w32(0x610, *(u32 *)me.mac); w16(0x614, *(u16 *)(me.mac + 4)); m32(0x100, 0x30000, 0); w8(0x550, 8); if (BUS == 1) { w32(0xB4, ~0u); w32(0xB0, B(0) | B(10)); } return 0;
}
static void stop(void) { if (!THERE) return; live = 0; joined = 0; w32(0xB0, 0); w32(0xB8, 0); w32(0x10B8, 0); rings_reset(); power(0); reach(0); }
static int start(void) {
    if (!THERE) return -ENODEV; where[0] = 0; me.bad = 0; gone = ones = 0; dm.fails = 0; joined = looking = 0; int r = rings(); if (r) return r; r = fw_read(); if (r) return r; u64 t = now_ns(); reach(1);
    u32 v = r32(0xF0); if (v == ~0u) { gone = 1; reach(0); return stuck("saying hello, the card isn't there"); } cut = v >> 12 & 15; five = 0;
    if (!known) { r = up(0); if (r) { stop(); return r; } known = 1; }
    r = up(1); if (r) { stop(); return r; } breathe(); chan(1, 0, 0, 1); if (me.bad) { stop(); return -EIO; }
    kprintf("[wifi] RTL8821C rev %c%s, board type %d, firmware %u.%u.%u, up in %lu ms, %s\n", 'A' + cut, v >> 23 & 1 ? " (test chip)" : "", rfe, fw[4] | fw[5] << 8, fw[6], fw[7], (now_ns() - t) / 1000000, bt ? "Bluetooth on board" : "no Bluetooth"); return 0;
}

// ---- on a network
static void gain(int v) { m32(0xC50, 0x7F, (u32)v); }
static void addr(u32 a, const u8 *m) { w32(a, m[0] | m[1] << 8 | m[2] << 16 | (u32)m[3] << 24); w16(a + 4, m[4] | m[5] << 8); }
static void filter(void) { w32(0x608, 0xF010400E | (joined && !looking ? B(7) : 0)); }
static void scan(int on) { looking = on; filter(); gain(on ? 0x1C : dm.igi); }
static void rates(int fresh) {
    u32 m = who.rates & 0xFFF, id = five ? 7 : 6; if (!five && m & 0xFF0) m &= 0xFF5; else if (!five) id = 8; if (who.mcs || who.vht) m &= five ? 0x30 : 0x15;
    if (who.vht) { m = (m & 0x10) | (u32)who.vht << 12; id = five ? 10 : 11; } else if (who.mcs) { m |= (u32)who.mcs << 12; id = five ? 5 : who.wide ? 1 : 3; }
    static const u16 no[] = { 0, 0xF, 0x101F, 0x303F, 0x707F, 0xF0FF, 0xF0FF }; u32 far = id == 8 ? m : m & ~(u32)no[dm.floor]; if (!(far >> 12)) far |= m & ~0xFFFu; m = far ? far : m;   // close by, slow rates only waste air
    h2c(0x40 | id << 16 | (who.sgi ? B(23) : 0) | (u32)who.wide << 24 | (who.vht ? B(28) : 0) | B(30) | (fresh ? 0 : B(27)), m);
}
static void aim(const struct wlpeer *p) {     // about to say hello to this one
    who = *p; addr(0x618, p->mac); for (int i = 0; i < 4; i++) w32(0x500 + (u32)i * 4, p->edca[i]); w32(0x440, five ? 0x150 : 0x15F); dm.floor = 0; dm.rate = 0x7F; h2c(1 | B(8), 0); rates(1);
}
static void join(const struct wlpeer *p) {
    if (!p) { joined = 0; static const u8 none[6]; m32(0x100, 0x30000, 0); addr(0x618, none); m32(0x6A8, 0x7FF, 0); h2c(1, 0); filter(); return; }
    who = *p; joined = 1; addr(0x618, p->mac); m32(0x100, 0x30000, 2); m32(0x6A8, 0x7FF, p->aid); w8(0x51B, p->slow ? 20 : 9); for (int i = 0; i < 4; i++) w32(0x500 + (u32)i * 4, p->edca[i]);
    h2c(0x2C, 0); rates(1); filter();
}
// Every two seconds: turn the gain down when it hears ghosts, up when it's quiet
static void tick(int dbm) {
    if (r32(0x100) == ~0u) { me.bad = 1; stuck("the card fell off the bus"); return; } bus_tick();
    int rs = dbm < -100 ? 0 : dbm > 0 ? 100 : dbm + 100; int drop = rs < dm.rs; dm.rs = rs;
    if (joined) {
        static const u8 lv[] = { 20, 34, 38, 42, 46, 50, 100 }; int f = 0; for (int i = 6; i >= 0; i--) if (rs < lv[i] + (i >= dm.floor ? 3 : 0)) f = i;
        dm.floor = f; h2c(0x42 | (u32)rs << 24, 0); h2c(0x58, 0); rates(0); w32(0x440, (five ? 0x150 : 0x15F) & (dm.rate < R_HT ? MAX(2u << dm.rate, 32u) - 1 : ~0u));
    }
    u32 ck = r32(0x808) & B(28); dm.cckfa = r16(0xA5C); dm.ofdmfa = r16(0xF48); u32 fa = dm.ofdmfa + (ck ? dm.cckfa : 0);
    on32(0x9A4, B(17)); off32(0x9A4, B(17)); off32(0xA2C, B(15)); on32(0xA2C, B(15)); on32(0xB58, 1); off32(0xB58, 1); if (looking) return;
    static const u16 th[2][3] = { { 5000, 4000, 2000 }, { 750, 500, 250 } }; int g = dm.igi, lo = joined ? MAX(rs, 0x1C) : 0x1C, mid = joined ? 0x40 : 0x26, top = MIN(joined ? 0x5A : 0x2A, lo + 15);
    for (int i = 0; i < 3; i++) if (fa > th[joined][i]) { g += drop ? 6 - i * 2 : 4 - i; break; }
    g -= 2; lo = MIN(lo, mid); top = MAX(0x1C, MIN(lo + 15, top)); g = MAX(lo, MIN(g, top)); if (g != dm.igi) gain(dm.igi = g);
    if (!five) {
        dm.cckavg = dm.cckavg < 0 ? (int)dm.cckfa : (dm.cckavg * 3 + (int)dm.cckfa) >> 2; int lv = dm.cckavg > 1000 ? 1 : dm.cckavg < 500 ? 0 : dm.ccklv; if (joined) { if (g > 0x38 && rs > 32) lv = 4; else if (g > 0x2A && rs > 32) lv = 3; else if (g > 0x24 || rs > 24) lv = 2; }
        if (lv != dm.ccklv) { static const u8 pw[] = { 3, 7, 13, 13, 13 }; dm.ccklv = lv; dm.cckavg = -1; m32(0xA08, 0x3F0000, pw[lv]); m32(0xAA8, 0x1F0000, (u32)(dm.cckpd + lv * 2)); }
    }
}

// Tuned cold and running hot are two different cards
static int warm(void) {
    if (dm.asked ^= 1) { rf_w(0x42, 0x30000, 3); return 0; } int t = (int)(rf_r(0x42) >> 10 & 63), d = t - dm.heat; if (d > -8 && d < 8) return 0; dm.heat = t; return 1;
}

// ---- what came in. The card counts its deliveries, so one that hasn't fully landed yet shows
static int loud(const u8 *p) {
    if ((p[0] & 15) == 1) return p[1] - 110;
    static const signed char g0[] = { 22, 8, -6, -22, -31, -40, -46, -52 }, g1[] = { 10, 6, 2, -2, -6, -10, -14, -17, -20, -24, -28, -31, -34, -37, -40, -44 };
    u32 w = *(u32 *)(p + 12); int lna = (int)((w >> 13 & 7) | (w >> 23 & 1) << 3), v = w >> 8 & 31; return rfe ? g1[lna] - 2 * v : lna < 8 ? g0[lna] - 2 * v : -120;
}
static void take(u8 *b, u32 room) {
    u32 w0 = *(u32 *)b, w2 = *(u32 *)(b + 8), n = w0 & 0x3FFF, at = 24 + (w0 >> 16 & 15) * 8 + (w0 >> 24 & 3); int rate = *(u32 *)(b + 12) & 0x7F;
    if (at + n > room) odd++;
    else if (w2 >> 28 & 1) { u8 *c = b + at; if (n >= 4 && c[0] == 0x0C) dm.rate = c[2] & 0x7F; else { memset(said, 0, 16); memcpy(said, c, MIN(n, 16u)); if (++nsaid <= 12) kprintf("[wifi] firmware says %02x %02x %02x %02x %02x %02x %02x %02x\n", c[0], c[1], said[2], said[3], said[4], said[5], said[6], said[7]); } }
    else if (!(w0 & (B(14) | B(15))) && n > 14) wl_rx(b + at, n - 4, w0 >> 26 & 1 ? loud(b + 24 + (w0 >> 24 & 3)) : 1, rate);
}
#ifndef RTW_USB
static void storm(void), quiet(void);
static void poll(void) {
    if (!live) return; u32 hs = r32(0xB4); if (gone) return; if (hs == ~0u) return; if (hs) w32(0xB4, hs); int patience = 200, some = 0;
    for (int turn = 0; turn < 4; turn++) {
        u32 wp = r32(0x3B4) >> 16 & 0xFFF; if (wp >= NRX || wp == rp) break;
        some = 1; while (rp != wp && live) {
            volatile u32 *d = (u32 *)rxd.virt + rp * 2; if (d[0] >> 16 != rtag) late++; for (; patience > 0 && d[0] >> 16 != rtag; patience--) delay_us(1); rtag = d[0] >> 16 == rtag ? (rtag + 1) % 8192 : (u16)(((d[0] >> 16) + 1) % 8192);
            take(rxb[rp], RXSZ);
            rx_arm(rp); rp = (rp + 1) % NRX;
        }
        w16(0x3B4, rp);
    }
    if (some) quiet(); else storm(); if (live && !me.mute) w32(0xB0, B(0) | B(10));
}
// a card that keeps ringing with nothing to say gets its bell taken away, on the PC's side in case it isn't listening
static int nrung, blank; static void hush(void);
static void storm(void) {
    static u64 since; if (irqs == nrung) return; nrung = irqs; if (!blank++) since = now_ns(); if (blank < 3000) return;
    if (now_ns() - since < 3000000000ull) { me.mute = 1; hush(); kprintf("[wifi] too many interrupts, looking by hand from now on\n"); } blank = 0;
}
static void quiet(void) { blank = 0; nrung = irqs; }
static int bus_tell(char *b, int n) { int k = snprintf(b, (u64)n, "irqs=%d%s\nlate=%u\n", irqs, me.mute ? " (off)" : "", late); if (live) k += snprintf(b + k, (u64)(n - k), "rx=%x be=%x mg=%x\n", r32(0x3B4), r32(0x3A8), r32(0x3B0)); return k; }
#endif
static int lastrate(void) { return dm.rate; }
static int tell(char *b, int n) {
    int k = snprintf(b, (u64)n, "chip=RTL8821C\nrev=%c\nboard=%d\nbluetooth=%d\nshared=%d\nstuck=%s\nodd=%u\nheat=%d\n", 'A' + cut, rfe, bt, share, gone ? "the card is gone" : where, odd, dm.heat); k += bus_tell(b + k, n - k);
    if (live) k += snprintf(b + k, (u64)(n - k), "gain=%x\nfalse=%u/%u\ntuning=%x\nrf18=%x\nregs=%x %x %x %x\n", dm.igi, dm.cckfa, dm.ofdmfa, dm.iqk, rf_r(0x18), r32(0x100), r32(0x80), r32(0x608), r32(0xCB4));
    if (live) k += snprintf(b + k, (u64)(n - k), "sent=%u/%u\ntxstop=%x empty=%x\nrate=%d\nfirmware=%d: %02x %02x %02x %02x %02x %02x\n", nsent[WQ_MGMT], nsent[WQ_BE] + nsent[WQ_BK] + nsent[WQ_VI] + nsent[WQ_VO], r8(0x522), r16(0x41A), dm.rate, nsaid, said[0], said[1], said[2], said[3], said[4], said[5]);
    return k;
}
static struct wl me = { .chip = NAME, .wide = 2, .start = start, .stop = stop, .chan = chan, .tune = tune, .scan = scan, .aim = aim, .join = join, .tick = tick, .warm = warm, .slot = slot, .send = send, .poll = poll, .tell = tell, .rate = lastrate };

#ifndef RTW_USB
// two ways into the card's own PCIe settings
static void dbi(u32 a, u8 v) { u32 rem = a & 3; w8(0x3E8 + rem, v); w16(0x3F0, (a & 0xFFC) | B(rem) << 12); w8(0x3F2, 1); for (int i = 0; i < 20 && r8(0x3F2); i++) delay_us(10); }
static void mdio(u32 a, u16 v) { w16(0x3F4, v); w8(0x3F8, a & 31); w8(0x3FB, a < 32 ? 0 : 1); on8(0x3F8, 32); for (int i = 0; i < 20 && r8(0x3F8) & 32; i++) delay_us(10); }
static void hush(void) { for (u8 c = (u8)pci_read16(&pd, 0x34), i = 0; c >= 0x40 && i < 32; i++) { u16 h = pci_read16(&pd, c); if ((h & 0xFF) == 5) pci_write16(&pd, (u8)(c + 2), pci_read16(&pd, (u8)(c + 2)) & ~1); c = (h >> 8) & 0xFC; } }
struct wl *rtw_find(void) {
    struct pci_dev all[64]; int n = pci_list(all, 64), k = 0; for (; k < n; k++) if (all[k].vendor == 0x10EC && (all[k].device == 0xC821 || all[k].device == 0xB821 || all[k].device == 0xC82A)) break;
    if (k == n) return 0; pd = all[k]; struct pci_bar b;
    for (u8 c = (u8)pci_read16(&pd, 0x34), i = 0; c >= 0x40 && i < 32; i++) { u16 h = pci_read16(&pd, c); if ((h & 0xFF) == 1) { u16 pm = pci_read16(&pd, (u8)(c + 4)); if (pm & 3) { pci_write16(&pd, (u8)(c + 4), pm & ~3); nap(10); } } h >>= 8; c = (u8)h & 0xFC; }
    if (pci_bar(&pd, 2, &b) || !b.is_mmio) { kprintf("[wifi] the card has no window to talk through\n"); return 0; }
    pci_write16(&pd, 4, (pci_read16(&pd, 4) | 0x406)); R = pci_map_bar(&b); rsize = (u32)b.size; pci_enable_bus_master(&pd); if (!R) return 0; driver_claim(&pd, "rtw");
    u32 v = r32(0xF0); kprintf("[wifi] %04x:%04x (sold as %04x:%04x) at %02x:%02x.%u, window %u KB, chip id %08x\n", pd.vendor, pd.device, pci_read16(&pd, 0x2C), pci_read16(&pd, 0x2E), pd.bus, pd.slot, pd.func, rsize >> 10, v); if (v == ~0u) return 0;
    mdio(9, 0x6380); dbi(0x719, 0);
    for (u8 c = (u8)pci_read16(&pd, 0x34), i = 0; c >= 0x40 && i < 32; i++) { u16 h = pci_read16(&pd, c); if ((h & 0xFF) == 16) { kprintf("[wifi] PCIe link %x, saving power %x\n", pci_read16(&pd, (u8)(c + 0x12)), pci_read16(&pd, (u8)(c + 0x10)) & 0x103); pci_write16(&pd, (u8)(c + 0x10), pci_read16(&pd, (u8)(c + 0x10)) & ~0x103); pci_write16(&pd, (u8)(c + 0x28), pci_read16(&pd, (u8)(c + 0x28)) | 16); } c = (u8)(h >> 8) & 0xFC; }
    msi_install(MSI_VECTOR_BASE + 10, rtw_irq); if (pci_msi_enable(&pd, MSI_VECTOR_BASE + 10)) kprintf("[wifi] no interrupts of its own, looking often instead\n");
    return &me;
}
#endif
