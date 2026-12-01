#pragma once
#include <stdint.h>

int twi_init(int n);
int twi_bus(void);
int twi_xfer(uint8_t addr, const uint8_t *w, int wlen, uint8_t *r, int rlen);
int twi_probe(uint8_t addr);
int twi_report(char *out, int cap);
int twi_oled_page(int page, const uint8_t *cols128);
