#pragma once
#include <stdint.h>

/* SMP: copy the trampoline to low memory, then INIT-SIPI-SIPI every other core into
 * long mode. */

#define SMP_MAX_CPUS 64

struct percpu {
    uint64_t self;           /* GS base points here (must be first field) */
    uint32_t cpu_index;
    uint8_t  lapic_id;
    uint8_t  online;
    uint8_t  is_bsp;
    uint64_t idle_ticks;
    uint64_t kernel_stack;   /* top of this CPU's stack */
};

void  smp_init(void);
int   smp_cpu_count(void);          /* CPUs successfully brought online (incl. BSP) */
struct percpu *this_cpu(void);      /* per-CPU block of the calling core */
uint32_t smp_cpu_index(void);

/* Put GS_BASE back after something reloaded the segment registers. Loading the
 * GS selector in long mode zeroes GS_BASE, so gdt_init() destroys it; anything
 * that calls gdt_init() a second time has to call this after. */
void  smp_reload_gs_base(void);
