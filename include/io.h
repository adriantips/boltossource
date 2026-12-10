#pragma once
#include <stdint.h>

#ifndef __wasm__
static inline void    outb(uint16_t p, uint8_t v)  { __asm__ volatile("outb %0, %1" :: "a"(v), "Nd"(p)); }
static inline uint8_t inb (uint16_t p)             { uint8_t r;  __asm__ volatile("inb %1, %0"  : "=a"(r) : "Nd"(p)); return r; }
static inline void    outw(uint16_t p, uint16_t v) { __asm__ volatile("outw %0, %1" :: "a"(v), "Nd"(p)); }
static inline uint16_t inw(uint16_t p)             { uint16_t r; __asm__ volatile("inw %1, %0"  : "=a"(r) : "Nd"(p)); return r; }
static inline void    outl(uint16_t p, uint32_t v) { __asm__ volatile("outl %0, %1" :: "a"(v), "Nd"(p)); }
static inline uint32_t inl(uint16_t p)             { uint32_t r; __asm__ volatile("inl %1, %0"  : "=a"(r) : "Nd"(p)); return r; }

static inline void io_wait(void) { outb(0x80, 0); }
static inline void cli(void)     { __asm__ volatile("cli"); }
static inline void sti(void)     { __asm__ volatile("sti"); }

static inline uint64_t irq_save(void) {
    uint64_t f;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void irq_restore(uint64_t f) {
    if (f & 0x200) __asm__ volatile("sti" ::: "memory");
}
static inline void hlt(void)     { __asm__ volatile("hlt"); }
static inline void cpu_pause(void) { __asm__ volatile("pause"); }
__attribute__((noreturn)) static inline void halt_forever(void) { for (;;) __asm__ volatile("cli; hlt"); }
static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t read_cr2(void){ uint64_t v; __asm__ volatile("mov %%cr2,%0":"=r"(v)); return v; }
#else
// In a browser tab there are no ports or interrupts, and hlt lets the page
// have a turn (wasm/platform.c).
void     wasm_idle(void);
void     wasm_halt(void) __attribute__((noreturn));
uint64_t wasm_cycles(void);
static inline void     outb(uint16_t p, uint8_t v)  { (void)p; (void)v; }
static inline uint8_t  inb (uint16_t p)             { (void)p; return 0; }
static inline void     outw(uint16_t p, uint16_t v) { (void)p; (void)v; }
static inline uint16_t inw (uint16_t p)             { (void)p; return 0; }
static inline void     outl(uint16_t p, uint32_t v) { (void)p; (void)v; }
static inline uint32_t inl (uint16_t p)             { (void)p; return 0; }
static inline void     io_wait(void) { }
static inline void     cli(void) { }
static inline void     sti(void) { }
static inline uint64_t irq_save(void) { return 0x200; }
static inline void     irq_restore(uint64_t f) { (void)f; }
static inline void     hlt(void) { wasm_idle(); }
static inline void     cpu_pause(void) { }
__attribute__((noreturn)) static inline void halt_forever(void) { wasm_halt(); }
static inline uint64_t rdtsc(void) { return wasm_cycles(); }
static inline uint64_t read_cr2(void) { return 0; }
#endif
