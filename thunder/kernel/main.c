// Where it all starts: bring up the machine, find a root, run init.
#include "block.h"
#include "boot.h"
#include "acpi.h"
#include "timeout.h"
#include "serial.h"
#include "hw.h"
#include "pic.h"
#include "again.h"
#include "efi.h"
#include "loader.h"

char g_cmdline[256];
char g_cpuname[64 + 16]; u32 g_cpufam[3], g_cpuid1[4]; u64 g_tschz; const char *g_flags;

// ---- log: serial, a ring for dmesg, and the screen until the desktop takes it
u8 *g_fb; u64 g_fbpa; u32 g_fbw, g_fbh, g_fbp; int g_fbcon, g_quiet, g_fbswap, g_fbhold;      // hold: nobody draws now, the card is waking up
extern const unsigned char font8x8_basic[128][8];
#include "letters.h"
static u32 cx, cy, nbar; static int esc;
static void glyph(u32 x, u32 y, u8 c) { for (u32 r = 0; r < 16; r++) { u32 *p = (u32 *)(g_fb + (y * 16 + r) * g_fbp) + x * 8; u8 b = c < 128 ? font8x8_basic[c][r / 2] : 0; for (u32 k = 0; k < 8; k++) p[k] = b >> k & 1 ? 0xC8CCD4 : 0x15171C; } }
static void fbputc(char c) {
    if (g_fbhold) return;
    u32 cols = g_fbw / 8, rows = g_fbh / 16;
    if (esc) { if (esc == 1) { esc = c == '[' ? 2 : 0; return; } if ((c >= '@' && c <= '~')) { if (c == 'J') { cx = cy = 0; nbar = 0; for (u32 y = 0; y < g_fbh; y++) for (u32 x = 0; x < g_fbw; x++) ((u32 *)(g_fb + y * g_fbp))[x] = 0x15171C; } if (c == 'K') for (u32 x = cx; x < cols; x++) glyph(x, cy, ' '); esc = 0; } return; }
    if (c == 27) { esc = 1; return; }
    if (c == '\n') { cx = 0; cy++; } else if (c == '\r') cx = 0; else if (c == 8) { if (cx) cx--; } else if (c == '\t') cx = (cx + 8) & ~7u;
    else if ((u8)c >= 32) { glyph(cx, cy, (u8)c); if (++cx >= cols) { cx = 0; cy++; } }
    if (cy >= rows) { cy = 0; nbar = 1; }          // wrap to the top: scrolling write-combined memory is glacial
    if (nbar && c == '\n') for (u32 x = 0; x < cols; x++) glyph(x, cy, ' ');
}
void kputc(char c) {
    g_log[(*g_logn)++ % LOGSZ] = c;
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
    if (g_fbcon && g_fb && !g_quiet) fbputc(c);
}
void con_out(const char *s, u64 n) { for (u64 i = 0; i < n; i++) { serial_putc(s[i]); if (g_fbcon && g_fb) fbputc(s[i]); } }
void con_panic(void) {
    if (!g_fb) return;
    // Whatever was on screen, the reason matters more now.
    int was = g_fbcon && !g_quiet; g_fbcon = 1; g_quiet = 0; if (was) return;
    for (u64 i = 0; i < (u64)g_fbh * g_fbp / 4; i++) ((u32 *)g_fb)[i] = 0x15171C;
    cx = cy = 0; nbar = 1; u64 a = (*g_logn), lo = a > LOGSZ ? a - LOGSZ : 0; for (u32 l = 0; a > lo; a--) if (g_log[(a - 1) % LOGSZ] == '\n' && ++l > g_fbh / 16 - 1) break;
    for (; a < (*g_logn); a++) fbputc(g_log[a % LOGSZ]);
}
void klog_read(char *b, u64 *n) { u64 k = MIN(*n, MIN((*g_logn), (u64)LOGSZ)), a = (*g_logn) - k; for (u64 i = 0; i < k; i++) b[i] = g_log[(a + i) % LOGSZ]; *n = k; }

// One line at a time from *at, for /dev/kmsg. The counter is the byte offset; what the ring has eaten is skipped.
int klog_line(u64 *at, char *b, int max) { if (*at + LOGSZ < (*g_logn)) { *at = (*g_logn) - LOGSZ; while (*at < (*g_logn) && g_log[(*at)++ % LOGSZ] != '\n') ; } int n = 0; u64 a = *at; while (a < (*g_logn) && n < max) { char c = g_log[a++ % LOGSZ]; b[n++] = c; if (c == '\n') break; } if (n && b[n - 1] == '\n') { *at = a; return n; } return 0; }

