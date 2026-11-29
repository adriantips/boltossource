#pragma once
#include <stdint.h>
#include "boot.h"

void     fb_init(struct bootinfo *bi);
int      fb_present(void);
int      fb_set_mode(uint32_t w, uint32_t h);
uint32_t fb_width(void);
uint32_t fb_height(void);
uint64_t fb_phys(void);
uint32_t fb_pitch_px(void);

extern volatile int g_fb_exclusive;
void     fb_pixel(uint32_t x, uint32_t y, uint32_t color);
void     fb_fill(uint32_t color);
void     fb_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void     fb_blit(const uint32_t *src);
void     fb_present_rect(const uint32_t *src, int stride, int x, int y, int w, int h,
                         int lw, int lh, int ox, int oy, int ow, int oh);
int      fb_capture(uint32_t *dst);

void     fb_set_dim(int pct);
int      fb_dim(void);
void     fb_blit_scaled(const uint32_t *src, uint32_t sw, uint32_t sh,
                        uint32_t dx, uint32_t dy, uint32_t dw, uint32_t dh);
