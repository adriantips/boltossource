#pragma once
#include <stdint.h>

/* Virtual memory layout:
 *
 *   0x0000000000000000 ..  user space (per process)
 *   0xFFFF800000000000 ..  PHYS_BASE: direct map of phys 0..4 GiB
 *   0xFFFF808000000000 ..  MMIO_BASE: device BARs that live above 4 GiB
 *   0xFFFFFFFF80000000 ..  KERNEL_VBASE: the kernel image
 *
 * The bootloader's low identity map is still there, but prefer P2V() in new code. */
#define KERNEL_VBASE 0xFFFFFFFF80000000ull
#define PHYS_BASE    0xFFFF800000000000ull
#define MMIO_BASE    0xFFFF808000000000ull   /* PML4 slot 257 */
#define PAGE_SIZE    0x1000ull

/* phys <-> direct-map virtual */
static inline void    *P2V(uint64_t p) { return (void *)(p + PHYS_BASE); }
static inline uint64_t V2P_DIRECT(void *v) { return (uint64_t)v - PHYS_BASE; }

/* kernel-image virtual (a linked symbol) -> physical */
static inline uint64_t KV2P(void *v) { return (uint64_t)v - KERNEL_VBASE; }
