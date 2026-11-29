#pragma once
#include <stdint.h>
#include "glyphs.h"

/* Icons (full colour, ICON_*) and glyphs (monochrome Lucide symbols, GLYPH_*).
 * Atlases are decoded the first time a size is used. */

void icon_draw(int id, int x, int y, int size, int alpha);
void glyph_draw(int id, int x, int y, int size, uint32_t color, int alpha);
/* Centred on (cx, cy), which is what nearly every caller wants. */
void icon_draw_c(int id, int cx, int cy, int size, int alpha);
void glyph_draw_c(int id, int cx, int cy, int size, uint32_t color, int alpha);
/* Decode the sizes the desktop needs before it is on screen, so the first
 * frame does not pause on PNG inflate. */
void icons_preload(void);
/* A 32x32 premultiplied cursor image (CURSOR_*, glyphs.h); 0 if missing. */
int  cursor_image(int kind, const uint32_t **px, int *stride);
