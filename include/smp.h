#pragma once
#include <stdint.h>

#define SMP_MAX_CPUS 64

struct percpu {
    uint64_t self;
    uint32_t cpu_index;
    uint8_t  lapic_id;
    uint8_t  online;
    uint8_t  is_bsp;
    uint64_t idle_ticks;
    uint64_t kernel_stack;
};

void  smp_init(void);
int   smp_cpu_count(void);
struct percpu *this_cpu(void);
uint32_t smp_cpu_index(void);

void  smp_reload_gs_base(void);
