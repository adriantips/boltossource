#pragma once
#include <stdint.h>

void pcspk_tone(uint32_t hz);
void pcspk_off(void);
void pcspk_set_enabled(int on);
int  pcspk_enabled(void);
