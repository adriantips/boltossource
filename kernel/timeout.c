#include <stdint.h>
#include "timeout.h"
#include "io.h"
#include "kprintf.h"

#define PIT_HZ        1193182u
#define CAL_US        10000u
#define CAL_LATCH     ((PIT_HZ * CAL_US) / 1000000u)

#define CAL_ABORT_CYCLES 5000000000ull

#define ASSUMED_TSC_PER_US 3000ull

static uint64_t g_tsc_per_us = ASSUMED_TSC_PER_US;
static int      g_calibrated;
static uint64_t g_base;

static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t calibrate(void) {
    uint8_t saved = inb(0x61);

    outb(0x61, (uint8_t)((saved & ~0x02u) | 0x01u));
    outb(0x43, 0xB0);
    outb(0x42, (uint8_t)(CAL_LATCH & 0xFF));
    outb(0x42, (uint8_t)(CAL_LATCH >> 8));

    uint64_t t0 = rdtsc();
    while (!(inb(0x61) & 0x20)) {
        if (rdtsc() - t0 > CAL_ABORT_CYCLES) { outb(0x61, saved); return 0; }
    }
    uint64_t t1 = rdtsc();

    outb(0x61, saved);

    uint64_t per_us = (t1 - t0) / CAL_US;
    if (per_us < 50 || per_us > 20000) return 0;
    return per_us;
}

void timeout_init(void) {
    uint64_t per_us = calibrate();
    g_calibrated = per_us != 0;
    if (g_calibrated) g_tsc_per_us = per_us;
    g_base = rdtsc();
    if (g_calibrated)
        kprintf("[ok] TSC %lu MHz; driver timeouts are wall-clock\n", g_tsc_per_us);
    else
        kprintf("[--] TSC would not calibrate against the PIT; assuming %lu MHz\n",
                g_tsc_per_us);
}

uint64_t tsc_hz(void) { return g_calibrated ? g_tsc_per_us * 1000000ull : 0; }

uint64_t now_us(void) { return (rdtsc() - g_base) / g_tsc_per_us; }

void delay_us(uint64_t us) {
    uint64_t target = now_us() + us;
    while (now_us() < target) __asm__ volatile("pause");
}
