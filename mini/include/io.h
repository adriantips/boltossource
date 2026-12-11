#pragma once
#include <stdint.h>

static inline void cli(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }
static inline void sti(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static inline void hlt(void) { __asm__ volatile("wfi" ::: "memory"); }
extern volatile uint32_t mini_heap_lock[16];
static inline uint64_t irq_save(void) {
    uint64_t f;
    __asm__ volatile("mrs %0, daif\nmsr daifset, #2" : "=r"(f) :: "memory");
    for (;;) {
        while (__atomic_load_n(&mini_heap_lock[0], __ATOMIC_RELAXED)) __asm__ volatile("yield");
        if (!__atomic_exchange_n(&mini_heap_lock[0], 1u, __ATOMIC_ACQUIRE)) break;
    }
    return f;
}
static inline void irq_restore(uint64_t f) {
    __atomic_store_n(&mini_heap_lock[0], 0u, __ATOMIC_RELEASE);
    __asm__ volatile("msr daif, %0" :: "r"(f) : "memory");
}
// the generic timer stands in for x86's cycle counter
static inline uint64_t rdtsc(void) { uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