// ---- randomness: ChaCha20, keyed from RDRAND when there is one and from timing always. The key moves on after every block.
static u32 ck[8], cb[16]; static int cn = 16; static u64 cc;
static u32 rl(u32 x, int k) { return x << k | x >> (32 - k); }
#define QR(a, b, c, d) x[a] += x[b]; x[d] = rl(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = rl(x[b] ^ x[c], 12); x[a] += x[b]; x[d] = rl(x[d] ^ x[a], 8); x[c] += x[d]; x[b] = rl(x[b] ^ x[c], 7);
static void chacha(void) {
    u64 t = rdtsc(); u32 x[16] = { 0x61707865, 0x3320646E, 0x79622D32, 0x6B206574 }, y[16];
    if (g_cpuid1[2] >> 30 & 1) for (int i = 0; i < 4; i++) { u64 v; u8 ok; __asm__ volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok)); if (ok) { ck[i * 2] ^= (u32)v; ck[i * 2 + 1] ^= (u32)(v >> 32); } }
    memcpy(x + 4, ck, 32); cc++; memcpy(x + 12, &cc, 8); memcpy(x + 14, &t, 8); memcpy(y, x, 64);
    for (int i = 0; i < 10; i++) { QR(0, 4, 8, 12) QR(1, 5, 9, 13) QR(2, 6, 10, 14) QR(3, 7, 11, 15) QR(0, 5, 10, 15) QR(1, 6, 11, 12) QR(2, 7, 8, 13) QR(3, 4, 9, 14) }
    for (int i = 0; i < 16; i++) cb[i] = x[i] + y[i];
    memcpy(ck, cb, 32); memset(cb, 0, 32); cn = 8;
}
void krand_stir(u64 v) { static int at; ck[at++ & 7] ^= (u32)(v ^ v >> 32); }
u32 krand(void) { if (cn >= 16) chacha(); u32 r = cb[cn]; cb[cn++] = 0; return r; }
void krand_bytes(void *b, u64 n) { u8 *p = b; while (n) { u32 r = krand(); u64 k = MIN(n, 4ull); memcpy(p, &r, k); p += k; n -= k; } }

// ---- the clock on the board, read as UTC
static u8 cm(u8 r) { outb(0x70, r); return inb(0x71); }
static void rtc_set(void) {
    u8 a[7], b[7]; static const u8 rg[7] = { 0, 2, 4, 7, 8, 9, 0x32 };
    for (int go = 0; go < 100; go++) { while (cm(10) & 0x80) cpu_pause(); for (int i = 0; i < 7; i++) a[i] = cm(rg[i]); while (cm(10) & 0x80) cpu_pause(); for (int i = 0; i < 7; i++) b[i] = cm(rg[i]); if (!memcmp(a, b, 7)) break; }
    u8 fl = cm(11); int pm = a[2] & 0x80; a[2] &= 0x7F; if (!(fl & 4)) for (int i = 0; i < 7; i++) a[i] = (u8)((a[i] >> 4) * 10 + (a[i] & 15));
    if (!(fl & 2)) a[2] = (u8)(a[2] % 12 + (pm ? 12 : 0));
    int y = a[5] + 2000, m = a[4], d = a[3]; y -= m <= 2; int era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = (i64)era * 146097 + doe - 719468; wall_set((u64)(days * 86400 + a[2] * 3600 + a[1] * 60 + a[0]) * 1000000000ull);
}

// The other way round, whenever somebody sets the time. If Windows is around, the board keeps local time and Windows looks after it, so hands off.
int g_rtc_local;
void rtc_put(u64 ns) {
    if (g_rtc_local) return;
    u64 t = (ns + 500000000) / 1000000000, s = t % 86400; i64 z = (i64)(t / 86400) + 719468, era = z / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9), y = (int)(yoe + era * 400 + (m <= 2)); if (y < 2020 || y > 2099) return;
    u8 fl = cm(11), v[6] = { (u8)(s % 60), (u8)(s / 60 % 60), (u8)(s / 3600), (u8)d, (u8)m, (u8)(y - 2000) }; static const u8 rg[6] = { 0, 2, 4, 7, 8, 9 }; int pm = !(fl & 2) && v[2] >= 12; if (!(fl & 2)) v[2] = (u8)((v[2] + 11) % 12 + 1);
    if (!(fl & 4)) for (int i = 0; i < 6; i++) v[i] = (u8)(v[i] / 10 << 4 | v[i] % 10);
    if (pm) v[2] |= 0x80;
    outb(0x70, 11); outb(0x71, fl | 0x80); for (int i = 0; i < 6; i++) { outb(0x70, rg[i]); outb(0x71, v[i]); } outb(0x70, 11); outb(0x71, fl);
}

