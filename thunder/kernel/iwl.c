// Intel's Wi-Fi cards, from the 7260 of 2013 to the ones in today's laptops. Most of the thinking happens on the card itself, in Intel's firmware,
// so this is mostly about waking it up and knowing how it likes to be asked. That comes from reading OpenBSD's drivers, the code is ours.
#include "wl.h"
#include "iwl.h"
#include "hw.h"
#include "dma.h"
#include "mmio.h"
#include "driver.h"
#include "timeout.h"
#include "net.h"
int pci_list(struct pci_dev *o, int n);
#define B(n) (1u << (n))
#define DIR "/usr/lib/firmware/iwlwifi-"
// fam: 7, 8 and 9 are the older ones. 22 and 210 start in a whole new way. alone: a card of its own, not half of one with the rest in the processor
static const struct card { u16 id; u8 fam, alone; const char *fw; u8 top; const char *name; } cards[] = {
    { 0x08B1, 7, 1, "7260", 17, "Wireless-AC 7260" }, { 0x08B2, 7, 1, "7260", 17, "Wireless-AC 7260" }, { 0x08B3, 7, 1, "3160", 17, "Wireless-AC 3160" }, { 0x08B4, 7, 1, "3160", 17, "Wireless-AC 3160" },
    { 0x095A, 7, 1, "7265", 17, "Wireless-AC 7265" }, { 0x095B, 7, 1, "7265", 17, "Wireless-AC 7265" }, { 0x3165, 7, 1, "7265D", 29, "Wireless-AC 3165" }, { 0x3166, 7, 1, "7265D", 29, "Wireless-AC 3165" }, { 0x24FB, 7, 1, "3168", 29, "Wireless-AC 3168" },
    { 0x24F3, 8, 1, "8000C", 36, "Wireless-AC 8260" }, { 0x24F4, 8, 1, "8000C", 36, "Wireless-AC 8260" }, { 0x24FD, 8, 1, "8265", 36, "Wireless-AC 8265" },
    { 0x2526, 9, 1, "9260-th-b0-jf-b0", 46, "Wireless-AC 9260" }, { 0x9DF0, 9, 0, "9000-pu-b0-jf-b0", 46, "Wireless-AC 9560" }, { 0xA370, 9, 0, "9000-pu-b0-jf-b0", 46, "Wireless-AC 9560" }, { 0x31DC, 9, 0, "9000-pu-b0-jf-b0", 46, "Wireless-AC 9560" }, { 0x30DC, 9, 0, "9000-pu-b0-jf-b0", 46, "Wireless-AC 9560" },
    { 0x2723, 22, 1, "cc-a0", 77, "Wi-Fi 6 AX200" }, { 0x02F0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0x06F0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0xA0F0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0x34F0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0x43F0, 22, 0, 0, 77, "Wi-Fi 6 AX201" },
    { 0x3DF0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0x4DF0, 22, 0, 0, 77, "Wi-Fi 6 AX201" }, { 0x2725, 210, 1, "ty-a0-gf-a0", 89, "Wi-Fi 6E AX210" }, { 0x2726, 210, 1, 0, 89, "Wi-Fi 6E AX411" },
    { 0x51F0, 210, 1, 0, 89, "Wi-Fi 6E AX211" }, { 0x51F1, 210, 0, 0, 89, "Wi-Fi 6E AX211" }, { 0x54F0, 210, 1, 0, 89, "Wi-Fi 6E AX211" }, { 0x7A70, 210, 0, 0, 89, "Wi-Fi 6E AX211" }, { 0x7AF0, 210, 1, 0, 89, "Wi-Fi 6E AX211" }, { 0x7F70, 210, 1, 0, 89, "Wi-Fi 6E AX211" },
};
static const struct card *card; static struct pci_dev pd; static volatile void *R; static struct wl me; static char where[40], fname[40], chip[48];
static int fam, live, irqs, sdp, mld, ltr, five; static u32 rev, radio, mask, umac, reachable; static struct wlpeer who; static struct { int ch, wide, side; } want;
static int woke, inited, chunked, scanned, onair, pnvmed, crashed, killed; static u32 desk, errtab, sku[3]; static u8 *big;

// ---- registers. A card that's gone reads as all ones
static int gone, ones;
static u32 r32(u32 a) { if (gone) return ~0u; u32 v = mmio_read32(R, a); if (v != ~0u) ones = 0; else if (++ones > 5) { ones = 0; if (mmio_read32(R, 0x28) == ~0u) gone = me.bad = 1; } return v; }
static void w32(u32 a, u32 v) { if (!gone) mmio_write32(R, a, v); } static void w8(u32 a, u32 v) { if (!gone) mmio_write8(R, a, (u8)v); }
static void on32(u32 a, u32 b) { w32(a, r32(a) | b); } static void off32(u32 a, u32 b) { w32(a, r32(a) & ~b); }
static void nap(int ms) { sleep_on(0, now_ns() + (u64)ms * 1000000); }
static int bits(u32 a, u32 m, u32 v, int us) { for (int i = 0; i <= us; i += 10) { if ((r32(a) & m) == v) return 1; if (gone) return 0; delay_us(10); } return 0; }
static int stuck(const char *what) { strlcpy(where, what, 40); kprintf("[wifi] stuck at: %s (state=%x int=%x rev=%x)\n", what, r32(0x24), r32(8), rev); return -EIO; }
static int broke(const char *what) { stuck(what); me.bad = 1; return -EIO; }
// The card sleeps whenever it can. Its inner registers only answer while somebody holds it awake
static int held;
static int hold(void) { if (held) { held++; return 1; } on32(0x24, 8); if (fam >= 8) delay_us(2); if (bits(0x24, 0x11, 1, 150000)) { held = 1; return 1; } off32(0x24, 8); if (!gone) kprintf("[wifi] the card won't stay awake (%x)\n", r32(0x24)); return 0; }
static void let(void) { if (held && !--held) off32(0x24, 8); }
static u32 pr(u32 a) { w32(0x448, (a & reachable) | 3u << 24); return r32(0x450); }
static void pw(u32 a, u32 v) { w32(0x444, (a & reachable) | 3u << 24); w32(0x44C, v); }
static void pw64(u32 a, u64 v) { pw(a, (u32)v); pw(a + 4, (u32)(v >> 32)); }
static void pon(u32 a, u32 b) { pw(a, pr(a) | b); } static void poff(u32 a, u32 b) { pw(a, pr(a) & ~b); }

// ---- the firmware file: a long row of (what, how long, contents)
struct sec { u32 to, n; const u8 *p; };
static struct { u8 *b; long n; struct sec rt[90], init[20]; int nrt, ninit, nver, nch; u32 api[4], can[4], flags, phy, paging, cal[2][2], niml; const u8 *iml, *ver; char is[32]; } fw;
static u32 l32(const void *p) { u32 v; memcpy(&v, p, 4); return v; } static u16 l16(const void *p) { u16 v; memcpy(&v, p, 2); return v; }
static int can(int n) { return fw.can[n >> 5] >> (n & 31) & 1; } static int api(int n) { return fw.api[n >> 5] >> (n & 31) & 1; }
static int ver(int id, int note) { for (int i = 0; i < fw.nver; i++) { const u8 *v = fw.ver + i * 4; if (v[0] == (id & 255) && (v[1] == id >> 8 || (id < 0x200 && v[1] < 2))) return note ? v[3] : v[2]; } return 99; }     // 99: it doesn't say
#define CUT 0xFFFFCCCCu      // between one processor's part and the next one's
#define CUT2 0xAAAABBBBu
static u8 *slurp(const char *path, long *got) {
    struct file *f = file_open(0, path, 0, 0); if (IS_ERR(f)) return 0; u8 *b = big_alloc(1 << 22), *k = 0; long n = 0, r = 0; while (b && n < 1 << 22 && (r = file_kread(f, (u64)n, b + n, 65536)) > 0) { n += r; bkl_breath(); }
    file_put(f); if (b && r >= 0 && n >= 100 && n < 1 << 22 && (k = big_alloc((u64)n))) memcpy(k, b, (u64)n); if (b) big_free(b); *got = n; return k;
}
static int fw_read(void) {
    if (fw.b) return 0; char path[96]; const char *nm = card->fw; u32 mac = rev >> 4 & 0xFFF, rf = radio >> 12 & 0xFFF; int hr = rf == 0x10C || rf == 0x10A || rf == 0x109, jf = rf == 0x105 || rf == 0x108;
    if (card->fam == 7 && (card->id & ~1) == 0x095A && mac == 0x21) nm = "7265D"; int top = nm && !strcmp(nm, "7265D") ? 29 : card->top;
    if (!nm && fam == 22) nm = mac == 0x35 ? (hr ? "QuZ-a0-hr-b0" : jf ? "QuZ-a0-jf-b0" : 0) : rev == 0x338 ? (hr ? "Qu-c0-hr-b0" : jf ? "Qu-c0-jf-b0" : 0) : (hr ? "Qu-b0-hr-b0" : jf ? "Qu-b0-jf-b0" : 0);
    if (!nm && fam == 210) { u16 sub = pci_read16(&pd, 0x2E); nm = sub == 0x1691 || sub == 0x1692 || sub == 0x00B0 ? "so-a0-gf4-a0" : rf == 0x10D ? "so-a0-gf-a0" : hr ? "so-a0-hr-b0" : jf ? "so-a0-jf-b0" : 0; } if (card->id == 0x2725 && pci_read16(&pd, 0x2E) == 0x0090) nm = "so-a0-gf-a0";
    if (!nm) { strlcpy(where, "a combination we don't know", 40); kprintf("[wifi] %s, card %x radio %x: %s\n", card->name, rev, radio, where); return -ENODEV; }
    for (int v = top; v > 12 && !fw.b; v--) { snprintf(fname, 40, "%s", nm); snprintf(path, 96, DIR "%s-%d.ucode", nm, v); fw.b = slurp(path, &fw.n); }
    if (!fw.b) { strlcpy(where, "the firmware file is missing", 40); kprintf("[wifi] this card needs " DIR "%s-%d.ucode, and that isn't here\n", nm, top); return -ENOENT; }
    const u8 *p = fw.b + 88, *e = fw.b + fw.n; if (l32(fw.b) || l32(fw.b + 4) != 0x0A4C5749) goto bad; memcpy(fw.is, fw.b + 8, 31); fw.nch = 40; for (int i = 0; i < 31; i++) if (fw.is[i] == '\n') fw.is[i] = 0;
    while (p + 8 <= e) {
        u32 t = l32(p), n = l32(p + 4); p += 8; if (n > (u32)(e - p)) goto bad; struct sec s = { n >= 4 ? l32(p) : 0, n - 4, p + 4 };
        switch (t) {
        case 18: if (n >= 4) fw.flags = l32(p); break; case 23: if (n >= 4) fw.phy = l32(p); break; case 31: if (n >= 4) fw.nch = (int)MIN(l32(p), 67u); break; case 32: if (n >= 4) fw.paging = l32(p); break;
        case 19: if (n >= 4 && fw.nrt < 90) fw.rt[fw.nrt++] = s; break; case 20: if (n >= 4 && fw.ninit < 20) fw.init[fw.ninit++] = s; break; case 22: if (n >= 12 && l32(p) < 2) memcpy(fw.cal[l32(p)], p + 4, 8); break;
        case 29: if (n >= 8 && l32(p) < 4) fw.api[l32(p)] = l32(p + 4); break; case 30: if (n >= 8 && l32(p) < 4) fw.can[l32(p)] = l32(p + 4); break; case 48: fw.ver = p; fw.nver = (int)(n / 4); break; case 52: fw.iml = p; fw.niml = n; break;
        }
        p += MIN((n + 3) & ~3u, (u32)(e - p));
    }
    mld = can(F_MLD) && ver(C_ADDSTA, 0) == 99 && fam == 210;
    if (!fw.nrt || (fam < 22 && (!fw.ninit || !can(F_DQA))) || (fam == 210 && !fw.iml)) goto bad; return 0;
bad: big_free(fw.b); memset(&fw, 0, sizeof fw); strlcpy(where, "the firmware file is damaged", 40); kprintf("[wifi] %s: " DIR "%s\n", where, nm); return -EINVAL;
}

