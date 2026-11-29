#pragma once
#include <stdint.h>

#define KERNEL_VBASE 0xFFFFFFFF80000000ull
#define PHYS_BASE    0xFFFF800000000000ull
#define MMIO_BASE    0xFFFF808000000000ull
#define PAGE_SIZE    0x1000ull

static inline void    *P2V(uint64_t p) { return (void *)(p + PHYS_BASE); }
static inline uint64_t V2P_DIRECT(void *v) { return (uint64_t)v - PHYS_BASE; }

static inline uint64_t KV2P(void *v) { return (uint64_t)v - KERNEL_VBASE; }
