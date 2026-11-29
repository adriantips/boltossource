#pragma once
#include <stdint.h>
void gdt_init(void);

void tss_set_rsp0(uint64_t top);

void gdt_load_ap(void);
