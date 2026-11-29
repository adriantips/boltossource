#pragma once
#include <stdint.h>
#include "glyphs.h"

void icon_draw(int id, int x, int y, int size, int alpha);
void glyph_draw(int id, int x, int y, int size, uint32_t color, int alpha);
void icon_draw_c(int id, int cx, int cy, int size, int alpha);
void glyph_draw_c(int id, int cx, int cy, int size, uint32_t color, int alpha);
void icons_preload(void);
int  cursor_image(int kind, const uint32_t **px, int *stride);