static void cpu_names(void) {
    u32 a, b, c, d, *n = (u32 *)g_cpuname; cpuid(0, 0, &a, &b, &c, &d); u32 v[3] = { b, d, c };
    for (u32 i = 0; i < 3; i++) cpuid(0x80000002 + i, 0, &n[i * 4], &n[i * 4 + 1], &n[i * 4 + 2], &n[i * 4 + 3]);
    g_cpuname[48] = 0; memcpy(g_cpuname + 49, v, 12); g_cpuname[61] = 0;
    char *s = g_cpuname; while (*s == ' ') s++; if (s != g_cpuname) memmove(g_cpuname, s, strlen(s) + 1);
    cpuid(1, 0, &g_cpuid1[0], &g_cpuid1[1], &g_cpuid1[2], &g_cpuid1[3]); u32 e = g_cpuid1[0], f = e >> 8 & 15, m = e >> 4 & 15;
    if (f == 6 || f == 15) m |= (e >> 16 & 15) << 4;
    if (f == 15) f += e >> 20 & 255;
    g_cpufam[0] = f; g_cpufam[1] = m; g_cpufam[2] = e & 15;
    static char fl[1024]; static const char *const f1d[32] = { "fpu", "vme", "de", "pse", "tsc", "msr", "pae", "mce", "cx8", "apic", 0, "sep", "mtrr", "pge", "mca", "cmov", "pat", "pse36", 0, "clflush", 0, 0, 0, "mmx", "fxsr", "sse", "sse2", 0, "ht" }, *const f1c[32] = { "pni", "pclmulqdq", 0, 0, 0, 0, 0, 0, 0, "ssse3", 0, 0, "fma", "cx16", 0, 0, 0, 0, 0, "sse4_1", "sse4_2", 0, "movbe", "popcnt", 0, "aes", "xsave", 0, "avx", "f16c", "rdrand", "hypervisor" }, *const f7[32] = { "fsgsbase", 0, 0, "bmi1", 0, "avx2", 0, 0, "bmi2", "erms", 0, 0, 0, 0, 0, 0, "avx512f", 0, "rdseed", "adx", "smap", 0, 0, "clflushopt" };
    for (int i = 0; i < 32; i++) if (f1d[i] && g_cpuid1[3] >> i & 1) { strlcat(fl, f1d[i], 1024); strlcat(fl, " ", 1024); }
    strlcat(fl, "syscall nx lm constant_tsc nonstop_tsc ", 1024);
    for (int i = 0; i < 32; i++) if (f1c[i] && g_cpuid1[2] >> i & 1) { strlcat(fl, f1c[i], 1024); strlcat(fl, " ", 1024); }
    cpuid(7, 0, &a, &b, &c, &d); for (int i = 0; i < 32; i++) if (f7[i] && b >> i & 1) { strlcat(fl, f7[i], 1024); strlcat(fl, " ", 1024); }
    g_flags = fl;
}

static void uart_irq(struct registers *r) { (void)r; extern void con_input(u8); int n = 0; while ((inb(0x3FD) & 1) && n++ < 64) { u8 c = inb(0x3F8); if (inb(0x3FD) == 0xFF) continue; if (c == 0x1F) { void task_dump(void); task_dump(); continue; } con_input(c); } }
void bottom_half(int v) { (void)v; input_poll(); inet_poll(); }
static void seal(void) { void ext2_seal(struct sb *); void keep_stop(void); vfs_sync(); slock(&g_sbl); for (struct sb *s = g_sbs; s; s = s->next) ext2_seal(s); keep_stop(); }      // and nobody writes anything after this
void mod_bye(void);
void power_off(void) { mod_bye(); seal(); again_bye(); kprintf("[power] off\n"); outb(0x501, 0); outw(0x604, 0x2000); acpi_poweroff(); halt_forever(); }
void power_reset(void) { mod_bye(); seal(); again_bye(); kprintf("[power] reset\n"); acpi_reboot(); outb(0x64, 0xFE); halt_forever(); }

