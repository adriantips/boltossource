#pragma once
#include <stdint.h>

int     sdio_init(void);
void    sdio_module_reset(int hold);
int     sdio_enable_fn(int fn);
int     sdio_enable_irq(int fn);
int     sdio_set_blksz(int fn, uint16_t bs);
int     sdio_cmd52(int write, int fn, uint32_t addr, uint8_t in, uint8_t *out);
uint8_t sdio_readb(int fn, uint32_t addr, int *err);
int     sdio_writeb(int fn, uint32_t addr, uint8_t v);
int     sdio_rw(int write, int fn, uint32_t addr, int incr, void *buf, uint32_t len);
int     sdio_irq_pending(void);
int     sdio_debug(char *out, int cap);
