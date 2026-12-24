// How fast is this CPU's counter? Ask the ACPI timer, then the HPET, then CPUID, then the old PIT.
#include "k.h"
#include "acpi.h"
#include "timeout.h"

const struct acpi_sdt_header *acpi_find(const char *sig);
static u64 hz, per_us = 3000, base; static u32 pmp; static volatile u8 *hp; static u64 hpf;
static u64 muldiv(u64 a, u64 b, u64 c) { u64 lo, hi; __asm__("mulq %3; divq %4" : "=&a"(lo), "=&d"(hi) : "0"(a), "r"(b), "r"(c) : "cc"); return lo; }
static u32 ref(void) { return pmp ? inl((u16)pmp) & 0xFFFFFF : *(volatile u32 *)(hp + 0xF0); }
// A pair of readings taken close together. If the machine blinked between them, try again.
static u64 pair(u32 *r) { u64 best = ~0ull, at = 0; for (int i = 0; i < 24; i++) { u64 a = rdtsc(); u32 v = ref(); u64 b = rdtsc(); if (b - a < best) { best = b - a; at = a + (b - a) / 2; *r = v; } } return at; }
static int has_ref(void) {
    const u8 *f = (const u8 *)acpi_find("FACP");
    if (f && !(*(const u32 *)(f + 112) >> 20 & 1)) pmp = *(const u32 *)(f + 76);
    if (pmp) { u32 a = ref(); for (int i = 0; i < 100000 && ref() == a; i++) __asm__ volatile("pause"); if (ref() != a) return 1; pmp = 0; }
    if (!acpi_get()->hpet_addr) return 0;
    hp = map_mmio(acpi_get()->hpet_addr, 4096, 0); u32 fs = *(volatile u32 *)(hp + 4); if (!fs || fs > 100000000) return 0;
    hpf = 1000000000000000ull / fs; *(volatile u32 *)(hp + 0x10) |= 1; return 1;
}
static u64 pit(void) {
    u8 s = inb(0x61); outb(0x61, (u8)((s & ~2) | 1)); outb(0x43, 0xB0); outb(0x42, 11931 & 255); outb(0x42, 11931 >> 8);
    u64 a = rdtsc(); while (!(inb(0x61) & 0x20)) if (rdtsc() - a > 5000000000ull) { outb(0x61, s); return 0; }
    u64 b = rdtsc(); outb(0x61, s); return (b - a) * 100;
}
void timeout_init(void) {
    const char *how = "ACPI timer"; base = rdtsc();
    if (has_ref()) {
        u32 r0 = 0, r1 = 0; u64 rf = pmp ? 3579545 : hpf, mask = pmp ? 0xFFFFFF : 0xFFFFFFFF; if (!pmp) how = "HPET";
        u64 t0 = pair(&r0); while (((ref() - r0) & mask) < rf / 40) __asm__ volatile("pause");
        u64 t1 = pair(&r1); u64 d = (r1 - r0) & mask; if (d) hz = muldiv(t1 - t0, rf, d);
    }
    if (hz < 50000000 || hz > 20000000000ull) { u32 a = 0x15, b, c = 0, d; __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d)); if (a && b && c && a < 1000) hz = (u64)c * b / a, how = "CPUID"; }
    if (hz < 50000000 || hz > 20000000000ull) { hz = pit(); how = "PIT"; }
    if (hz < 50000000 || hz > 20000000000ull) { hz = 3000000000ull; how = "a guess"; }
    per_us = hz / 1000000; base = rdtsc(); kprintf("[clock] %lu MHz, from the %s\n", per_us, how);
}
u64 tsc_hz(void) { return hz; }
u64 now_us(void) { return (rdtsc() - base) / per_us; }
void delay_us(u64 us) { u64 t = now_us() + us; while (now_us() < t) __asm__ volatile("pause"); }
// Counts per second of the LAPIC timer with the divider already set.
u64 lapic_measure(volatile u32 *init, volatile u32 *cnt) {
    *init = 0xFFFFFFFF; u64 a = rdtsc(); u32 c0 = *cnt; u64 t = hz / 50; while (rdtsc() - a < t) __asm__ volatile("pause");
    u64 best = ~0ull, at = 0; u32 c1 = 0; for (int i = 0; i < 24; i++) { u64 x = rdtsc(); u32 v = *cnt; u64 y = rdtsc(); if (y - x < best) best = y - x, at = x, c1 = v; }
    *init = 0; return muldiv(c0 - c1, hz, at - a);
}