static const char *arg(const char *k) { static char v[128]; u64 l = strlen(k); for (const char *p = g_cmdline; (p = strstr(p, k)); p += l) if ((p == g_cmdline || p[-1] == ' ') && p[l] == '=') { u64 n = 0; p += l + 1; while (p[n] && p[n] != ' ' && n < 127) { v[n] = p[n]; n++; } v[n] = 0; return v; } return 0; }
// QEMU hands over a command line for test runs: -fw_cfg name=opt/thunder,string=...
static void fwcfg(void) {
    outw(0x510, 0); char s[5] = { 0 }; for (int i = 0; i < 4; i++) s[i] = (char)inb(0x511); if (strcmp(s, "QEMU")) return;
    outw(0x510, 0x19); u32 n = 0; for (int i = 0; i < 4; i++) n = n << 8 | inb(0x511);
    for (u32 k = 0; k < n && k < 200; k++) { u8 e[64]; for (int i = 0; i < 64; i++) e[i] = inb(0x511); if (!strcmp((char *)e + 8, "opt/thunder")) { u32 z = (u32)e[0] << 24 | (u32)e[1] << 16 | (u32)e[2] << 8 | e[3]; outw(0x510, (u16)(e[4] << 8 | e[5])); u32 at = (u32)strlen(g_cmdline); if (at) g_cmdline[at++] = ' '; for (u32 i = 0; i < z && at < 255; i++) g_cmdline[at++] = (char)inb(0x511); return; } }
}

