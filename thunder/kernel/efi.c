// The firmware still answers a few questions after boot: what the PC may start, and in which order. That's how ThunderOS gets into the list next to Windows.
// It expects memory the way it was back then, one to one, so for the length of a call it gets that, a stack down there, and nobody interrupts.
#include "k.h"
#include "block.h"
#include "efi.h"

static const u8 GLOBAL[16] = { 0x61, 0xDF, 0xE4, 0x8B, 0xCA, 0x93, 0xD2, 0x11, 0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C };
static u64 rt; static struct page *room; static u8 *lo; static u64 map; enum { ROOM = 5, NAME = 0x8000, DATA = 0x9000, MOST = 0x4000, SIZE = 0x7000, ATTR = 0x7010, ID = 0x7020 };     // 32 pages: the stack, then what goes in and out
u64 efi_call(u64 fn, const u64 *arg, u64 cr3, u64 sp);
void efi_init(u64 table) { rt = table; }

static int ready(void) {
    if (map) return 1;
    if (!rt || memcmp(P2V(rt), "RUNTSERV", 8) || !(room = alloc_pages(ROOM, A_LOW))) return 0;
    if (pg_pa(room) >> 32) { free_pages(room, ROOM); room = 0; return 0; }
    struct page *a = alloc_pages(0, 0), *b = alloc_pages(0, 0); if (!a || !b) return 0;
    u64 *p4 = pg_va(a), *p3 = pg_va(b), *k = P2V(vmm_kernel_pml4()); memset(p4, 0, 4096); for (int i = 256; i < 512; i++) p4[i] = k[i];
    u32 x = 0, y, z, w; __asm__ volatile("cpuid" : "=a"(x), "=b"(y), "=c"(z), "=d"(w) : "a"(0x80000001), "c"(0));
    for (u64 g = 0; g < 512; g++) { if (w >> 26 & 1) p3[g] = g << 30 | 0x83; else { p3[g] = 0; if (g < 4) { struct page *q = alloc_pages(0, 0); if (!q) return 0; u64 *p2 = pg_va(q); for (u64 i = 0; i < 512; i++) p2[i] = g << 30 | i << 21 | 0x83; p3[g] = pg_pa(q) | 3; } } }
    p4[0] = pg_pa(b) | 3; lo = pg_va(room); map = pg_pa(a); return 1;
}
static u64 call(int slot, u64 a, u64 b, u64 c, u64 d, u64 e) {
    u64 v[5] = { a, b, c, d, e }, fn = *(u64 *)P2V(rt + 24 + (u64)slot * 8), f; u8 *fp = kmalloc(g_xsize + 64); if (!fp) return ~0ull; void *was = (void *)(((u64)fp + 63) & ~63ull);
    for (int i = 256; i < 512; i++) ((u64 *)P2V(map))[i] = ((u64 *)P2V(vmm_kernel_pml4()))[i];
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f)); memset(was, 0, g_xsize); fpu_save(was); u64 r = efi_call(fn, v, map, pg_pa(room) + 0x7000); fpu_load(was); if (f & 0x200) __asm__ volatile("sti");
    kfree(fp); return r;
}
static void name16(const char *s) { u16 *n = (u16 *)(lo + NAME); int i = 0; for (; s[i] && i < 200; i++) n[i] = (u8)s[i]; n[i] = 0; }
static long var_get(const char *nm) { u64 b = pg_pa(room); memcpy(lo + ID, GLOBAL, 16); *(u64 *)(lo + SIZE) = MOST; name16(nm); return call(6, b + NAME, b + ID, b + ATTR, b + SIZE, b + DATA) ? -ENOENT : (long)*(u64 *)(lo + SIZE); }
static long var_set(const char *nm, const void *d, u64 n) { u64 b = pg_pa(room); memcpy(lo + ID, GLOBAL, 16); name16(nm); memcpy(lo + DATA, d, n); u64 r = call(8, b + NAME, b + ID, 7, n, b + DATA); if (r) kprintf("[efi] %s: the firmware says %lx\n", nm, r); return r ? -EIO : 0; }

