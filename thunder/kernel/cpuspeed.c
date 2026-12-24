// How fast the CPU runs, how deeply it sleeps, and how warm it gets. A PC left alone may well stay at the speed on the box and never reach for the turbo.
// Written for Intel, where all of this has to be asked for. AMD takes care of most of it alone, so there we only watch.
#ifndef SIM
#include "k.h"
#include "hw.h"
#include "again.h"
#endif
#include "cpuspeed.h"
extern u64 g_tschz; extern char g_cmdline[];

enum { QUIET, BALANCED, FAST }; static const char *const names[] = { "quiet", "balanced", "fast" };
static int mode = BALANCED, intel, amd, hwp, epb, legacy, tj, counts, busy; static u8 lowest, middle, highest; static u32 base_mhz, top_mhz;
static struct { u64 a, m, t; u32 mhz, load; } hz[MAXCPU];
static struct { u32 hint; u32 worth; } nap[2]; static int nnap;       // what mwait gets told, and how many µs of sleep make it worth the trouble
static int rd(u32 m, u64 *v) { return !raw_rdmsr(m, v); }
static int wr(u32 m, u64 v) { return !raw_wrmsr(m, v); }
#ifndef SIM
static void cpuidx1(u32 l, u32 s, u32 *r) { __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(l), "c"(s)); }
static void lie_down(int *flag) { __asm__ volatile("mfence; clflush (%%rax); mfence; monitor" :: "a"(flag), "c"(0), "d"(0) : "memory"); }
static void snooze(u32 hint) { __asm__ volatile("mwait" :: "a"(hint), "c"(1) : "memory"); }
#endif

// Every core tells itself. Quiet stays below the turbo, fast doesn't slow down to save a watt.
static void set(void) {
    if (hwp) {
        u64 min = mode == FAST ? middle : lowest, max = mode == QUIET ? middle : highest, pref = mode == QUIET ? 192 : mode == FAST ? 0 : 84;
        wr(0x774, min | max << 8 | pref << 24);
    } else if (legacy) wr(0x199, (u64)(mode == QUIET ? middle : highest) << 8);
    if (epb) wr(0x1B0, mode == QUIET ? 10 : mode == FAST ? 0 : 6);
    __atomic_store_n(&cpu()->pmode, mode + 1, __ATOMIC_RELAXED);
}
// Runs once on every core, on the first one before the others are up.
void power_core(void) {
    if (!intel) return;
    u64 v; if (hwp) wr(0x770, 1); else if (legacy && rd(0x1A0, &v)) wr(0x1A0, v | 1 << 16);
    set();
}
void power_init(void) {
    u32 r[4]; cpuidx1(0, 0, r); u32 top = r[0]; intel = r[1] == 0x756E6547; amd = r[1] == 0x68747541; cpuidx1(1, 0, r); u32 sig = r[0], can = r[2]; int fam = (int)(sig >> 8 & 15) + (int)((sig >> 8 & 15) == 15 ? sig >> 20 & 255 : 0);
    base_mhz = top_mhz = (u32)(g_tschz / 1000000); if (can >> 31) { intel = amd = 0; return; }         // somebody else's computer inside a computer. They do this
    u64 v; if (top >= 6) { cpuidx1(6, 0, r); counts = (r[2] & 1) && rd(0xE7, &v) && rd(0xE8, &v); }
    if (intel && fam == 6 && top >= 6 && !strstr(g_cmdline, "safe")) {
        int arat = r[0] >> 2 & 1; hwp = r[0] >> 7 & 1 && r[0] >> 10 & 1; epb = r[2] >> 3 & 1; int turbo = r[0] >> 1 & 1;
        if (rd(0xCE, &v)) { middle = (u8)(v >> 8); lowest = (u8)(v >> 40); base_mhz = middle * 100; } highest = middle;
        if (turbo && rd(0x1AD, &v) && (u8)v >= middle) highest = (u8)v;
        if (rd(0x1A2, &v)) tj = (int)(v >> 16 & 255);
        top_mhz = highest * 100; legacy = !hwp && middle && highest;
        if (hwp) { wr(0x770, 1); if (rd(0x771, &v) && (u8)v) { highest = (u8)v; middle = (u8)(v >> 8); lowest = (u8)(v >> 24); if (!middle || middle > highest) middle = highest; } else { hwp = 0; legacy = 1; } }
        // Sleeping deeper than hlt. The timer has to keep going down there, or nobody would ever wake up again.
        cpuidx1(1, 0, r); if (arat && r[2] >> 3 & 1 && top >= 5 && !strstr(g_cmdline, "idle=hlt")) {
            cpuidx1(5, 0, r); static const struct { u8 c, hint; u16 worth; } st[] = { { 1, 0x01, 20 }, { 3, 0x20, 250 } };         // a light one and a deep one. There are deeper ones, but then sound and Wi-Fi have to wait for the CPU
            if ((r[2] & 3) == 3 && r[0] >= 8) for (int i = 0; i < 2; i++) { u32 n = r[3] >> (st[i].c * 4) & 15; if (st[i].c == 1 ? n > 1 : n > 0) { nap[nnap].hint = st[i].hint; nap[nnap++].worth = st[i].worth; } }
        }
        kprintf("[power] %u MHz on the box, up to %u%s, %s%s\n", base_mhz, top_mhz, turbo ? "" : " (the turbo is off in the BIOS)", hwp ? "the CPU picks" : legacy ? "we pick" : "fixed", nnap ? ", sleeps deeply" : "");
    } else if (amd && fam >= 0x17) { if (fam < 0x1A && rd(0xC0010064, &v)) { u32 fid = v & 255, did = v >> 8 & 63; if (did) base_mhz = top_mhz = fid * 200 / did; } if (rd(0xC0010015, &v) && v >> 25 & 1) wr(0xC0010015, v & ~(1ull << 25)); }
    busy = 1; power_core();
}