extern void drivers_init(void), dev_init(void), dev_mount(void), proc_mounts(void);
int ext2_label(struct inode *bi, char out[17]);
int word(const char *w) { u64 l = strlen(w); for (const char *p = g_cmdline; (p = strstr(p, w)); p += l) if ((p == g_cmdline || p[-1] == ' ') && (!p[l] || p[l] == ' ')) return 1; return 0; }
static int uuid_is(struct inode *b, const char *w) { struct page *p = cache_get(b, 0); if (IS_ERR(p)) return 0; u8 *u = (u8 *)pg_va(p) + 1024 + 104; int ok = 1; for (int i = 0; i < 16; i++) { if (*w == '-') w++; char t[3]; snprintf(t, 3, "%02x", u[i]); if (w[0] != t[0] || w[1] != t[1]) { ok = 0; break; } w += 2; } pg_put(p); return ok; }
static int keepnews; int keep_can(void) { return keepnews < 0 ? -1 : word("keep") && word("live") && !word("guest"); }
static struct inode *find_root(int go) {
    if (word("live")) { struct inode *l = live_find(word("toram"), go < 80 ? arg("iso") : 0), *k = l && keep_can() > 0 ? keep_find(&keepnews) : 0; return k ? k : l; }        // after 8 seconds anything that's packed will do
    const char *w = arg("root"); char l[17]; struct inode *any = 0;
    for (int i = 0; i < g_nbdev; i++) {
        struct bdev *b = g_bdev[i]; if (b->nsec < 64) continue;
        if (w && strncmp(w, "UUID=", 5)) { if (!strcmp(w[0] == '/' ? w + 5 : w, b->name)) return b->in; continue; }
        if (!ext2_label(b->in, l)) continue;
        if (w) { if (uuid_is(b->in, w + 5)) return b->in; continue; }
        if (!strncmp(l, "THUNDER", 7)) return b->in;
        if (!any) any = b->in;
    }
    return any;
}
static void boot_thread(void *a) {
    (void)a;
    drivers_init(); cd_init(); blockdev_init();
    void usb_hotplug(void); usb_hotplug();
    struct inode *r = 0; u64 t0 = now_ns(); for (int go = 0; go < 200 && !(r = find_root(go)); go = (int)((now_ns() - t0) / 100000000)) { sleep_on(&g_diskq, now_ns() + 100000000); bd_scan(); }      // a stick takes a moment to wake up
    if (!r) { kprintf("[boot] no root filesystem anywhere. Nothing to run.\n"); con_panic(); for (;;) sleep_on(0, now_ns() + 1000000000ull); }
    struct sb *s = ext2_mount(r, (word("ro") || word("rescue")) | 2); if (IS_ERR(s)) { kprintf("[boot] the root filesystem won't mount (%d)\n", (int)PTR_ERR(s)); con_panic(); for (;;) sleep_on(0, now_ns() + 1000000000ull); }
    vfs_mount(s, "/"); kprintf("[boot] root is %s\n", s->src); struct bdev *on = r->priv; usbdisk_mark(on->whole, on->start);
    dev_mount(); vfs_mount(tmpfs_new(01777), "/tmp"); vfs_mount(tmpfs_new(0755), "/run"); proc_mounts();
    vfs_mount(tmpfs_new(01777), "/dev/shm"); void wifi_go(void), mod_go(void); wifi_go(); mod_go();
    static char *env[] = { "HOME=/root", "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", "TERM=linux", "LANG=C.UTF-8", 0 };
    static char in[128]; const char *w = arg("init"); if (w) strlcpy(in, w, 128);
    // An update that went wrong may have brought a broken init. The one from before is kept until the new one has proven itself.
    static const char was[] = "/var/lib/thunder/previous/init"; int again_tries(void), bad = word("update=failed") || again_tries() > 1; if (bad) { struct dentry *d = path_walk(0, was, 0, 0); if (IS_ERR(d)) bad = 0; else { d_put(d); kprintf("[boot] the last update didn't work, so this is the init from before\n"); } }
    const char *try[] = { w ? in : bad ? was : "/sbin/thunder-init", "/sbin/init", "/bin/bash", "/bin/sh" };
    kprintf("[boot] %lu ms to init\n", now_ns() / 1000000);
    for (int i = 0; i < 4; i++) { struct dentry *d = path_walk(0, try[i], 0, 0); if (IS_ERR(d)) continue; d_put(d); char *av[] = { (char *)try[i], 0 }; user_boot(try[i], av, env); break; }
    kprintf("[boot] no init to run\n"); con_panic(); for (;;) sleep_on(0, now_ns() + 1000000000ull);
}
// What our own loaders leave behind: where the ACPI tables are, and the command line.
struct bootmore g_more;
static void loader_says(struct bootinfo *b) {
    if (!(b->boot_flags >> 31)) return;
    struct bootext *x = P2V((u64)b->boot_drive); struct bootmore *m = (void *)(x + 1); if (x->magic != EXT_MAGIC) return;
    if (m->magic == MORE_MAGIC && m->n <= 64) g_more = *m;
    strlcpy(g_cmdline, x->cmd, 256); g_fbswap = x->rgb == 1;
    if (x->rtmark == RT_MARK) efi_init(x->rt);
    if (x->rsdp) { memcpy(P2V(0x700), P2V(x->rsdp), 36); *(volatile u16 *)P2V(0x40E) = 0x70; }      // acpi.c looks where a BIOS would have put it
}
static void splash(int bolt);
static char said[80];
int text_w(const char *t) { int w = 0; for (; *t; t++) if (*t >= 32 && *t < 127) w += let_w[*t - 32]; return w; }
void text_at(int x0, int y0, const char *t, int z, u32 bg, u32 fg) {
    for (; *t; t++) if (*t >= 32 && *t < 127) {
        int c = *t - 32, cw = let_w[c], row = (cw + 1) / 2; if (x0 + cw * z > (int)g_fbw) break;
        for (int y = 0; y < LET_H * z; y++) for (int x = 0; x < cw * z; x++) { u8 b = let_px[let_at[c] + y / z * row + x / z / 2]; int a = x / z & 1 ? b & 15 : b >> 4; if (!a) continue; u32 r = 0; for (int k = 0; k < 24; k += 8) { int f = (int)(bg >> k & 255), o = (int)(fg >> k & 255); r |= (u32)(f + (o - f) * a / 15) << (g_fbswap ? 16 - k : k); } ((u32 *)(g_fb + (u64)(y0 + y) * g_fbp))[x0 + x] = r; }
        x0 += cw * z;
    }
}
// One line under the bolt, for when starting takes longer than usual. Nothing takes it away again
void splash_say(const char *t) {
    if (t != said) strlcpy(said, t, 80); if (!g_quiet || !g_fbcon || !g_fb || g_fbhold || word("nodesktop")) return;
    int z = g_fbh >= 1800 ? 2 : 1, y0 = (int)(g_fbh / 2 + g_fbh / 9 + g_fbh / 16);
    for (int y = 0; y < LET_H * z; y++) for (u32 x = 0; x < g_fbw; x++) ((u32 *)(g_fb + (u64)(y0 + y) * g_fbp))[x] = 0x15171C;
    text_at(MAX(((int)g_fbw - text_w(said) * z) / 2, 0), y0, said, z, 0x15171C, 0x9CA1AC); void gpu_text(void); gpu_text();
}
static long sp_wr(struct file *f, struct uio *u, u64 *pos) { (void)f; (void)pos; char b[80] = { 0 }; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = MIN(u->left, 79ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; for (char *p = b; *p; p++) if (*p == '\n') *p = 0; splash_say(b); return (long)n; }
const struct fops splash_fops = { .write = sp_wr };
void splash_again(void) { if (g_quiet && g_fbcon) { splash(!word("nodesktop")); if (said[0]) splash_say(said); } }
static void splash(int bolt) {
    static const signed char p[6][2] = { { 10, -46 }, { -32, 6 }, { -4, 6 }, { -12, 46 }, { 32, -10 }, { 3, -10 } }; int k = (int)g_fbh / 9;
    for (u32 y = 0; y < g_fbh; y++) for (u32 x = 0; x < g_fbw; x++) ((u32 *)(g_fb + (u64)y * g_fbp))[x] = 0x15171C;
    if (!bolt) return;      // text mode starts on a clean screen
    for (int y = -k; y < k; y++) for (int x = -k; x < k; x++) {
        int hit = 0; for (int s = 0; s < 16; s++) {                 // 16 looks per pixel, or the edges get teeth
            int in = 0, X = (x * 8 + s % 4 * 2 + 1) * 100, Y = (y * 8 + s / 4 * 2 + 1) * 50;
            for (int i = 0, j = 5; i < 6; j = i++) if ((p[i][1] * k * 8 > Y) != (p[j][1] * k * 8 > Y) && X / 2 < (p[j][0] - p[i][0]) * ((Y - p[i][1] * k * 8) / (p[j][1] - p[i][1])) + p[i][0] * k * 8) in = !in;
            hit += in;
        }
        if (!hit) continue; static const u8 from[3] = { 0x15, 0x17, 0x1C }, to[3] = { 0xF2, 0xB6, 0x3C }; u32 r = 0; for (int c = 0; c < 3; c++) r |= (u32)(from[c] + (to[c] - from[c]) * hit / 16) << (g_fbswap ? c * 8 : 16 - c * 8);
        ((u32 *)(g_fb + (u64)((int)g_fbh / 2 + y) * g_fbp))[(int)g_fbw / 2 + x] = r;
    }
}
// The last thing on the screen before it starts over. Tests that watch the serial port want to see what happened instead.
void sorry(void) { if (!g_fb) return; g_quiet = g_fbcon = 1; splash(1); splash_say("ThunderOS ran into a problem and is starting again"); }
const char *const g_stamp = STAMP;
int again_ok(void) { return !arg("shell") || word("again"); }
void cpu_init_irq(void);
void kmain(struct bootinfo *bi) {
    again_init(bi); serial_init();
    kprintf("ThunderOS kernel %s, built on boltkernel\n", STAMP);
    struct bootinfo b = *bi;
    mem_init(bi);
    loader_says(&b); fwcfg();
    if (b.fb_addr && b.fb_bpp == 32) { g_fbpa = b.fb_addr; g_fbw = b.fb_width; g_fbh = b.fb_height; g_fbp = b.fb_pitch; g_fb = map_mmio(g_fbpa, (u64)g_fbp * g_fbh, 1); g_quiet = !strstr(g_cmdline, "verbose"); g_fbcon = 1; if (g_quiet) splash(!word("nodesktop")); }
    const char *t = arg("trace"); if (t) g_trace = atoi(t);
    extern int g_lossy; if ((t = arg("lossy"))) g_lossy = atoi(t);
    acpi_init(); pic_init(); extern u64 __stack_chk_guard; __stack_chk_guard = (rdtsc() * 0x9E3779B97F4A7C15ull ^ (u64)bi) << 8;          // a zero at the start, so no string gets past it
    cpu_init_bsp(); g_tschz = tsc_hz(); cpu_names();
    for (int i = 0; i < 64; i++) { krand_stir(rdtsc() * 0x9E3779B97F4A7C15ull); inb(0x80); if (!(i & 7)) chacha(); }
    cpu_init_irq();
    bkl_lock();
    sched_init(); rtc_set();
    kprintf("[cpu] %s, %lu MHz, %lu MB of memory\n", g_cpuname, g_tschz / 1000000, g_total_pages >> 8);
    irq_install(4, uart_irq); outb(0x3F9, 1); outb(0x3FC, 0x0B);
    if (!strstr(g_cmdline, "nosmp")) cpu_init_aps();
    dev_init(); vfs_init(); squeeze_init();
    task_new_kernel(boot_thread, 0, "boot");
    bkl_unlock();
    idle_loop();
}
