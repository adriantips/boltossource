// Inside the kernel: the bits cpu.c, mem.c and kernel.c share.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "abi.h"

#define KVBASE  0xFFFFFFFF80000000ull
#define PHYS    0xFFFF800000000000ull       // stage 2 maps the first 4 GiB here
#define P2V(p)  ((void *)((uint64_t)(p) + PHYS))
#define USER_TOP 0x0000800000000000ull

struct bootinfo {
    uint64_t fb_addr;
    uint32_t fb_w, fb_h, fb_pitch, fb_bpp;
    uint32_t e820_count, e820_addr, flags, drive;
} __attribute__((packed));

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8, rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vec, err, rip, cs, rflags, rsp, ss;
} regs_t;

static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" :: "a"(v), "Nd"(p)); }
static inline uint8_t inb(uint16_t p) { uint8_t v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline uint64_t rdtsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static inline uint64_t read_cr3(void) { uint64_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }
static inline void write_cr3(uint64_t v) { __asm__ volatile("mov %0, %%cr3" :: "r"(v) : "memory"); }
static inline uint64_t read_cr2(void) { uint64_t v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); return v; }

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int   memcmp(const void *a, const void *b, size_t n);

// cpu.c
void kprintf(const char *fmt, ...);
void cpu_init(void);
void tss_switch(uint64_t rsp0, const uint8_t *iopb);
void irq_mask(int irq, int masked);
void irq_eoi(int irq);
uint64_t tsc_calibrate(void);
__attribute__((noreturn)) void panic(const char *what, regs_t *r);

// mem.c
void     frames_init(struct bootinfo *bi);
uint64_t frames_free(void);
uint64_t as_new(void);
void     as_free(uint64_t cr3);
int      as_map(uint64_t cr3, uint64_t va, uint64_t pa, uint64_t flags);
int      as_ok(uint64_t cr3, uint64_t va, uint64_t n, int write);
int      as_copy(uint64_t cr3, uint64_t va, void *k, uint64_t n, int to_user);
int      elf_load(uint64_t cr3, const uint8_t *img, uint64_t size, uint64_t *entry);
extern uint64_t boot_cr3;

#define PTE_P   1ull
#define PTE_W   2ull
#define PTE_U   4ull
#define PTE_PCD 0x10ull
#define PTE_DEV (1ull << 9)     // device memory: unmap, never free
