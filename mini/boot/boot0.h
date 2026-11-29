#pragma once
#include <stdint.h>

int  clock_init(void);
int  clock_cpu_mhz(uint32_t mhz);

int  pmic_init(void);
int  pmic_read(uint8_t reg, uint8_t *v);
int  pmic_write(uint8_t reg, uint8_t v);
void pmic_power_off(void);

uint64_t dram_init(void);

void wdt_start(void);
void wdt_stop(void);
