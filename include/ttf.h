#pragma once
#include <stdint.h>

int  ttf_init(void);
int  ttf_ready(void);

int  ttf_glyph(uint32_t cp, int px, const uint8_t **bmp, int *w, int *h,
               int *advance, int *bearing_x, int *bearing_y, int *ascent_px);

typedef void (*ttf_plot_fn)(int x, int y, uint8_t cov, void *ctx);

int  ttf_draw(const char *s, int x, int y_baseline, int px, ttf_plot_fn plot, void *ctx);
int  ttf_text_width(const char *s, int px);
int  ttf_line_height(int px);