// ---- the list. An entry is a u32 of flags, the length of its path, its name, and the path in pieces
struct opt { u32 fl; u16 plen; u16 d[]; } __attribute__((packed));
static int order(u16 *o) { long n = var_get("BootOrder"); if (n < 0) return 0; n = MIN(n / 2, 128l); memcpy(o, lo + DATA, (u64)n * 2); return (int)n; }
static int entry(u16 id, char *nm, int cap) {
    char v[12]; snprintf(v, 12, "Boot%04X", id); long n = var_get(v); if (n < 8) return 0;
    struct opt *p = (struct opt *)(lo + DATA); int k = 0; for (int i = 0; i < (n - 6) / 2 && p->d[i] && k < cap - 4; i++) { u16 c = p->d[i]; if (c == '\n' || c == '\r') c = ' '; if (c < 0x80) nm[k++] = (char)c; else if (c < 0x800) { nm[k++] = (char)(0xC0 | c >> 6); nm[k++] = (char)(0x80 | (c & 63)); } else { nm[k++] = (char)(0xE0 | c >> 12); nm[k++] = (char)(0x80 | (c >> 6 & 63)); nm[k++] = (char)(0x80 | (c & 63)); } }
    nm[k] = 0; return 1;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static int guid(const char *s, u8 *g) { u8 b[16]; int n = 0; for (; *s && *s != '|' && n < 32; s++) { if (*s == '-') continue; int v = hexv(*s); if (v < 0) return 0; b[n / 2] = (u8)(b[n / 2] << 4 | v); n++; } static const u8 at[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 }; for (int i = 0; i < 16; i++) g[i] = b[at[i]]; return n == 32; }
// Which partition has this number on its chest? Fills in the piece of the path that points at it.
static int whereis(const u8 *g, u8 *hd) {
    struct page *pg = alloc_pages(0, 0); if (!pg) return 0;
    u8 *b = pg_va(pg); int hit = 0; void *va[1] = { b };
    for (int i = 0; i < g_nbdev && !hit; i++) {
        struct bdev *d = g_bdev[i]; if (!d || d->gone || d->ram || d->whole != d || bd_rw(d, 0, va, 1, 0) || memcmp(b + 512, "EFI PART", 8)) continue;
        u64 at = *(u64 *)(b + 512 + 72); u32 n = MIN(*(u32 *)(b + 512 + 80), 128u), sz = *(u32 *)(b + 512 + 84); if (sz != 128) continue;
        for (u32 k = 0; k < n; k++) { u64 off = at * 512 + (u64)k * 128; if ((!k || !(off & 4095)) && bd_rw(d, off >> 12, va, 1, 0)) break; u8 *e = b + (off & 4095); if (memcmp(e + 16, g, 16)) continue;
            u64 st = *(u64 *)(e + 32), en = *(u64 *)(e + 40); hd[0] = 4; hd[1] = 1; hd[2] = 42; hd[3] = 0; u32 num = k + 1; memcpy(hd + 4, &num, 4); memcpy(hd + 8, &st, 8); st = en - st + 1; memcpy(hd + 16, &st, 8); memcpy(hd + 24, g, 16); hd[40] = 2; hd[41] = 2; hit = 1; break; }
    }
    free_pages(pg, 0); return hit;
}
static long drop(const char *nm) {
    u16 o[128]; int n = order(o), k = 0; char e[200], v[12]; long r = 0;
    for (int i = 0; i < n; i++) { if (entry(o[i], e, 200) && !strcmp(e, nm)) { snprintf(v, 12, "Boot%04X", o[i]); var_set(v, "", 0); continue; } o[k++] = o[i]; }
    if (k != n) r = var_set("BootOrder", o, (u64)k * 2); return r;
}
static long add(char *s) {
    char *g = strchr(s, '|'), *p = g ? strchr(g + 1, '|') : 0; if (!p || p - g > 40 || g == s) return -EINVAL; *g++ = 0; *p++ = 0; u8 id[16], hd[42]; if (!guid(g, id) || strlen(p) > 120 || strlen(s) > 60) return -EINVAL;
    if (!whereis(id, hd)) return -ENODEV;
    long r = drop(s); if (r) return r;
    static u8 b[1024]; int nl = (int)strlen(s) + 1, pl = (int)strlen(p) + 1, n = 6; u16 file = (u16)(4 + pl * 2), all = (u16)(42 + file + 4); *(u32 *)b = 1; memcpy(b + 4, &all, 2);
    for (int i = 0; i < nl; i++) { b[n++] = (u8)s[i]; b[n++] = 0; } memcpy(b + n, hd, 42); n += 42; b[n++] = 4; b[n++] = 4; memcpy(b + n, &file, 2); n += 2; for (int i = 0; i < pl; i++) { b[n++] = (u8)p[i]; b[n++] = 0; } b[n++] = 0x7F; b[n++] = 0xFF; b[n++] = 4; b[n++] = 0;
    char v[12]; u16 no = 0; for (;; no++) { snprintf(v, 12, "Boot%04X", no); if (var_get(v) < 0) break; if (no == 255) return -ENOSPC; }
    if ((r = var_set(v, b, (u64)n))) return r;
    u16 o[129]; int k = order(o + 1); o[0] = no; if ((r = var_set("BootOrder", o, (u64)(k + 1) * 2))) var_set(v, "", 0);
    return r;
}
static long next(const char *w) {
    if (!strcmp(w, "setup")) { if (var_get("OsIndicationsSupported") < 8 || !(*(u64 *)(lo + DATA) & 1)) return -EOPNOTSUPP; u64 v = var_get("OsIndications") == 8 ? *(u64 *)(lo + DATA) : 0; v |= 1; return var_set("OsIndications", &v, 8); }
    u16 id = 0; int n = 0; for (; w[n]; n++) { int v = hexv(w[n]); if (v < 0 || n > 3) return -EINVAL; id = (u16)(id << 4 | v); } char e[200]; if (n != 4) return -EINVAL; if (!entry(id, e, 200)) return -ENOENT; return var_set("BootNext", &id, 2);
}
static long bl_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; if (*pos) return 0; if (!ready()) return -EOPNOTSUPP;
    int cap = 16384, n = 0; char *b = kzalloc((u64)cap), e[200]; u16 o[128]; if (!b) return -ENOMEM; int k = order(o); for (int i = 0; i < k && n < cap - 220; i++) if (entry(o[i], e, 200)) n += snprintf(b + n, 220, "%04X=%s\n", o[i], e);
    long r = uio_put(u, b, MIN((u64)n, u->left)); if (r > 0) *pos += (u64)r; kfree(b); return r;
}
static long bl_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[300] = { 0 }; if (cur->p->euid || cur->p->un) return -EPERM; if (!ready()) return -EOPNOTSUPP; u64 n = u->left; if (n > 299) return -EINVAL; if (uio_get(u, b, n) != (long)n) return -EFAULT; for (char *p = b; *p; p++) if (*p == '\n') *p = 0;
    long r = !strncmp(b, "add ", 4) ? add(b + 4) : !strncmp(b, "drop ", 5) ? drop(b + 5) : !strncmp(b, "next ", 5) ? next(b + 5) : -EINVAL; return r ? r : (long)n;
}
const struct fops bootlist_fops = { .read = bl_rd, .write = bl_wr };
int efi_there(void) { return rt != 0; }