// ---- asleep. Interrupts are off, and stay off until the caller lets them in. idling is 3 while we watch it, so whoever wants us only has to write to it.
int power_nap(int *flag, u64 ns) {
    if (!nnap) return 0;
    u64 us = ns / 1000; int k = -1; for (int i = 0; i < nnap; i++) if (us >= nap[i].worth) k = i;
    int one = 1; if (!__atomic_compare_exchange_n(flag, &one, 3, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 1;
    lie_down(flag); if (__atomic_load_n(flag, __ATOMIC_ACQUIRE) == 3) snooze(k < 0 ? 0 : nap[k].hint);
    return 1;
}

// ---- how it's doing. Two counters, one that runs at the speed on the box and one at the real one
void power_tick(void) {
    if (!busy) return;
    struct cpu *c = cpu(); if (__atomic_load_n(&c->pmode, __ATOMIC_RELAXED) != mode + 1) { if (intel) set(); else c->pmode = mode + 1; }
    u64 a, m, t = rdtsc(); int i = c->id; if (!counts || t - hz[i].t < g_tschz / 2) return;
    m = rdmsr(0xE7); a = rdmsr(0xE8); if (hz[i].t && m > hz[i].m) { hz[i].mhz = (u32)((a - hz[i].a) * (g_tschz / 1000000) / (m - hz[i].m)); hz[i].load = (u32)((m - hz[i].m) * 100 / (t - hz[i].t)); } hz[i].a = a; hz[i].m = m; hz[i].t = t;
}
static int warm(void) {
    u64 v; if (intel && tj) { if (rd(0x1B1, &v) && (v >> 16 & 127)) return tj - (int)(v >> 16 & 127); if (rd(0x19C, &v) && v >> 31 & 1) return tj - (int)(v >> 16 & 127); }
    if (amd) { struct pci_dev d = { 0 }; if ((pci_read32(&d, 0) & 0xFFFF) != 0x1022) return -1; pci_write32(&d, 0x60, 0x59800); u32 t = pci_read32(&d, 0x64); if (t && t != ~0u) return (int)(t >> 21) / 8 - (t >> 19 & 1 ? 49 : 0); }
    return -1;
}
static u32 now_mhz(void) { u32 best = 0, any = 0; for (int i = 0; i < g_ncpu; i++) { if (hz[i].mhz > any) any = hz[i].mhz; if (hz[i].load > 2 && hz[i].mhz > best) best = hz[i].mhz; } return best ? best : any ? any : base_mhz; }
void power_tell(void (*say)(const char *, ...)) {
    say("%s, mode %s, box %u, up to %u, steps %u/%u/%u, hottest %d C\nsleeps:", hwp ? "the CPU picks its speed" : legacy ? "we pick the speed" : "fixed speed", names[mode], base_mhz, top_mhz, lowest, middle, highest, warm());
    for (int i = 0; i < nnap; i++) say(" %x after %u us", nap[i].hint, nap[i].worth);
    say(nnap ? "\n" : " hlt\n"); for (int i = 0; i < g_ncpu; i++) say("core %d: %u MHz while awake, awake %u%%\n", i, hz[i].mhz, hz[i].load);
}
static long pw_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char b[160]; int t = warm(), n = snprintf(b, 160, "now=%u\nbase=%u\ntop=%u\n", now_mhz(), base_mhz, top_mhz); if (t > 0) n += snprintf(b + n, 20, "temp=%d\n", t); if (hwp || legacy) n += snprintf(b + n, 24, "mode=%s\n", names[mode]);
    if (*pos >= (u64)n) return 0; long r = uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; return r;
}
static long pw_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[40] = { 0 }; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = MIN(u->left, 39ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; for (char *p = b; *p; p++) if (*p == '\n') *p = 0;
    if (strncmp(b, "mode=", 5)) return -EINVAL; for (int i = 0; i < 3; i++) if (!strcmp(b + 5, names[i])) { mode = i; return (long)n; } return -EINVAL;       // the cores notice by themselves, within a tick
}
const struct fops power_fops = { .read = pw_rd, .write = pw_wr };
u32 power_top(void) { return top_mhz; }
