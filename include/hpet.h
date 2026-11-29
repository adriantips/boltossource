#pragma once
#include <stdint.h>

int      hpet_init(void);
int      hpet_present(void);
uint64_t hpet_ns(void);
uint64_t hpet_us(void);
void     hpet_delay_us(uint64_t us);
