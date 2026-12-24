// Pretends to be an i7-9700F, and looks at what the CPU driver would tell a real one. clang -o speed speed.c && ./speed
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t i64;
#define MAXCPU 64
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define EPERM 1
#define EFAULT 14
#define EINVAL 22
struct cpu { int id, pmode; } me; static struct cpu *cpu(void) { return &me; }
struct file { int x; }; struct uio { u64 left; char *b; }; struct fops { long (*read)(struct file *, struct uio *, u64 *), (*write)(struct file *, struct uio *, u64 *); };
struct proc { int euid, un; } P; struct { struct proc *p; } C = { &P }, *cur = &C;
struct pci_dev { u8 bus, slot, func; }; static u32 pci_read32(struct pci_dev *d, u8 o) { (void)d; (void)o; return 0; } static void pci_write32(struct pci_dev *d, u8 o, u32 v) { (void)d; (void)o; (void)v; }
static long uio_put(struct uio *u, const void *s, u64 n) { memcpy(u->b, s, n); u->b[n] = 0; return (long)n; } static long uio_get(struct uio *u, void *d, u64 n) { memcpy(d, u->b, n); return (long)n; }
static int kprintf(const char *f, ...) { va_list a; va_start(a, f); int n = vprintf(f, a); va_end(a); return n; }
u64 g_tschz = 3000000000ull; char g_cmdline[256]; int g_ncpu = 1; static u64 tsc = 1;
static struct { u32 n; u64 v; } msr[] = { { 0xCE, 0x00080838F1011E00 | 0x080000000000ull }, { 0x1AD, 0x2D2D2D2D2E2E2F2F }, { 0x1A2, 0x640000 }, { 0x1A0, 0x840089 }, { 0x770, 0 }, { 0x771, 0x0108202F }, { 0x774, 0x8000FF01 }, { 0x199, 0x1E00 }, { 0x1B0, 6 }, { 0x1B1, 0x88340000 }, { 0x19C, 0x88360000 }, { 0xE7, 0 }, { 0xE8, 0 } };
static u32 has_hwp = 0x80 | 0x400;
static u32 raw_rdmsr(u32 m, u64 *v) { for (unsigned i = 0; i < sizeof msr / sizeof *msr; i++) if (msr[i].n == m) { *v = msr[i].v; return 0; } return 1; }
static u32 raw_wrmsr(u32 m, u64 v) { for (unsigned i = 0; i < sizeof msr / sizeof *msr; i++) if (msr[i].n == m) { if (msr[i].v != v) printf("  msr %x = %llx\n", m, (unsigned long long)v); msr[i].v = v; return 0; } printf("  msr %x isn't there\n", m); return 1; }
static u64 rdmsr(u32 m) { u64 v = 0; raw_rdmsr(m, &v); return v; } static u64 rdtsc(void) { return tsc; }
#define SIM
static void lie_down(int *f) { (void)f; } static void snooze(u32 h) { (void)h; }
static void cpuidx1(u32 l, u32 s, u32 *r) { (void)s; memset(r, 0, 16); switch (l) { case 0: r[0] = 0x16; r[1] = 0x756E6547; break; case 1: r[0] = 0x906ED; r[2] = 0x7FFAFBBF; break; case 5: r[0] = r[1] = 0x40; r[2] = 3; r[3] = 0x142120; break; case 6: r[0] = 0x2277 | has_hwp; r[1] = 2; r[2] = 9; } }
#include "../kernel/cpuspeed.c"
static void show(const char *w) { char b[400]; u64 at = 0; struct uio u = { 400, b }; pw_rd(0, &u, &at); printf("%s: ", w); for (char *p = b; *p; p++) putchar(*p == '\n' ? ' ' : *p); putchar('\n'); }
static void want(const char *m) { char b[40]; snprintf(b, 40, "mode=%s\n", m); u64 at = 0; struct uio u = { strlen(b), b }; long r = pw_wr(0, &u, &at); printf("%s -> %ld\n", m, r); tsc += 40000000000ull; msr[11].v += 1000000000; msr[12].v += 1560000000; power_tick(); }
static int bad; static void is(const char *w, u64 a, u64 b) { if (a != b) { printf("WRONG %s: %llx, not %llx\n", w, (unsigned long long)a, (unsigned long long)b); bad = 1; } }
int main(void) {
    puts("with speed shift"); power_init(); is("hwp on", rdmsr(0x770), 1); is("balanced", rdmsr(0x774), 0x54002F01); is("naps", (u64)nnap, 2); is("deep one", nap[1].hint, 0x20); show("start"); want("fast"); is("fast", rdmsr(0x774), 0x00002F20); show("fast"); want("quiet"); is("quiet", rdmsr(0x774), 0xC0002001); want("fast"); want("balanced"); is("warm", (u64)warm(), 100 - 0x34); show("now"); is("MHz", now_mhz(), 4680); want("silly");
    puts("without"); has_hwp = 0; hwp = legacy = nnap = 0; memset(hz, 0, sizeof hz); msr[4].v = 0; power_init(); is("asks for the turbo", rdmsr(0x199), 0x2F00); is("speedstep", rdmsr(0x1A0) >> 16 & 1, 1); is("hwp stays off", rdmsr(0x770), 0); want("quiet"); is("the speed on the box", rdmsr(0x199), 0x1E00); show("quiet");
    puts("in safe mode"); strcpy(g_cmdline, "live safe nowifi"); hwp = legacy = nnap = 0; msr[7].v = 0x1234; power_init(); is("hands off", rdmsr(0x199), 0x1234); is("no naps", (u64)nnap, 0);
    puts(bad ? "FAILED" : "speed ok"); return bad;
}