// ---- the rings. Every slot has buffers of its own for good. 0 is for talking to the firmware, the rest for sending
#define NCMD 32u
#define NBUF 128u
static struct ring { struct dma_buf d, c, b, bc; u32 head, tail, hw; } q[11]; static struct dma_buf bct, kw, bounce, rxd, rxu, rxs, rxb[32], info; static int nrx, mq; static u32 rp, nsent, nheard;
static struct { u8 busy, done, fail; u32 n, cap; void *to; } an[NCMD];
static u8 *rbuf(u32 i) { return (u8 *)rxb[i / 16].virt + i % 16 * 4096; } static u64 rphys(u32 i) { return rxb[i / 16].phys + i % 16 * 4096; }
static int rings(void) {
    int nw = fam >= 22; mq = fam >= 9; nrx = mq ? 512 : 256; if (!big && !(big = kmalloc(4096))) return -ENOMEM;
    for (int i = 0; i < (nw ? 3 : 11); i++) {
        struct ring *r = &q[i]; int none = !nw && ((i > 1 && i < 5) || i == 9); if (r->d.virt || none) continue; if (dma_alloc(nw ? 65536 : 32768, &r->d) || (nw && dma_alloc(4096, &r->bc))) return -ENOMEM; if (!nw && i == 1) continue;
        if (dma_alloc(i ? NBUF * 256 : NCMD * 4096, &r->c) || (i && dma_alloc(NBUF * 2048, &r->b))) return -ENOMEM;
    }
    if (!bct.virt && dma_alloc(32768, &bct)) return -ENOMEM; if (!kw.virt && dma_alloc(4096, &kw)) return -ENOMEM; if (!nw && !bounce.virt && dma_alloc(0x20000, &bounce)) return -ENOMEM; if (nw && !info.virt && dma_alloc(16384, &info)) return -ENOMEM;
    if (!rxd.virt && (dma_alloc(16384, &rxd) || dma_alloc(16384, &rxu) || dma_alloc(4096, &rxs))) return -ENOMEM; for (int i = 0; i < nrx / 16; i++) if (!rxb[i].virt && dma_alloc(65536, &rxb[i])) return -ENOMEM; return 0;
}
static void rx_arm(void) {
    for (u32 i = 0; i < (u32)nrx; i++) { u64 a = rphys(i); *(u32 *)rbuf(i) = 0x55550000; if (fam == 210) { u64 *d = (u64 *)rxd.virt + i * 2; d[0] = i; d[1] = a; } else if (fam == 22) ((u64 *)rxd.virt)[i] = a | i; else if (mq) ((u64 *)rxd.virt)[i] = a; else ((u32 *)rxd.virt)[i] = (u32)(a >> 8); }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
static void rings_reset(void) { for (int i = 0; i < 11; i++) { q[i].head = q[i].tail = q[i].hw = 0; if (q[i].d.virt) memset(q[i].d.virt, 0, fam >= 22 ? 65536 : 32768); if (q[i].bc.virt) memset(q[i].bc.virt, 0, 4096); } if (bct.virt) memset(bct.virt, 0, 32768); if (rxs.virt) memset(rxs.virt, 0, 4096); memset(an, 0, sizeof an); rp = 0; }
static void piece(struct ring *r, u32 i, int k, u64 a, u32 n) {
    if (fam < 22) { u8 *e = (u8 *)r->d.virt + i * 128 + 4 + k * 6; u32 lo = (u32)a; u16 hn = (u16)((a >> 32 & 15) | n << 4); memcpy(e, &lo, 4); memcpy(e + 4, &hn, 2); }
    else { u8 *e = (u8 *)r->d.virt + i * 256 + 2 + k * 10; u16 l = (u16)n; memcpy(e, &l, 2); memcpy(e + 2, &a, 8); }
}
static void pieces(struct ring *r, u32 i, int n) { if (fam < 22) ((u8 *)r->d.virt)[i * 128 + 3] = (u8)n; else *(u16 *)((u8 *)r->d.virt + i * 256) = (u16)n; }
static void weigh(int k, u32 i, u32 n, int tbs) {     // the card wants to know how long everything is before it looks
    if (fam < 22) { u16 *t = (u16 *)bct.virt + k * 320; u32 v = n + 8; if (fw.flags & 16) v = (v + 3) / 4; t[i] = (u16)v; if (i < 64) t[256 + i] = (u16)v; }
    else { u32 c = ((u32)(2 + tbs * 10) + 63) / 64 - 1; ((u16 *)q[k].bc.virt)[i] = (u16)(fam == 22 ? (n + 3) / 4 | c << 12 : n | c << 14); }
}
static void ring_bell(int k) {
    struct ring *r = &q[k]; __atomic_thread_fence(__ATOMIC_SEQ_CST); r->head = (r->head + 1) & 255; r->hw = (r->hw + 1) & (fam == 210 ? 65535 : 255); w32(0x460, fam < 22 ? (u32)k << 8 | r->head : (u32)k << 16 | r->hw);
}

// ---- asking for things
static void pump(void); static int cmdheld;
static int say(int id, const void *d, u32 n) {      // and not wait for an answer. Gives back which slot it went into
    struct ring *r = &q[0]; u32 i = r->head, s = i % NCMD; int nw = fam >= 22, g = id >> 8, h = nw || g ? 8 : 4; if (gone || me.bad) return -EIO; if (an[s].busy || ((r->head - r->tail) & 255) > NCMD - 3) return -EBUSY; if (n + (u32)h > 4096) return -EINVAL;
    if (fam == 7 && !cmdheld) { if (!hold()) return -EIO; cmdheld = 1; }
    u8 *c = (u8 *)r->c.virt + s * 4096; u64 a = r->c.phys + s * 4096; memset(c, 0, 8); c[0] = (u8)id; c[1] = (u8)(g ? g : nw); c[2] = (u8)i; if (h == 8) { c[4] = (u8)n; c[5] = (u8)(n >> 8); } if (n) memcpy(c + h, d, n); n += (u32)h;
    an[s].busy = 1; an[s].done = an[s].fail = 0; an[s].to = 0; an[s].n = 0;
    if (!nw) { piece(r, i, 0, a, n); pieces(r, i, 1); weigh(0, i, 0, 1); } else { piece(r, i, 0, a, MIN(n, 20u)); if (n > 20) piece(r, i, 1, a + 20, n - 20); pieces(r, i, n > 20 ? 2 : 1); } ring_bell(0); return (int)s;
}
static int hush_up;
static int ask(int id, const void *d, u32 n, void *to, u32 cap) {
    int s; for (int i = 0; (s = say(id, d, n)) == -EBUSY && i < 500; i++) { if (!live) pump(); nap(1); } if (s < 0) { if (!me.bad && !gone) broke("too many questions"); return s; } an[s].to = to; an[s].cap = cap; u64 t0 = now_ns();
    while (!an[s].done) {
        u64 t = now_ns() - t0; if (!live) pump(); else if (t > 30000000) net_kick(); if (an[s].done) break; if (gone || me.bad) { an[s].to = 0; return -EIO; }
        if (t > 2000000000ull) { an[s].to = 0; snprintf(where, 40, "no answer to %x", id); kprintf("[wifi] the firmware doesn't answer %x (%u bytes)\n", id, n); me.bad = 1; return -ETIMEDOUT; } if (!live && t < 500000) delay_us(10); else nap(1);
    }
    an[s].to = 0; if (an[s].fail) { if (!hush_up) kprintf("[wifi] the firmware says no to %x\n", id); return -EIO; } return (int)an[s].n;
}
static int tell_it(int id, const void *d, u32 n) { int r = ask(id, d, n, 0, 0); return r < 0 ? r : 0; }
static int okay(int id, const void *d, u32 n, u32 good, u32 m) { u32 st = 0; int r = ask(id, d, n, &st, 4); if (r < 0) return r; if ((st & m) != good) { kprintf("[wifi] %x came back with %x\n", id, st); return -EIO; } return 0; }
static int until(int *v, int ms) { u64 end = now_ns() + (u64)ms * 1000000; for (int i = 1; !*v; i++) { if (!live) pump(); else if (!(i & 31)) net_kick(); if (*v) break; if (gone || me.bad || now_ns() > end) return *v; nap(1); } return 1; }

// ---- which speed. The newer cards work it out themselves, for the older ones we listen to how it's going
static struct { int r, lo, hi, n, bad, up, wait, last; u64 at; } rc; static u32 txant, rxant;
static u32 ant(void) { return fam == 9 && txant & 2 ? 2 : txant & 1 ? 1 : 2; }
static u32 code(int r, int w) {       // our count of a speed, in theirs
    static const u8 cck[] = { 10, 20, 55, 110 }, ofdm[] = { 13, 15, 5, 7, 9, 11, 1, 3 }; u32 a = ant() << 14; if (r < 4) return a | B(9) | cck[r]; if (r < 12) return a | ofdm[r - 4]; if (!w && r == R_VHT + 9) r--;
    return a | (r >= R_VHT ? B(26) | (u32)(r - R_VHT) : B(8) | (u32)(r - R_HT)) | (u32)w << 11 | (w ? B(30) : 0) | (who.sgi && w == who.wide ? B(13) : 0);
}
static void speeds(int wait) {
    struct m_rates m; memset(&m, 0, sizeof m); int r = rc.r, slow = five ? 4 : 0; m.one = (u8)ant(); m.two = 3; m.time = 4000; m.start = 3; m.most = 0x3F;
    for (int i = 0; i < 16; i++) { m.t[i] = code(r, r >= 12 && i < 6 ? who.wide : 0); if (i & 1) { if (r > rc.lo) r--; else if (i > 6) r = slow; } } if (wait) tell_it(C_RATES, &m, sizeof m); else say(C_RATES, &m, sizeof m);
}
static void judge(int fails, int ok) {
    rc.n++; if (fails || !ok) rc.bad++; u64 t = now_ns(); if (rc.n < 100 && (rc.n < 12 || t - rc.at < 300000000)) return; int p = rc.bad * 100 / rc.n, was = rc.r; rc.n = rc.bad = 0; rc.at = t;
    if (p > 35 && rc.r > rc.lo) { rc.r--; rc.up = 0; rc.wait = MIN(rc.wait * 2, 40); } else if (p < 12) { if (++rc.up >= rc.wait && rc.r < rc.hi) { rc.r++; rc.up = 0; } else if (rc.up > 20 && rc.wait > 2) rc.wait--; } if (rc.r != was) speeds(0);
}

// ---- what comes in
static struct { u8 seen, dtim, left; u16 bi; u32 at; u64 tsf; } bc;       // the last beacon from the one we're with, the firmware wants to know its rhythm
static void beat(const u8 *f, u32 n, u32 stamp) {
    if ((f[0] & 0xFC) != 0x80 || n < 38 || memcmp(f + 16, who.mac, 6)) return; for (const u8 *p = f + 36; p + 2 <= f + n && p + 2 + p[1] <= f + n; p += 2 + p[1]) if (p[0] == 5 && p[1] >= 4) { bc.left = p[2]; bc.dtim = p[3] ? p[3] : 1; memcpy(&bc.tsf, f + 24, 8); bc.bi = l16(f + 32); bc.at = stamp; bc.seen = 1; return; }
}
static u32 hlen(const u8 *f) { return (f[0] & 0x0C) != 8 ? 24 : 24u + (f[0] & 0x80 ? 2 : 0) + ((f[1] & 3) == 3 ? 6 : 0); }
static u8 phy[68];
static void got(u8 *d, u32 n) {
    u8 *f; u32 l, stamp; int a, b, c = 0;
    if (!mq) { l = l16(d); f = d + 4; if (l + 8 > n || (l32(f + l) & 3) != 3) return; stamp = l32(phy + 4); u32 e = l32(phy + 28); a = e & 255; b = e >> 8 & 255; c = e >> 16 & 255; }
    else { u32 h = fam == 210 ? 64 : 48; if (n < h) return; l = l16(d); if (l + h > n || (d[12] & 3) != 3 || l < 24) return; f = d + h; const u8 *v = d + (fam == 210 ? 36 : 28); a = v[4]; b = v[5]; stamp = l32(v + 8); if (d[3] & 0x20) { u32 k = hlen(f) + ((d[13] & 7) == 2 ? 8 : 0); if (l < k) return; memmove(f + 2, f, k); f += 2; l -= 2; }
        if (d[3] & 0x40 && (f[0] & 0x8C) == 0x88) { f[24] &= 0x7F; if (d[4] & 0x7F) f[1] &= ~8; for (int i = 0; fam == 9 && i < 3; i++) { u8 t = f[16 + i]; f[16 + i] = f[21 - i]; f[21 - i] = t; } } }      // it took a parcel apart for us, and wrote one address backwards
    if (l < 24) return; nheard++; int s = -128; if (a) s = MAX(s, -a); if (b) s = MAX(s, -b); if (c) s = MAX(s, -c); beat(f, l, stamp); wl_rx(f, l, s == -128 ? 1 : MAX(s, -110), 0);
}
static void free_to(int k, u32 to) {
    struct ring *r = &q[k]; to &= 255; if (((to - r->tail) & 255) > ((r->head - r->tail) & 255)) return;
    while (r->tail != to) { if (fam < 22) { u16 *t = (u16 *)bct.virt + k * 320; t[r->tail] = 1; if (r->tail < 64) t[256 + r->tail] = 1; } r->tail = (r->tail + 1) & 255; }
}
static u32 nfail;
static void sent(int k, const u8 *d, u32 n) {
    u32 at = fam < 22 ? 36 : 40, c = d[0]; if (k < 1 || k > 10 || n < at + c * 4 + 4) return; if (c == 1) { int st = l16(d + at) & 255, ok = st == 1 || st == 2; if (ok) wl_acked(); else nfail++; if (fam < 22) { u32 v = l32(d + 4); int hi = v & (B(26) | B(8)); if (hi || rc.hi < 12) judge(d[3], ok); } } free_to(k, l32(d + at + c * 4));
}
static struct { u16 n; u8 *b; } cal[20];      // what the radio found out about itself on the first start, to be told again on the second
static void calib(const u8 *d, u32 n) { u32 t = l16(d), l = l16(d + 2); if (n < 4 + l || l < 2) return; int g = l16(d + 4), i = t == 1 ? 0 : t == 2 ? 1 : t == 4 && g < 9 ? 2 + g : t == 5 && g < 9 ? 11 + g : -1; if (i < 0) return; kfree(cal[i].b); cal[i].b = kmalloc(l + 4); if (cal[i].b) { memcpy(cal[i].b, d, l + 4); cal[i].n = (u16)(l + 4); } }
static void packet(u8 *p, u32 room) {
    u32 n = (l32(p) & 0x3FFF) - 4; int g = p[5] & 63, id = g > 1 ? g << 8 | p[4] : p[4], k = p[7]; u8 *d = p + 8; (void)room;
    switch (id) {
    case C_RXPHY: if (n >= 68) memcpy(phy, d, 68); break; case C_RX: got(d, n); break; case C_TX: sent(k & 31, d, n); break;
    case C_BA: if (fam >= 22 && n >= 32) { int t = l16(d + 28), r = l16(d + 30); wl_acked(); for (int i = 0; i < t && 32 + (u32)(r * 4 + i * 8 + 8) <= n; i++) { u8 *e = d + 32 + r * 4 + i * 8; if (l16(e) == 2) free_to(2, l16(e + 2)); } } break;
    case C_ALIVE: if (n >= 44) { errtab = l32(d + 20); desk = l32(d + 40); if (n >= 128) memcpy(sku, d + 116, 12); woke = l16(d) == 0xCAFE ? 1 : -1; } break;
    case C_INITDONE: inited = 1; break; case C_CALIB: calib(d, n); break; case C_PNVMDONE: pnvmed = 1; break;
    case C_SCANDONE: case C_SCANITER: case C_LSCANDONE: case C_LSCANITER: scanned = 1; break;
    case C_TIMENOTE: if (n >= 16) onair = l32(d + 16) & 1 ? 1 : 2; break; case C_PROTNOTE: if (n >= 12 && l32(d + 4) == 1) onair = l32(d + 8) ? 1 : 2; break;      // the air is ours for a moment, or not any more
    case C_TLCNOTE: if (n >= 12 && l32(d + 4) & 1) { u32 v = l32(d + 8), t = v >> 8 & 7; rc.last = t == 2 ? R_HT + (int)(v & 7) : t == 3 ? R_VHT + (int)(v & 15) : t == 1 ? 4 + (int)(v & 7) : t ? R_VHT + 9 : (int)(v & 3); } break;
    case C_TOOHOT: kprintf("[wifi] the card is too hot and stops\n"); me.bad = 1; break;
    case C_ERROR: if (n >= 5) kprintf("[wifi] the firmware didn't like %x (%x)\n", d[4], l32(d)); break;
    }
    if (k & 0x80 || k || !(an[p[6] % NCMD].busy)) return; int s = p[6] % NCMD; if (an[s].to && n && n < 4096) { an[s].n = MIN(n, an[s].cap); memcpy(an[s].to, d, an[s].n); } if (!an[s].n) an[s].n = n < 4096 ? n : 0; an[s].fail = p[5] >> 6 & 1; an[s].busy = 0; an[s].done = 1; q[0].tail = (p[6] + 1u) & 255;
    if (cmdheld && q[0].tail == q[0].head) { cmdheld = 0; let(); }
}
static void autopsy(void) {
    crashed++; u32 v[8] = { 0 }; if (errtab && hold()) { w32(0x40C, errtab); for (int i = 0; i < 8; i++) v[i] = r32(0x41C); let(); } snprintf(where, 40, "the firmware crashed, %x", v[1]); kprintf("[wifi] the firmware crashed: %x at %x %x, because of %x %x %x\n", v[1], v[2], v[3], v[4], v[5], v[6]); me.bad = 1;
}
static int blank, nrung; static void hush(void);
static void pump(void) {
    static int in; if (in || !R || !rxs.virt || gone) return; in = 1; int some = 0; u32 a = r32(8); if (a == ~0u || (a & ~15u) == 0xA5A5A5A0) { in = 0; return; } u32 f = r32(0x10);
    if (a) w32(8, a | ~mask); if (a & 1 && fam >= 22) { rx_arm(); w32(0x1C80, 8); } if (a & B(27)) { w32(0x10, 3); chunked = 1; } if (a & (B(31) | B(3) | B(28)) || f & 0x40030000) w32(0x10, 0x40030000);
    if (a & B(7)) { killed = !(r32(0x24) & B(27)); if (killed && live) { kprintf("[wifi] switched off with a key on the outside\n"); strlcpy(where, "the switch on the outside", 40); me.bad = 1; } } if (a & B(25)) autopsy(); if (a & B(29)) { strlcpy(where, "a fault in the card", 40); kprintf("[wifi] %s\n", where); me.bad = 1; }
    u32 hw = __atomic_load_n((u16 *)rxs.virt, __ATOMIC_ACQUIRE) & 0xFFF & (u32)(nrx - 1); int patience = nrx * 2;
    while (rp != hw && patience-- > 0) {
        some = 1; u8 *b = rbuf(rp); for (u32 o = 0; o + 8 < 4096;) { u32 w = l32(b + o), n = (w & 0x3FFF) + 4; if (w == 0x55550000 || !w || n < 8 || n > 4096 - o) break; packet(b + o, 4096 - o); o += (n + 63) & ~63u; if (fam == 210) break; }
        *(u32 *)b = 0x55550000; rp = (rp + 1) & (u32)(nrx - 1); if (rp == hw) hw = __atomic_load_n((u16 *)rxs.virt, __ATOMIC_ACQUIRE) & 0xFFF & (u32)(nrx - 1);
    }
    if (some) { __atomic_thread_fence(__ATOMIC_SEQ_CST); w32(mq ? 0x1C80 : 0x1BC8, (rp - 1) & (u32)(nrx - 1) & ~7u); }
    if (some || a) blank = 0; else if (irqs != nrung && ++blank > 5000 && !me.mute) { me.mute = 1; hush(); kprintf("[wifi] too many interrupts, looking by hand from now on\n"); } nrung = irqs; if (!me.mute && mask) w32(0xC, mask); in = 0;
}
static void irq(struct registers *r) { (void)r; irqs++; g_wlirq++; w32(0xC, 0); }

// ---- waking it up and putting it down
static int ready(void) {
    for (int t = 0; t < 11; t++) {
        for (int i = 0; i < 60; i++) { on32(0, 0x400000); if (bits(0, 0x400000, 0x400000, 50)) { on32(0x88, 0x20); return 1; } if (gone || !t) break; if (i % 5) delay_us(200); else nap(1); }
        if (gone) return 0; if (!t) { on32(0x250, B(31)); nap(1); } else nap(25); on32(0, 0x08000000);
    }
    return 0;
}
static int apm(void) {
    if (fam == 7) on32(0x100, 0x20000000); on32(0x100, 0x00800000); on32(0x240, 0xFFFF0000); on32(0, 0x00080000); int l1 = 0;
    for (u8 c = (u8)pci_read16(&pd, 0x34), i = 0; c >= 0x40 && i < 32; i++) { u16 h = pci_read16(&pd, c); if ((h & 255) == 16) { l1 = pci_read16(&pd, (u8)(c + 0x10)) & 2; ltr = pci_read16(&pd, (u8)(c + 0x28)) >> 10 & 1; } c = (u8)(h >> 8) & 0xFC; } if (l1 || fam >= 22) on32(0x3C, 2); else off32(0x3C, 2);
    on32(0x24, 4); if (!bits(0x24, 1, 1, 25000)) return stuck("starting its clock"); if (fam != 7) return 0; if (!hold()) return -EIO;
    if (card->id >= 0x08B1 && card->id <= 0x08B4) { pr(0xA04068); pr(0xA04068); pon(0xA04068, 8); pr(0xA04068); pr(0xA04068); } pw(0x3004, 0x200); delay_us(20); pon(0x3010, 0x800); pw(0x301C, 0x10000000); let(); return 0;
}
static void reset(void) { on32(0x20, 0x80); nap(6); }
static int start_hw(void) {
    if (!ready()) return stuck("waking the card");
    if (fam == 9 || fam == 22) { u32 v = pr(0xA03440); if (v != 0xA5A5A5A0 && v != ~0u && v & B(12)) { if (pr(fam == 9 ? 0xA04CE0 : 0xA04D00) & B(12)) return stuck("a setting it won't let go of"); pw(0xA03440, v & ~B(12)); } }
    reset(); if (fam == 22 && !card->alone) { on32(0x24, 4); delay_us(20); if (!bits(0x24, 1, 1, 25000)) return stuck("starting its clock"); if (!hold()) return -EIO; pon(0xA03458, B(10)); delay_us(20); pon(0xA03458, 3); delay_us(20); poff(0xA03458, B(10)); let(); reset(); }
    int r = apm(); if (r) return r; static int asked;
    if (fam >= 8 && !asked) { if (!hold()) return -EIO; if (fam >= 22) pon(0xA03030 + umac, B(27)); else { pon(0xA03030, B(31)); if ((pr(0xA200B0) >> 24 & 15) == 3) rev = (rev & ~12u) | 8; } let(); asked = 1; }      // which edition it really is, only the inside knows
    if (fam >= 9) { if (!hold()) return -EIO; pw(0xA05C00 + umac, B(24)); let(); }
    killed = !(r32(0x24) & B(27)); if (killed) { strlcpy(where, "the switch on the outside", 40); kprintf("[wifi] switched off with a key on the outside\n"); return -EIO; } return 0;
}
static void stop_hw(void) {
    mask = 0; w32(0xC, 0); w32(8, ~0u); w32(0x10, ~0u); cmdheld = 0;
    if (fam < 22) { if (hold()) { pw(0xA02C10, 0); for (int i = 0; i < 8; i++) w32(0x1D00 + 32 * (u32)i, 0); for (int i = 0; i < 8; i++) bits(0x1EB0, B(16 + i), B(16 + i), 4000); if (mq) { pw(0xA09820, 0); for (int i = 0; i < 100 && !(pr(0xA09808) >> 31); i++) delay_us(10); } else { w32(0x1C00, 0); bits(0x1C44, B(24), B(24), 10000); } let(); } }
    else if (hold()) { pw(fam == 210 ? 0xA07880 : 0xA09820, 0); for (int i = 0; i < 100 && !(pr(fam == 210 ? 0xA07824 : 0xA09808) >> 31); i++) delay_us(10); let(); }
    if (fam == 7 && hold()) { pw(0x3008, 0x200); delay_us(5); let(); } held = 0; off32(0x24, 8); on32(0x250, B(31)); on32(0, 0x18000000); nap(1); off32(0x250, B(31)); nap(5); on32(0x20, 0x200); bits(0x20, 0x100, 0x100, 100); off32(0x24, 4); reset(); w32(0xC, 0); rings_reset();
}
static int nic(void) {
    int r = apm(); if (r) return r; if (fam == 7) { if (!hold()) return -EIO; poff(0x300C, 0x03000000); let(); }
    if (fam < 210) w32(0, (r32(0) & ~0xFF0Fu) | (rev & 3) | (rev >> 2 & 3) << 2 | (fw.phy & 3) << 10 | (fw.phy >> 2 & 3) << 14 | (fw.phy >> 4 & 3) << 12);
    if (fam < 22) {
        if (!hold()) return -EIO; if (fam == 7) pon(0x300C, 0x00400000); rx_arm();
        if (!mq) {
            w32(0x1C00, 0); bits(0x1C44, B(24), B(24), 10000); w32(0x1C08, 0); w32(0x1C10, 0); w32(0x1BCC, 0); w32(0x1BC8, 0); w32(0x1BC4, (u32)(rxd.phys >> 8)); w32(0x1BC0, (u32)(rxs.phys >> 4));
            w32(0x1C00, 0x80000000 | 4 | 0x1000 | 0x11 << 4 | 8 << 20); w8(4, 0x40); if (card->id >= 0x08B1 && card->id <= 0x08B4) on32(4, B(31)); w32(0x1BC8, 8);
        } else {
            pw(0xA09820, 0); pw(0xA0980C, 0); pw64(0xA08000, rxd.phys); pw64(0xA08100, rxu.phys); pw64(0xA08200, rxs.phys); pw(0xA08080, 0); pw(0xA080C0, 0); pw(0xA08180, 0); pw(0xA09820, B(31) | 4 << 16 | 3 << 24 | 0x04000000 | 9 << 20); pw(0xA09800, 3 | (card->alone ? 0x10 : 0)); pw(0xA0980C, 0x10001); w8(4, 0x40); w32(0x1C80, 8);
        }
        pw(0xA02C10, 0); w32(0x197C, (u32)(kw.phys >> 4)); for (u32 i = 0; i < 11; i++) if (q[i].d.virt) w32(0x19D0 + 4 * i, (u32)(q[i].d.phys >> 8)); pon(0xA02DA8, B(18) | 1); let();
    } else w8(4, 0x40);
    on32(0xA8, 0x800FFFFF); return 0;
}
static void listen(u32 m) { mask = m; w32(0xC, me.mute ? 0 : m); }
#define ALL (B(31) | B(29) | B(27) | B(25) | B(7) | B(3) | B(1) | B(0) | B(28))

// ---- the older way of starting: we carry the firmware over ourselves, piece by piece
static int carry(const struct sec *s) {
    for (u32 o = 0; o < s->n; o += 0x20000) {
        u32 n = MIN(s->n - o, 0x20000u), to = s->to + o; int far = to >= 0x40000 && to < 0x58000; memcpy(bounce.virt, s->p + o, n); __atomic_thread_fence(__ATOMIC_SEQ_CST); chunked = 0; if (!hold()) return -EIO; if (far) pon(0xA01FF8, 1);
        w32(0x1E20, 0); w32(0x19C8, to); w32(0x1948, (u32)bounce.phys); w32(0x194C, (u32)(bounce.phys >> 32) << 28 | n); w32(0x1E28, B(20) | B(12) | 3); w32(0x1E20, 0x80100000); let(); int ok = until(&chunked, 1000); if (far && hold()) { poff(0xA01FF8, 1); let(); } if (!ok) return stuck("handing over the firmware");
    }
    return 0;
}
static int load_old(const struct sec *s, int n) {
    w32(8, ~0u); int r = nic(); if (r) return r; w32(0x5C, 2); w32(0x5C, 4); w32(8, ~0u); listen(B(27)); w32(0x5C, 2); w32(0x5C, 2); woke = inited = 0;
    if (fam == 7) { for (int i = 0; i < n; i++) if (s[i].to != CUT && s[i].to != CUT2 && (r = carry(&s[i]))) return r; w32(0x20, 0); }
    else {
        if (!hold()) return -EIO; pw(0x300C, 0x01000000); let();
        for (int c = 0, i = 0; c < 2; c++) { u32 num = 1; for (; i < n && s[i].to != CUT && s[i].to != CUT2; i++) { if ((r = carry(&s[i]))) return r; on32(0x1AF0, num << (c * 16)); num = num << 1 | 1; } i++; w32(0x1AF0, c ? 0xFFFFFFFF : 0xFFFF); }
    }
    listen(ALL); if (!until(&woke, 1500) || woke < 0) return stuck(woke < 0 ? "the firmware woke up unhappy" : "waiting for the firmware");
    if (!hold()) return -EIO; w32(0x410, desk + 0x600); for (u32 i = 0x600; i < 0x808; i += 4) w32(0x418, 0); pw(0xA02C08, (u32)(bct.phys >> 10)); pw(0xA02E44, 0);
    w32(0x460, 0); pw(0xA02D0C, B(19)); poff(0xA02E48, 1); pw(0xA02C68, 0); w32(0x410, desk + 0x600); w32(0x418, 0); w32(0x418, 64 | 64 << 16); pw(0xA02D0C, B(3) | 7 | B(4) | 0x017F0000); pon(0xA02E54, 1);
    pw(0xA02C10, 0xFF); for (u32 i = 0; i < 8; i++) w32(0x1D00 + 32 * i, 0x80000008); on32(0x1E98, 2); if (fam == 7) poff(0x3010, 0x800); let(); return me.bad ? -EIO : 0;
}
// It has more firmware than memory, so it borrows some of ours and fetches pages from there
static struct dma_buf pg[33];
static int lend(void) {
    if (!fw.paging) return 0; int i = 0; while (i < fw.nrt && fw.rt[i].to != CUT2) i++; if (i + 2 >= fw.nrt) return stuck("its pages"); const struct sec *css = &fw.rt[i + 1], *s = &fw.rt[i + 2]; u32 pages = fw.paging / 4096, n = (pages + 7) / 8, last = pages - 8 * (n - 1); if (n > 32 || s->n > fw.paging) return stuck("its pages");
    struct m_pages m = { .flags = B(9) | B(8) | last, .size = 15, .n = n }; if (!pg[0].virt && dma_alloc(4096, &pg[0])) return -ENOMEM; memset(pg[0].virt, 0, 4096); memcpy(pg[0].virt, css->p, MIN(css->n, 4096u)); m.at[0] = (u32)(pg[0].phys >> 12);
    for (u32 k = 0; k < n; k++) { struct dma_buf *b = &pg[k + 1]; if (!b->virt && dma_alloc(32768, b)) return -ENOMEM; memset(b->virt, 0, 32768); if (k * 32768 < s->n) memcpy(b->virt, s->p + k * 32768, MIN(s->n - k * 32768, 32768u)); m.at[k + 1] = (u32)(b->phys >> 12); }
    return tell_it(C_PAGES, &m, sizeof m);
}

// ---- the newer way: we leave everything lying in memory with a note where it is, and it helps itself
static struct dma_buf im[90], iml, pn[66]; static int npn; static u32 pnsum;
static int spread(u64 *um, u64 *lm, u64 *vm) {
    u64 *to[3] = { lm, um, vm }; int part = 0, k = 0; for (int i = 0; i < fw.nrt; i++) { const struct sec *s = &fw.rt[i]; if (s->to == CUT || s->to == CUT2) { if (++part > 2) return stuck("its parts"); k = 0; continue; } if (k > 63) return stuck("its parts"); if (!im[i].virt && dma_alloc(s->n, &im[i])) return -ENOMEM; memcpy(im[i].virt, s->p, s->n); to[part][k++] = im[i].phys; if (!(i & 7)) bkl_breath(); } return 0;
}
static void latency(void) { u32 v = B(31) | 2 << 26 | 250 << 16 | B(15) | 2 << 10 | 250; if (card->alone) w32(0xD4, v); else if (fam == 22) { pw(0xA0348C, 15); pw(0xA03480, v); } }
static int load_new(void) {
    w32(8, ~0u); w32(0xC, 0); w32(0x5C, 2); w32(0x5C, 4); w32(8, ~0u); int r = nic(); if (r) return r; woke = inited = pnvmed = 0; memset(sku, 0, 12); u8 *base = info.virt; u64 at = info.phys; memset(base, 0, 16384); listen(B(0) | B(31));
    if (fam == 22) {
        struct m_ctx *c = (void *)base; c->mac = (u16)r32(0x28); c->size = sizeof *c / 4; c->flags = B(8) | 9 << 4 | 4 << 9; c->rfree = rxd.phys; c->rused = rxu.phys; c->rstat = rxs.phys; c->cmdq = q[0].d.phys; c->cmdn = 5; if ((r = spread(c->umac, c->lmac, c->virt))) return r;
        __atomic_thread_fence(__ATOMIC_SEQ_CST); w32(0x40, (u32)at); w32(0x44, (u32)(at >> 32)); if (!hold()) return -EIO; latency(); pw(0xA05C44, 1); let();
    } else {
        struct m_ctx3 *c = (void *)base; struct m_scratch *s = (void *)(base + 4096); s->mac = (u16)r32(0x28); s->size = sizeof *s / 4; s->flags = B(16) | B(17) | 0xC0000 | (card->alone ? 0 : 2); s->rfree = rxd.phys; if ((r = spread(s->umac, s->lmac, s->virt))) return r; if (!iml.virt && dma_alloc(fw.niml, &iml)) return -ENOMEM; memcpy(iml.virt, fw.iml, fw.niml);
        c->info = at + 8192; c->scratch = at + 4096; c->scratchn = sizeof *s; c->crhead = rxs.phys; c->trtail = at + 8192 + 2048; c->crtail = at + 8192 + 3072; c->mtr = q[0].d.phys; c->mcr = rxu.phys; c->mtrn = 5; c->mcrn = 9;
        __atomic_thread_fence(__ATOMIC_SEQ_CST); w32(0x118, (u32)at); w32(0x11C, (u32)(at >> 32)); w32(0x120, (u32)iml.phys); w32(0x124, (u32)(iml.phys >> 32)); w32(0x128, fw.niml); on32(0, 2);
        if (!hold()) return -EIO; latency(); pw(0xA05C44 + umac, 1); let();
    }
    if (!until(&woke, 1500) || woke < 0) return stuck(woke < 0 ? "the firmware woke up unhappy" : "waiting for the firmware"); listen(ALL); return me.bad ? -EIO : 0;
}
static struct dma_buf *rows(const u8 *b, long n) {      // every card has its own few pages in the .pnvm file. Finds ours, puts them in memory
    const u8 *p = b, *e = b + n; int mine = 0, fits = 0; npn = 0; pnsum = 0;
    while (p + 8 <= e) {
        u32 t = l32(p), l = l32(p + 4); p += 8; if (l > (u32)(e - p)) break;
        if (t == 64) { if (mine && fits && npn) break; mine = l >= 12 && !memcmp(p, sku, 12); fits = npn = 0; pnsum = 0; }
        else if (mine && t == 58 && l >= 4 && !fits) fits = l16(p) == (rev >> 4 & 0xFFF) && l16(p + 2) == (radio >> 12 & 0xFFF);
        else if (mine && t == 19 && l > 4 && l32(p) != 0xDDDDEEEE && npn < 64) { struct dma_buf *d = &pn[npn + 1]; if (d->virt && d->size < l - 4) { dma_free(d); d->virt = 0; } if (!d->virt && dma_alloc(l - 4, d)) return 0; memcpy(d->virt, p + 4, l - 4); npn++; pnsum += l - 4; }
        p += MIN((l + 3) & ~3u, (u32)(e - p));
    }
    if (!mine || !fits || !npn) return 0; if (!pn[0].virt && dma_alloc(4096, &pn[0])) return 0; memset(pn[0].virt, 0, 4096); for (int i = 0; i < npn; i++) ((u64 *)pn[0].virt)[i] = pn[i + 1].phys; return &pn[0];
}
static int extras(void) {
    if (!sku[0] && !sku[1] && !sku[2]) return 0; char path[96]; snprintf(path, 96, DIR "%s.pnvm", fname); long n = 0; u8 *b = slurp(path, &n); if (!b) { kprintf("[wifi] %s isn't here, trying without\n", path); return 0; }
    struct dma_buf *d = rows(b, n); big_free(b); struct m_scratch *s = (void *)((u8 *)info.virt + 4096); if (d && (can(F_PIECES) || npn == 1)) { s->pnvm = can(F_PIECES) ? d->phys : pn[1].phys; s->pnvmn = pnsum; __atomic_thread_fence(__ATOMIC_SEQ_CST); } else kprintf("[wifi] nothing about this card in %s\n", path);
    if (!hold()) return -EIO; pw(0xA05C04 + umac, B(20)); let(); return until(&pnvmed, 2000) ? 0 : stuck("its extra settings");
}

// ---- what's burned into the card: its address, its antennas and where it may talk
static u8 *nv[16]; static u32 nvn[16]; static int known, lar; static u8 chs[64]; static int nchs; static u32 chflags[64];
static u32 word(int s, u32 i) { return nv[s] && i * 2 + 2 <= nvn[s] ? l16(nv[s] + i * 2) : 0; }
static int fine(const u8 *m) { static const u8 none[6], fake[6] = { 2, 0xCC, 0xAA, 0xFF, 0xEE, 0 }; return !(m[0] & 1) && memcmp(m, none, 6) && memcmp(m, fake, 6); }
static void swapped(u32 a, u32 b, u8 *m) { m[0] = (u8)(a >> 24); m[1] = (u8)(a >> 16); m[2] = (u8)(a >> 8); m[3] = (u8)a; m[4] = (u8)(b >> 8); m[5] = (u8)b; }
static void channels(u32 (*flags)(int), int hi) {
    nchs = 0; for (int i = 0, c = 1; c <= 181; i++) { u32 f = flags(i); if (f & 1 && (c <= 14 || hi)) { chs[nchs] = (u8)c; chflags[nchs++] = f; } c = c < 14 ? c + 1 : c == 14 ? 36 : c == 144 ? 149 : fam == 7 && c == 64 ? 100 : c + 4; if (fam == 7 && c > 165) break; }
    if (!nchs) { static const u8 all[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 36, 40, 44, 48, 149, 153, 157, 161 }; nchs = sizeof all; memcpy(chs, all, sizeof all); kprintf("[wifi] the card doesn't say which channels it knows, trying the usual ones\n"); }
}
static u32 oldflags(int i) { return sdp ? word(8, (u32)i) : fam == 7 ? word(1, 0x20 + (u32)i) : word(3, (u32)i); }
static int burned_old(void) {
    if (known) return 0; static const u8 list_[] = { 0, 1, 3, 4, 5, 8, 10, 11, 12 }; u8 *a = kmalloc(2100); if (!a) return -ENOMEM;
    for (u32 k = 0; k < sizeof list_; k++) {
        int s = list_[k]; u8 *b = kmalloc(16384); u32 n = 0; if (!b) { kfree(a); return -ENOMEM; }
        while (n < 16384) { struct PK { u8 op, target; u16 what, off, len; } m = { 0, 0, (u16)s, (u16)n, 2048 }; hush_up = 1; int r = ask(C_NVM, &m, 8, a, 2100); hush_up = 0; if (me.bad) { kfree(a); kfree(b); return -EIO; } if (r < 8) break; u32 l = l16(a + 2); if (l16(a + 6) || l16(a) != n || l > (u32)r - 8 || n + l > 16384) break; memcpy(b + n, a + 8, l); n += l; if (l < 2048) break; }
        kfree(nv[s]); nv[s] = 0; if (n) { nv[s] = b; nvn[s] = n; } else kfree(b);
    }
    kfree(a); u32 cfg, skus, tx, rx; u8 *m = me.mac;
    if (fam == 7) { cfg = word(1, 1); skus = word(1, 2); tx = cfg >> 8 & 15; rx = cfg >> 12 & 15; for (u32 i = 0; i < 3; i++) { u32 w = word(0, 0x15 + i); m[i * 2] = (u8)(w >> 8); m[i * 2 + 1] = (u8)w; } }
    else {
        cfg = word(12, 0) | word(12, 1) << 16; skus = word(12, 2) | word(12, 3) << 16; tx = cfg >> 24 & 15; rx = cfg >> 28; lar = (int)(word(3, word(1, 0) < 0xE39 ? 0x4C7 : 0x507) & 7); if (nv[11] && nvn[11] >= 8) memcpy(m, nv[11] + 2, 6);
        if (!fine(m) && hold()) { swapped(pr(0xA03080), pr(0xA03084), m); let(); }
    }
    if (!fine(m)) return stuck("reading its address"); txant = fw.phy >> 16 & 15; rxant = fw.phy >> 20 & 15; if (tx) txant &= tx; if (rx) rxant &= rx; if (!txant) txant = 1; if (!rxant) rxant = 1; channels(oldflags, !skus || skus & 2); known = 1; return 0;
}
static u8 *newinfo; static u32 newflags(int i) { return l32(newinfo + 28 + i * 4); }
static int burned_new(void) {
    if (known) return 0; u8 *b = kzalloc(600); if (!b) return -ENOMEM; u32 z = 0; int r = ask(C_NVMINFO, &z, 4, b, 600); if (r < 28 + 51 * 4) { kfree(b); return r < 0 ? r : stuck("reading what it can do"); }
    u32 tx = l32(b + 12), rx = l32(b + 16); lar = (int)l32(b + 20); u8 *m = me.mac; swapped(r32(0x388), r32(0x38C), m); if (!fine(m)) swapped(r32(0x380), r32(0x384), m); if (!fine(m)) { kfree(b); return stuck("reading its address"); }
    txant = fw.phy >> 16 & 15; rxant = fw.phy >> 20 & 15; if (tx) txant &= tx; if (rx) rxant &= rx; if (!txant) txant = 1; if (!rxant) rxant = 1; newinfo = b; channels(newflags, l32(b + 8) & 2); newinfo = 0; kfree(b); known = 1; return 0;
}

// ---- the first conversation
static int smart(int on) {      // how long it may sit on a frame to hand us several at once
    if (api(A_SMART)) return 0; static const u32 t[5][2] = { { 2016, 320 }, { 2016, 320 }, { 10016, 2016 }, { 2016, 320 }, { 2016, 320 } }; struct m_smart m; m.state = on ? 1 : 3; m.mark[0] = 4096; m.mark[1] = on ? 4096 : 8192;
    for (int i = 0; i < 5; i++) for (int j = 0; j < 2; j++) { m.slow[i][j] = 1000000; m.fast[i][j] = t[i][j]; } return tell_it(C_SMART, &m, sizeof m);
}
static int tune_up(int first) { u32 m[3] = { fw.phy | (card->id == 0x31DC ? B(31) : 0), fw.cal[first][0], fw.cal[first][1] }; return tell_it(C_PHYCFG, m, 12); }
static int radio_to(int act, u32 id, int mid, int wide, int side) {
    static const signed char off[] = { 0, 2, -2, 6, -6 }; int d = off[side], ch = mid + d; u8 band = ch <= 14, pos = wide == 2 ? (d == -6 ? 1 : d == -2 ? 0 : d == 2 ? 4 : 5) : wide == 1 && d > 0 ? 4 : 0; u32 rx = rxant << 1 | B(10) | B(12); int rlc = fam >= 22 && ver(C_RLC, 0) == 2;
    if (fam >= 22) { struct m_phyn m = { .id = id, .action = (u32)act, .ch = (u32)ch, .band = band, .width = (u8)wide, .pos = pos, .lmac = can(F_CDB) && !band, .rx = rlc ? 0 : rx }; int r = tell_it(C_PHY, &m, sizeof m); if (r || !rlc || act == DEL) return r; struct m_rlc l = { .phy = id, .rx = rx }; return tell_it(C_RLC, &l, sizeof l); }
    if (can(F_UHB)) { struct m_phyu m = { .id = id, .action = (u32)act, .ch = (u32)ch, .band = band, .width = (u8)wide, .pos = pos, .tx = txant, .rx = rx }; return tell_it(C_PHY, &m, sizeof m); }
    struct m_phy m = { .id = id, .action = (u32)act, .ch = (u8)ch, .band = band, .width = (u8)wide, .pos = pos, .tx = txant, .rx = rx }; return tell_it(C_PHY, &m, sizeof m);
}
static int lane(int k, int sta, int tid, int fifo) {     // opens a ring for sending
    if (fam < 22) { if (!hold()) return -EIO; w32(0x460, (u32)k << 8); let(); q[k].head = q[k].tail = 0; struct m_txq m = { .sta = (u8)sta, .tid = (u8)tid, .q = (u8)k, .on = 1, .fifo = (u8)fifo, .win = 64 }; return tell_it(C_QUEUE, &m, sizeof m); }
    struct ring *r = &q[k]; r->head = r->tail = r->hw = 0; memset(r->d.virt, 0, 65536); memset(r->bc.virt, 0, 4096); u16 a[4] = { 0 }; struct m_nqueue m = { .sta = 1, .tid = (u8)tid, .size = 5, .bytes = r->bc.phys, .ring = r->d.phys }; int n = ask(C_NQUEUE, &m, sizeof m, a, 8); if (n < 0) return n;
    if (n < 6 || a[0] != k || a[2]) { kprintf("[wifi] asked for ring %d, got %d at %d\n", k, a[0], a[2]); return -EIO; } return 0;
}
static u32 sta_size(void) { return api(A_STA) || fam >= 22 ? 48 : 44; }
static int latencies(void) {
    if (fam < 22 && !can(F_SOC)) return 0; u32 m[2] = { card->alone, fam == 9 ? card->id == 0x31DC ? 670 : 650 : 0 }; if (fam >= 22 && !card->alone) switch (card->id) { case 0x02F0: case 0x06F0: case 0xA0F0: m[0] = 1 << 2; m[1] = 500; break; case 0x34F0: case 0x3DF0: case 0x4DF0: m[0] = 3 << 2; m[1] = 1820; break; default: m[0] = 2 << 2 | 2; m[1] = 12000; }
    return tell_it(C_SOC, m, 8);
}
static int common(void) {       // the same for all of them, in the order they like
    u32 z[8] = { 0 }; int r; if (can(F_DQA) && (r = tell_it(C_DQA, z, 4))) return r;
    if (fam < 22) {
        if ((r = lane(1, 1, 8, 5))) return r; struct m_sta s = { .mac = 4, .sta = 1, .type = api(A_STA) ? 4 : 0, .queues = B(1), .notx = 0xFFFF }; if ((r = okay(C_ADDSTA, &s, sta_size(), 1, 255))) return r;
        for (u32 i = 0; i < 3; i++) if ((r = radio_to(ADD, i, 1, 0, 0))) return r; if (fam == 7 && (r = tell_it(C_BACKOFF, z, 4))) return r;
    }
    if (ltr) { z[0] = 1; if ((r = tell_it(C_LTR, z, 32))) return r; z[0] = 0; } if (can(F_HEAT) && (r = tell_it(C_HEAT, z, 20))) return r;
    z[0] = fam < 22; if ((r = tell_it(C_POWER, z, 4))) return r; z[0] = 0;
    if (can(F_LAR) && (fam != 8 || lar)) { struct m_country m = { .cc = 0x5A5A, .from = api(A_COUNTRY) || can(F_COUNTRIES) ? 0x10 : 0 }; if ((r = tell_it(C_COUNTRY, &m, can(F_COUNTRIES) || fam >= 22 ? 28 : 4))) return r; }
    if (fam >= 22) { struct PK { u8 cam, all, sta, r; u32 tx, rx; } m = { .sta = ver(C_SCANCFG, 0) < 5 ? 0xFF : 0, .tx = txant, .rx = rxant }; if ((r = tell_it(C_SCANCFG, &m, 12))) return r; }
    else if (can(F_USCAN)) {
        memset(big, 0, 512); struct m_scancfg *m = (void *)big; int n = MIN(nchs, fw.nch); m->tx = txant; m->rx = rxant; m->rates = 0x0FFF0FFF; m->active = 10; m->passive = 110; m->frag = 44; m->slow = 90; memcpy(m->me, me.mac, 6); m->sta = 1; memcpy(big + sizeof *m, chs, (u64)n);
        m->flags = 1 | 8 | B(8) | B(9) | B(10) | B(11) | B(13) | B(14) | B(15) | B(17) | (u32)n << 26; if ((r = tell_it(C_SCANCFG, m, sizeof *m + (u32)fw.nch))) return r;
    }
    if (fam < 22) { static const u8 fifo[4] = { 1, 0, 2, 3 }; for (int i = 0; i < 4; i++) if ((r = lane(5 + i, 0, 0, fifo[i]))) return r; }
    u32 b[15] = { 0 }; return tell_it(C_BEACONS, b, api(A_DWELL2) || fam >= 22 ? 60 : 44);
}
static int boot_old(void) {
    int r = load_old(fw.init, fw.ninit); if (r) return r; u32 bt[2] = { 3, 0x10 }; if (fam == 7 && (r = tell_it(C_BT, bt, 8))) return r; if ((r = burned_old()) || (r = smart(0)) || (r = tell_it(C_TXANT, &txant, 4)) || (r = tune_up(1))) return r; if (!until(&inited, 2000)) return stuck("the radio looking at itself");
    stop_hw(); if ((r = start_hw()) || (r = load_old(fw.rt, fw.nrt)) || (r = lend()) || (r = tell_it(C_TXANT, &txant, 4))) return r;
    for (int i = 0; i < 20; i++) if (cal[i].b) { if ((r = tell_it(C_PHYDB, cal[i].b, cal[i].n))) return r; } if ((r = tune_up(0)) || (r = tell_it(C_BT, bt, 8)) || (r = latencies())) return r; return common();
}
static int boot_new(void) {
    int r = load_new(); if (r || (fam == 210 && (r = extras()))) return r; u32 v = 2, bt[2] = { 3, 0 }; if ((r = tell_it(C_EXTCFG, &v, 4))) return r; v = 0; if ((r = tell_it(C_NVMDONE, &v, 4))) return r; if (!until(&inited, 2000)) return stuck("the radio looking at itself");
    if ((r = burned_new()) || (r = tell_it(C_TXANT, &txant, 4)) || (r = tell_it(C_BT, bt, 8)) || (r = latencies())) return r; return common();
}
static int made, prot; static void hush(void) { w32(0xC, 0); }
static void stop(void) { live = 0; made = 0; if (R) stop_hw(); }
static int start(void) {
    where[0] = 0; me.bad = gone = ones = live = made = held = cmdheld = onair = 0; errtab = 0; int r = rings(); if (r) return r; if (r32(0x28) == ~0u) { gone = 1; return stuck("saying hello, the card isn't there"); } if ((r = fw_read())) return r; rings_reset();
    r = start_hw(); if (!r) r = fam >= 22 ? boot_new() : boot_old(); if (r || me.bad) { if (!where[0]) stuck("the first conversation"); stop_hw(); return r ? r : -EIO; }
    static int once; if (!once++) kprintf("[wifi] %s runs firmware %s, %d channels, antennas %x/%x%s\n", card->name, fw.is, nchs, txant, rxant, mld ? ", new manners" : ""); live = 1; return 0;
}

// ---- looking around. It goes through the channels on its own and hands us everything it hears
static u8 *ie(u8 *p, int id, const void *d, u32 n) { *p++ = (u8)id; *p++ = (u8)n; memcpy(p, d, n); return p + n; }
static void question(u16 *h, int newer) {     // what it calls out, with holes where the band's own part goes
    u8 *b = (u8 *)(h + (newer ? 10 : 8)), *p = b, *s; memset(b, 0, 24); b[0] = 0x40; memset(b + 4, 255, 6); memcpy(b + 10, me.mac, 6); memset(b + 16, 255, 6); p = ie(b + 24, 0, "", 0); h[0] = 0; h[1] = (u16)(p - b); u16 *band = h + 2, *all = h + (newer ? 8 : 6);
    s = p; p = ie(p, 1, "\x82\x84\x8B\x96\x0C\x12\x18\x24", 8); p = ie(p, 50, "\x30\x48\x60\x6C", 4); if (can(F_DS)) p = ie(p, 3, "", 1); band[0] = (u16)(s - b); band[1] = (u16)(p - s);
    s = p; p = ie(p, 1, "\x8C\x12\x98\x24\xB0\x48\x60\x6C", 8); band[2] = (u16)(s - b); band[3] = (u16)(p - s); s = p; u8 ht[26] = { 0x2C, 0, 3 | 4 << 2, 0xFF }; p = ie(p, 45, ht, 26); all[0] = (u16)(s - b); all[1] = (u16)(p - s);
}
static int hunt(const char *name, int len, int on) {
    memset(big, 0, 4096); u32 n, slow = on ? 120 : 0; int id = C_SCANREQ, k = MIN(nchs, fw.nch); struct m_ssid *ss;
    if (fam >= 22) {
        struct m_scan *m = (void *)big; n = sizeof *m; int v17 = ver(C_SCANREQ, 0) >= 16; m->ooc = m->prio = 6; m->flags = B(1) | B(2) | B(7) | (len ? 0 : B(11)); m->active[0] = m->active[1] = 10; m->passive[0] = m->passive[1] = 110; m->ad2 = 2; m->ad5 = 8; m->social = 10; m->budget = on ? 100 : 300; for (int i = 0; i < 2; i++) { m->out[i] = m->pause[i] = slow; }
        m->chflags = 0x20; m->n = (u8)MIN(k, 67); m->aps[0] = 10; m->aps[1] = 2; for (int i = 0; i < m->n; i++) { u32 b = chs[i] <= 14; m->c[i].ch = chs[i]; m->c[i].flags = (len ? 1 : 0) | (v17 ? b << 30 : 0); m->c[i].a = v17 ? 0x80 : (u8)b; m->c[i].b = 1; } m->plan[0].n = 1; question((u16 *)&m->p, 1); ss = m->ssid;
    } else if (can(F_USCAN)) {
        u8 *c; u16 fl = B(2) | B(5) | (len ? B(4) : B(3)) | (api(A_DWELL) ? B(13) : B(10));
        if (api(A_DWELL2)) { struct m_uscan8 *m = (void *)big; m->ooc = m->prio = 2; m->flags = fl; m->flags2 = 2; m->active[0] = 10; m->passive[0] = 110; m->aps = 2; m->social = 10; m->budget = len ? 100 : 300; m->out[0] = m->pause[0] = slow; m->n = (u8)k; c = big + sizeof *m; }
        else { struct m_uscan7 *m = (void *)big; m->ooc = m->prio = 2; m->flags = fl; m->active = 10; m->passive = 110; m->frag = 44; m->aps = 2; m->social = 10; m->budget = len ? 100 : 300; m->out[0] = m->pause[0] = slow; m->n = (u8)k; c = big + sizeof *m; }
        for (int i = 0; i < k; i++) { struct m_uchan *x = (struct m_uchan *)c + i; x->ch = chs[i]; x->n = 1; x->flags = len && !on; } struct m_tail *t = (void *)(c + (u32)fw.nch * sizeof(struct m_uchan)); t->plan[0].n = 1; question((u16 *)&t->p, 0); ss = t->ssid; n = (u32)((u8 *)(t + 1) - big);
    } else {
        struct m_lscan *m = (void *)big; id = C_LSCAN; m->n = (u8)k; m->active = 10; m->passive = 110; m->frag = 44; m->slow = 90; m->rxchain = (u16)(rxant << 1 | rxant << 7 | rxant << 4 | 1); m->flags = 1 | 8 | 0x80 | (len ? 4 : 2); m->out = m->pause = slow; m->band = 1; m->filter = B(2) | B(6); m->prio = 2; m->iters = 1;
        for (int i = 0; i < 2; i++) { m->tx[i].flags = B(13) | B(12); m->tx[i].rate = code(i ? 4 : 0, 0); m->tx[i].sta = 1; m->opt[i].full = 1; } m->plan[0].n = m->plan[0].full = 1; struct m_lchan *x = (void *)m->rest; for (int i = 0; i < k; i++) { x[i].ch = chs[i]; x[i].n = 1; x[i].flags = B(28) | (len && !on ? 2 : 0); } struct m_probe1 *p = (void *)(x + fw.nch); question((u16 *)p, 0); ss = m->ssid; n = (u32)((u8 *)(p + 1) - big);
    }
    if (len) { ss[0].id = 0; ss[0].n = (u8)len; memcpy(ss[0].s, name, (u64)len); } if (n > 4088) return broke("a question that's too long"); scanned = 0; if (tell_it(id, big, n)) return broke("looking around"); if (until(&scanned, on ? 20000 : 10000)) return 0; return me.bad || gone ? -EIO : broke("waiting for it to look around");
}

// ---- being with somebody
static u32 slot_us(void) { return five || !who.slow ? 9 : 20; }
static void lanes(struct m_ac *a) {       // who goes first
    static const u8 old[4] = { 3, 2, 1, 0 }, nw[4] = { 4, 3, 2, 1 }; for (int i = 0; i < 4; i++) { u32 e = who.edca[i], f = fam >= 22 ? nw[i] : old[i], us = e & 255, sifs = five ? 16 : 10; a[f].min = (u16)((1 << (e >> 8 & 15)) - 1); a[f].max = (u16)((1 << (e >> 12 & 15)) - 1); a[f].aifsn = (u8)MAX((us > sifs ? us - sifs : 0) / slot_us(), 2u); a[f].fifos = (u8)(1 << f); a[f].txop = (u16)((e >> 16) * 32); }
}
static u32 acks(int ofdm) { return ofdm ? 0x15 & (who.rates >> 4 | (five ? 0x15 : 1)) : five ? 0 : (who.rates & 15) | 1; }
static int mac_to(int act, int in) {
    if (mld) { struct m_nmac m = { .id = 0, .action = (u32)act, .type = 5, .filter = B(2) | (in ? 0 : B(3)), .assoc = (u8)in, .aid = in ? who.aid : 0 }; memcpy(m.me, me.mac, 6); if (act == DEL) { memset(&m, 0, sizeof m); m.action = DEL; } return tell_it(C_NMAC, &m, sizeof m); }
    struct m_mac m = { .action = (u32)act, .type = 5, .cck = acks(0), .ofdm = acks(1), .slot = slot_us() == 9 ? 0x10 : 0, .filter = B(2) | (in ? 0 : B(6)), .qos = 1 | (who.mcs || who.vht ? 2 : 0) }; memcpy(m.me, me.mac, 6); memcpy(m.ap, who.mac, 6); lanes(m.ac); if (prot) m.protect = (who.mcs || who.vht ? B(23) | B(24) : 0) | (five ? 0 : B(3));
    if (in) { u32 bi = bc.bi ? bc.bi : 100, left = bc.left * bi * 1024, d = bi * (bc.dtim ? bc.dtim : 1); m.assoc = 1; m.dtim_at = bc.at + left; m.dtim_tsf = bc.tsf + left; m.bi = bi; m.bi_inv = 0xFFFFFFFFu / bi; m.dtim = d; m.dtim_inv = 0xFFFFFFFFu / d; m.listen = 10; m.aid = who.aid; m.heard = bc.at; } return tell_it(C_MAC, &m, sizeof m);
}
static int bind(int act) { struct m_bind m = { .action = (u32)act, .mac = { 0, ~0u, ~0u }, .lmac = can(F_CDB) && five }; return okay(C_BIND, &m, can(F_CDB) || fam >= 22 ? 28 : 24, 0, ~0u); }
static int link_to(int act, u32 what, int on) {
    struct m_nlink m = { .action = (u32)act, .what = what, .on = (u32)on }; if (act != DEL) memcpy(m.me, me.mac, 6); if (act == MOD) { m.cck = acks(0); m.ofdm = acks(1); m.slot = slot_us() == 9; lanes(m.ac); m.qos = 1 | (who.mcs || who.vht ? 2 : 0); if (prot) m.protect = (who.mcs || who.vht ? 2 | 4 : 0) | (five ? 0 : 1); m.bi = bc.bi ? bc.bi : 100; m.dtim = m.bi * (bc.dtim ? bc.dtim : 1); } return tell_it(C_NLINK, &m, sizeof m);
}
static int friend(int again) {
    int r, ht = who.mcs || who.vht; if (mld) { if (!again && (r = link_to(ADD, 0, 0))) return r; if ((r = link_to(MOD, again ? 31 : 3, 1))) return r; struct m_nsta m = { .aid = again ? who.aid : 0 }; memcpy(m.mld, who.mac, 6); memcpy(m.addr, who.mac, 6); if (ht) { m.gap = who.density; m.size = 3; } return tell_it(C_NSTA, &m, sizeof m); }
    struct m_sta m = { .mod = (u8)again, .mask = 3u << 26 | 3u << 28 }; memcpy(m.addr, who.mac, again ? 0 : 6); if (fam < 22) { m.notx = 0xFFFF; m.queues = 15 << 5; if (again) m.state = 0x80 | 2; } if (ht && again) { m.mask |= 15u << 19 | 7u << 23; m.flags = 3u << 19 | (u32)who.density << 23 | (u32)who.wide << 26; } return okay(C_ADDSTA, &m, sta_size(), 1, 255);
}
static int share(int on) {
    if (fam >= 22 || can(F_NOQUOTA)) return 0; u32 m[16] = { 0 }, w = api(A_QUOTA) ? 4 : 3; m[1] = on ? 128 : 0; for (u32 i = 1; i < 4; i++) m[i * w] = ~0u; return tell_it(C_QUOTA, m, 16 * w);
}
static int keep_air(int on) {     // for a moment nobody else gets the radio, or the hellos wouldn't make it out
    u32 a[3] = { 0 }; if (fam >= 22) { struct m_protect m = { .action = on ? ADD : DEL, .len = on ? 900 : 0 }; return tell_it(C_PROTECT, &m, sizeof m); } static u32 uid; if (!on) { struct m_time m = { .action = DEL, .id = uid }; return tell_it(C_TIME, &m, sizeof m); }
    struct m_time m = { .action = ADD, .every = 1, .delay = 50, .len = 900, .times = 1, .how = 1 | 2 | B(11) }; int r = ask(C_TIME, &m, sizeof m, a, 12); if (r < 0) return r; uid = a[2]; return a[0] ? -EIO : 0;
}
enum { M_PHY = 1, M_MAC = 2, M_BIND = 4, M_FRIEND = 8, M_AIR = 16, M_LANE = 32, M_FAST = 64, M_IN = 128 };
static void aim(const struct wlpeer *p) {
    who = *p; prot = p->prot; five = p->ch > 14; memset(&bc, 0, sizeof bc); onair = 0; int lo = 0; while (lo < 11 && !(who.rates >> lo & 1)) lo++; if (five && lo < 4) lo = 4; memset(&rc, 0, sizeof rc); rc.r = rc.lo = rc.hi = rc.last = lo; rc.wait = 2; int nw = fam >= 22;
    if (radio_to(nw ? ADD : MOD, 0, want.ch + (want.side == 1 ? 2 : want.side == 2 ? -2 : want.side == 3 ? 6 : want.side == 4 ? -6 : 0), 0, 0)) goto no; made |= M_PHY; if (!nw) speeds(1); if (mac_to(ADD, 0)) goto no; made |= M_MAC; if (!mld) { if (bind(ADD)) goto no; made |= M_BIND; }
    if (friend(0)) goto no; made |= M_FRIEND; if (nw) { if (lane(1, 0, 15, 0)) goto no; made |= M_LANE; } if (keep_air(1)) goto no; made |= M_AIR; until(&onair, 300); if (!me.bad) return;
no: if (!me.bad) broke("turning towards a network");
}
static void leave(void) {
    int nw = fam >= 22, s = made; made = 0; if (!s) return; if (s & M_AIR && onair != 2) { hush_up = 1; keep_air(0); hush_up = 0; }
    if (s & M_IN) { if (smart(0)) goto no; if (share(0) || mac_to(MOD, 0)) goto no; if (!nw && radio_to(MOD, 0, want.ch <= 14 ? want.ch : 36, 0, 0)) goto no; }
    if (s & M_FRIEND) {
        if (!mld) { struct m_sta m = { .mod = 1, .flags = B(12), .mask = B(12) }; if (okay(C_ADDSTA, &m, sta_size(), 1, 255)) goto no; struct { u32 sta; u16 tids, r; } f = { 0, 0xFFFF, 0 }; if (tell_it(C_FLUSH, &f, 8)) goto no; for (int t = 0; !nw && t < 50; t++) { int busy = 0; for (int i = 5; i < 9; i++) busy |= q[i].head != q[i].tail; if (!busy || me.bad) break; nap(2); } m.flags = 0; if (okay(C_ADDSTA, &m, sta_size(), 1, 255)) goto no; }
        if (s & M_FAST) { struct m_nqueue m = { .op = 1, .sta = 1 }; if (tell_it(C_NQUEUE, &m, sizeof m)) goto no; } if (s & M_LANE) { struct m_nqueue m = { .op = 1, .sta = 1, .tid = 15 }; if (tell_it(C_NQUEUE, &m, sizeof m)) goto no; }
        u32 z = 0; if (tell_it(mld ? C_NSTADEL : C_DELSTA, &z, 4)) goto no; if (mld && (link_to(MOD, 1, 0) || link_to(DEL, 0, 0))) goto no;
    }
    if (s & M_BIND && bind(DEL)) goto no; if (s & M_MAC && mac_to(DEL, 0)) goto no; if (s & M_PHY && radio_to(nw ? DEL : MOD, 0, 1, 0, 0)) goto no; return;
no: if (!me.bad) broke("letting go of a network");
}
static int top(u32 m) { int i = -1; while (m) { i++; m >>= 1; } return i; }
static void join(const struct wlpeer *p) {
    if (!p) { leave(); return; } if (!made || me.bad) return; who = *p; int nw = fam >= 22, dt; for (int i = 0; i < 60 && !bc.seen && !me.bad; i++) nap(5);
    if (radio_to(MOD, 0, want.ch, want.wide, want.side) || friend(1) || mac_to(MOD, 1) || smart(1)) goto no; made |= M_IN; struct m_mcast c = { .own = 1, .all = 1 }; memcpy(c.ap, who.mac, 6); if (tell_it(C_MCAST, &c, sizeof c)) goto no;
    dt = 3 * (bc.dtim ? bc.dtim : 1) * (bc.bi ? bc.bi : 100); struct m_macpow w = { .flags = nw ? 0 : 1, .alive = (u16)((MAX(dt, 25000) + 999) / 1000) }; if (tell_it(C_MACPOWER, &w, sizeof w)) goto no;
    if (share(1)) goto no;
    if (nw) {
        struct m_tlc t = { .width = who.wide, .mode = who.vht ? 2 : who.mcs ? 1 : 0, .chains = (u8)(txant & 1 ? 1 : 2), .sgi = who.sgi ? (u8)(1 << who.wide) : 0, .old = (u16)who.rates, .most = who.vht ? 3895 : who.mcs ? 3839 : 2304 }; t.ht[0][0] = who.vht ? who.vht & (who.wide ? 0x3FF : 0x1FF) : who.mcs & 255; if (tell_it(C_TLC, &t, sizeof t)) goto no;
        if (who.mcs || who.vht) { if (lane(2, 0, 0, 0)) goto no; made |= M_FAST; }
    } else {
        int base = who.vht ? R_VHT : who.mcs ? R_HT : 0, t = top(who.vht ? who.vht : who.mcs ? who.mcs & 255u : who.rates & 0xFFF); if (who.vht && !who.wide) t = MIN(t, 8); if (base) rc.lo = base; rc.hi = base + t; rc.r = MAX(rc.lo, base ? base + MIN(t, 4) : MIN(rc.hi, five ? 8 : 6)); rc.n = rc.bad = rc.up = 0; rc.at = now_ns(); speeds(1);
    }
    if (!me.bad) return;
no: if (!me.bad) broke("settling in");
}
static int ba(int tid, int on, int ssn, int win) {
    int r; if (fam >= 22 && can(F_BAID)) { struct m_baid m = { .action = on ? 0 : 2, .sta = 1, .tid = (u8)tid, .ssn = (u16)ssn, .win = (u16)win }; if (!on) m.ssn = m.win = 0; r = say(C_BAID, &m, sizeof m); }
    else { struct m_sta m = { .mod = 1, .state = on ? 8 : 0x10 }; if (on) { m.addba = (u8)tid; m.ssn = (u16)ssn; m.win = (u16)win; } else m.delba = (u8)tid; r = say(C_ADDSTA, &m, sta_size()); } return r < 0 ? r : 0;
}

// ---- sending
static int lane_of(int k) { static const u8 m[] = { 6, 5, 7, 8, 8 }; return fam < 22 ? m[k] : k == WQ_BE && made & M_FAST ? 2 : 1; }
static u8 *room(int k) { struct ring *r = &q[k]; return me.bad || gone || ((r->head - r->tail) & 255) > 120 ? 0 : (u8 *)r->b.virt + r->head % NBUF * 2048; }
static u8 *slot(int k) { return live ? room(lane_of(k)) : 0; }
static u32 said(int r) { return fam < 22 ? code(r, 0) : ant() << 14 | (r < 4 ? (u32)r : B(8) | (u32)(r - 4)); }
static void send(int wk, u32 n, int tid, int how) {
    int nw = fam >= 22, k = lane_of(wk); struct ring *r = &q[k]; u8 *f = (u8 *)r->b.virt + r->head % NBUF * 2048; if (nw && k == 2 && (tid || !(f[0] & 0x80))) { u8 *g = room(1); if (!g) return; memcpy(g, f, n); f = g; k = 1; r = &q[1]; } if (n > 2048 || n < 24) return;
    u32 i = r->head, s = i % NBUF, h = hlen(f), pad = h & 3 ? 2 : 0, t; u64 fa = r->b.phys + s * 2048, ca = r->c.phys + s * 256; u8 *c = (u8 *)r->c.virt + s * 256; int multi = f[4] & 1, data = (f[0] & 0x4C) == 8, slow = !data || multi || how & WF_SAFE, first = nw ? 20 : 16, low = five ? 4 : 0; memset(c, 0, 4 + 56 + 32); c[0] = C_TX; c[2] = (u8)i; c[3] = (u8)k;
    if (!nw) {
        struct m_tx *m = (void *)(c + 4); t = sizeof *m; m->len = (u16)n; m->off = pad ? B(13) : 0; m->flags = B(12) | (multi ? 0 : 8) | (how & WF_RTS ? 1 : 0) | ((f[0] & 0x8C) == 0x88 ? 0 : B(13)) | (pad ? B(20) : 0) | (slow ? 0 : 0x10); m->rate = slow ? said(low) : code(rc.r, 0); m->life = ~0u; m->back = (u32)(ca + 12); m->backhi = (u8)((ca + 12) >> 32);
        m->rts = 3; m->data = slow ? 3 : 7; m->tid = (f[0] & 0x8C) == 0x88 ? f[24] & 15 : 8; m->pm = (f[0] & 0xEC) == 0 ? 3 : (f[0] & 0x0C) == 0 ? 2 : 0;
    } else {
        u32 fl = 2 | (slow ? 1 : 0) | (rc.at || !data ? 0 : 4), off = pad ? B(13) | (h / 2) << 8 : 0; if (fam == 22) { struct m_tx2 *m = (void *)(c + 4); t = sizeof *m; m->len = (u16)n; m->off = (u16)off; m->flags = fl; m->rate = slow ? said(low) : 0; } else { struct m_tx3 *m = (void *)(c + 4); t = sizeof *m; m->len = (u16)n; m->flags = (u16)fl; m->off = off; m->rate = slow ? said(low) : 0; }
    }
    memcpy(c + 4 + t, f, h); piece(r, i, 0, ca, (u32)first); piece(r, i, 1, ca + (u32)first, 4 + t + h + pad - (u32)first); if (n > h) piece(r, i, 2, fa + h, n - h); int tbs = n > h ? 3 : 2; pieces(r, i, tbs); weigh(k, i, n, tbs); nsent++; ring_bell(k);
}

static int chan(int ch, int wide, int side, int quick) { (void)quick; want.ch = ch; want.wide = wide; want.side = side; return 0; }
static int tune(void) { return 0; } static void scan(int on) { (void)on; } static void tick(int dbm) { (void)dbm; } static int rate(void) { return fam >= 22 ? rc.last : rc.r; }
static int tell(char *b, int n) {
    return snprintf(b, (u64)n, "chip=%s\nfirmware=%s\nrev=%x\nradio=%x\nirqs=%d\npolled=%d\nheard=%u\nsent=%u\nunanswered=%u\ncrashes=%d\nrate=%d\nstuck=%s\n", card->name, fw.is, rev, radio, irqs, me.mute, nheard, nsent, nfail, crashed, rate(), where);
}
static struct wl me = { .chip = chip, .wide = 2, .small = 1, .nobat = 1, .start = start, .stop = stop, .chan = chan, .tune = tune, .scan = scan, .aim = aim, .join = join, .tick = tick, .slot = slot, .send = send, .poll = pump, .tell = tell, .rate = rate, .hunt = hunt, .ba = ba };
struct wl *iwl_find(void) {
    static struct pci_dev all[64]; int n = pci_list(all, 64); struct pci_bar b;
    for (int i = 0; i < n && !card; i++) if (all[i].vendor == 0x8086 && all[i].class == 2 && all[i].subclass == 0x80) for (u32 k = 0; k < sizeof cards / sizeof *cards; k++) if (cards[k].id == all[i].device) { card = &cards[k]; pd = all[i]; break; }
    if (!card) return 0; fam = card->fam; sdp = card->id == 0x24FB; reachable = fam == 210 ? 0xFFFFFF : 0xFFFFF; umac = fam == 210 ? 0x300000 : 0;
    for (u8 c = (u8)pci_read16(&pd, 0x34), t = 0; c >= 0x40 && t < 32; t++) { u16 h = pci_read16(&pd, c); if ((h & 255) == 1) { pci_write16(&pd, (u8)(c + 4), pci_read16(&pd, (u8)(c + 4)) & ~3u); nap(10); } c = (u8)(h >> 8) & 0xFC; }
    if (pci_bar(&pd, 0, &b) || !b.is_mmio) return 0; pci_write16(&pd, 4, pci_read16(&pd, 4) | 0x406); pci_write16(&pd, 0x40, pci_read16(&pd, 0x40) & 0xFF); R = pci_map_bar(&b); if (!R) return 0; pci_enable_bus_master(&pd); driver_claim(&pd, "iwl"); w32(0xC, 0);
    rev = r32(0x28); if (fam >= 8) rev = (rev & 0xFFF0) | (rev & 3) << 2; radio = r32(0x9C); snprintf(chip, 48, "Intel %s", card->name); kprintf("[wifi] Intel %s (%04x), card %x radio %x\n", card->name, card->id, rev, radio);
    msi_install(MSI_VECTOR_BASE + 10, irq); if (pci_msi_enable(&pd, MSI_VECTOR_BASE + 10)) { me.mute = 1; kprintf("[wifi] no interrupts for it, looking by hand\n"); } return &me;
}
