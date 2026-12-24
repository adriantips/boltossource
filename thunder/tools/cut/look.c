// A second opinion on an ext2/ext3 disk. Written without looking at the driver, so the two don't share their mistakes. Reads only.
#include "k.h"
#include "rig.h"
#include "look.h"
static const u8 *im; static u64 nblk; static u32 nino, bpg, ipg, isz, ngr, first, bad, seen_blocks; static u8 *used, *reach; static u16 *links; static char *msg; static int msgn, allow;
static void err(const char *f, ...) { bad++; if (bad > 12) return; char b[300]; __builtin_va_list a; __builtin_va_start(a, f); h_vsn(b, 300, f, a); __builtin_va_end(a); int n = (int)strlen(b); if (msgn + n + 2 < 4000) { memcpy(msg + msgn, b, (u64)n); msgn += n; msg[msgn++] = '\n'; msg[msgn] = 0; } }
#define R16(p) (*(const u16 *)(p))
#define R32(p) (*(const u32 *)(p))
const u8 *look_ino(u32 n) { if (!n || n > nino) return 0; u32 g = (n - 1) / ipg, k = (n - 1) % ipg; u32 t = R32(im + 4096 + g * 32 + 8); return im + (u64)t * 4096 + (u64)k * isz; }
static void take(u32 b, u32 ino) { if (b >= nblk || (!b && ino)) { err("inode %u points at block %u", ino, b); return; } if (used[b / 8] >> (b & 7) & 1) err("block %u is used twice, once by inode %u", b, ino); used[b / 8] |= (u8)(1 << (b & 7)); seen_blocks++; }
static u64 last; static u32 nb;      // the highest block a file has, and how many with the maps
static void walk(u32 b, int lv, u64 base, u32 ino) {
    if (!b) return; take(b, ino); nb++; if (b >= nblk) return;
    if (!lv) { if (base + 1 > last) last = base + 1; return; }
    for (u32 k = 0; k < 1024; k++) walk(R32(im + (u64)b * 4096 + k * 4), lv - 1, base + ((u64)k << ((lv - 1) * 10)), ino);
}
u32 look_map(const u8 *r, u64 x) {
    if (x < 12) return R32(r + 40 + x * 4); x -= 12; int lv; u32 b;
    if (x < 1024) { lv = 1; b = R32(r + 40 + 48); } else if ((x -= 1024) < 1048576) { lv = 2; b = R32(r + 40 + 52); } else { x -= 1048576; lv = 3; b = R32(r + 40 + 56); }
    while (lv-- && b) { if (b >= nblk) return 0; b = R32(im + (u64)b * 4096 + (x >> (lv * 10) & 1023) * 4); } return b < nblk ? b : 0;
}
u64 look_size(const u8 *r) { return R32(r + 4) | (S_ISREG(R16(r)) ? (u64)R32(r + 108) << 32 : 0); }
int look_dir(u32 n, int (*fn)(void *, const char *, int, u32, u32), void *arg) {
    const u8 *r = look_ino(n); u64 sz = look_size(r);
    for (u64 x = 0; x < sz >> 12; x++) {
        u32 b = look_map(r, x); if (!b) { err("folder %u has a hole", n); continue; } const u8 *p = im + (u64)b * 4096;
        for (u32 o = 0; o < 4096;) { u32 ino = R32(p + o), rec = R16(p + o + 4), nl = p[o + 6]; if (rec < 8 || rec & 3 || o + rec > 4096 || nl + 8 > rec) { err("folder %u block %u is damaged at %u", n, b, o); break; } if (ino) { char nm[256]; memcpy(nm, p + o + 8, nl); nm[nl] = 0; if (fn(arg, nm, (int)nl, ino, p[o + 7])) return 1; } o += rec; }
    }
    return 0;
}
struct dw { u32 self, up; int dots; };
static void tree(u32 n, u32 up, int deep);
static int entry(void *a, const char *nm, int nl, u32 ino, u32 ty) {
    struct dw *d = a; if (ino > nino || !(reach[ino / 8 + (nino / 8 + 1)] >> (ino & 7) & 1)) { err("%s in folder %u is inode %u, which isn't in use", nm, d->self, ino); return 0; }
    links[ino]++; if (nl == 1 && nm[0] == '.') { d->dots |= 1; if (ino != d->self) err(". of folder %u is %u", d->self, ino); return 0; } if (nl == 2 && nm[0] == '.' && nm[1] == '.') { d->dots |= 2; if (ino != d->up) err(".. of folder %u is %u, not %u", d->self, ino, d->up); return 0; }
    u32 m = R16(look_ino(ino)); static const u8 t[16] = { 0, 5, 3, 0, 2, 0, 4, 0, 1, 0, 7, 0, 6 }; if (t[m >> 12] != ty) err("%s in folder %u says it's a %u, but it's a %u", nm, d->self, ty, t[m >> 12]);
    if (S_ISDIR(m)) { if (reach[ino / 8] >> (ino & 7) & 1) err("folder %u is in two places", ino); else tree(ino, d->self, 1); } reach[ino / 8] |= (u8)(1 << (ino & 7)); return 0;
}
static int deep;
static void tree(u32 n, u32 up, int one) { (void)one; if (++deep > 200) { err("folders go round in circles at %u", n); deep--; return; } reach[n / 8] |= (u8)(1 << (n & 7)); struct dw d = { n, up, 0 }; look_dir(n, entry, &d); if (d.dots != 3) err("folder %u has no . or ..", n); deep--; }
// 0: all fine. out: what's wrong, 4000 characters at most
int look(const u8 *img, u64 blocks, char *out, int dirty) {
    im = img; msg = out; msgn = 0; out[0] = 0; bad = 0; seen_blocks = 0; deep = 0; allow = dirty; const u8 *s = img + 1024;
    nino = R32(s); nblk = R32(s + 4); bpg = R32(s + 32); ipg = R32(s + 40); first = R32(s + 84); isz = R16(s + 88); ngr = (u32)((nblk + bpg - 1) / bpg);
    if (R16(s + 56) != 0xEF53 || nblk != blocks) { err("the superblock is gone"); return 1; }
    if (!dirty) { if ((R16(s + 58) & 3) != 1) err("state %u, not clean", R16(s + 58)); if (R32(s + 96) & 4) err("still says there's something in the journal"); if (R32(s + 232)) err("inode %u still waits to be deleted", R32(s + 232)); }
    u64 ub = nblk / 8 + 8, ui = nino / 8 + 1; used = h_get(ub); reach = h_get(ui * 2); links = h_get((nino + 1) * 2ull); memset(used, 0, ub); memset(reach, 0, ui * 2); memset(links, 0, (nino + 1) * 2ull);
    u32 fb = 0, fi = 0;
    for (u32 g = 0; g < ngr; g++) {
        const u8 *d = img + 4096 + g * 32; u32 b0 = g * bpg, gdt = 1 + (ngr * 32 + 4095) / 4096;
        for (u32 k = 0; k < gdt; k++) take(b0 + k, 0); take(R32(d), 0); take(R32(d + 4), 0); for (u32 k = 0; k < (ipg * isz + 4095) / 4096; k++) take(R32(d + 8) + k, 0);
        const u8 *im2 = img + (u64)R32(d + 4) * 4096; for (u32 k = 0; k < ipg; k++) if (im2[k / 8] >> (k & 7) & 1) { u32 n = g * ipg + k + 1; reach[n / 8 + ui] |= (u8)(1 << (n & 7)); }
    }
    for (u32 n = 1; n <= nino; n++) {
        if (!(reach[n / 8 + ui] >> (n & 7) & 1)) continue; const u8 *r = look_ino(n); u32 m = R16(r); if (n < first && n != 2 && n != 8) continue; if (n == 8 && !R16(r + 26)) continue;
        last = 0; nb = 0; u64 sz = look_size(r); if (!m) { err("inode %u is in use, but empty", n); continue; }
        if (S_ISREG(m) || S_ISDIR(m) || (S_ISLNK(m) && sz >= 60)) { for (u32 k = 0; k < 12; k++) walk(R32(r + 40 + k * 4), 0, k, n); walk(R32(r + 88), 1, 12, n); walk(R32(r + 92), 2, 12 + 1024, n); walk(R32(r + 96), 3, 12 + 1024 + 1048576, n); }
        if (nb * 8 != R32(r + 28)) err("inode %u says %u sectors, and has %u", n, R32(r + 28), nb * 8);
        if (last > (sz + 4095) / 4096) err("inode %u is %llu bytes, with a block at %llu", n, sz, last - 1);
        if (S_ISDIR(m) && (sz & 4095 || last != sz / 4096)) err("folder %u is %llu bytes with %llu blocks", n, sz, last);
    }
    tree(2, 2, 0);
    for (u32 n = first; n <= nino; n++) {
        int u = reach[n / 8 + ui] >> (n & 7) & 1, h = reach[n / 8] >> (n & 7) & 1; const u8 *r = look_ino(n);
        if (u && !h) err("inode %u (mode %o, links %u) is lost", n, R16(r), R16(r + 26)); if (h && links[n] != R16(r + 26)) err("inode %u says %u links, and has %u", n, R16(r + 26), links[n]);
    }
    if (links[2] != R16(look_ino(2) + 26)) err("the root says %u links, and has %u", R16(look_ino(2) + 26), links[2]);
    for (u32 g = 0; g < ngr; g++) {
        const u8 *d = img + 4096 + g * 32, *bm = img + (u64)R32(d) * 4096, *ib = img + (u64)R32(d + 4) * 4096; u32 n = g == ngr - 1 ? (u32)(nblk - (u64)g * bpg) : bpg, f = 0, x = 0, nd = 0, wrong = 0;
        for (u32 k = 0; k < n; k++) { u32 b = g * bpg + k; int a = bm[k / 8] >> (k & 7) & 1, c = used[b / 8] >> (b & 7) & 1; f += !a; if (a != c && !wrong++) err("block %u is %s, and marked %s", b, c ? "used" : "free", a ? "used" : "free"); } if (wrong > 1) err("and %u more in group %u", wrong - 1, g);
        for (u32 k = 0; k < ipg; k++) { int a = ib[k / 8] >> (k & 7) & 1; x += !a; if (a && g * ipg + k + 1 >= 2 && S_ISDIR(R16(look_ino(g * ipg + k + 1))) && (g * ipg + k + 1 >= first || g * ipg + k + 1 == 2)) nd++; }
        if (R16(d + 12) != f) err("group %u says %u free blocks, and has %u", g, R16(d + 12), f); if (R16(d + 14) != x) err("group %u says %u free inodes, and has %u", g, R16(d + 14), x); if (R16(d + 16) != nd) err("group %u says %u folders, and has %u", g, R16(d + 16), nd); fb += f; fi += x;
    }
    if (!dirty) { if (R32(s + 12) != fb) err("the disk says %u free blocks, and has %u", R32(s + 12), fb); if (R32(s + 16) != fi) err("the disk says %u free inodes, and has %u", R32(s + 16), fi); }
    h_give(used); h_give(reach); h_give(links); return (int)bad;
}
