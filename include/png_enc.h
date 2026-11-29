#pragma once
#include <stdint.h>

int png_encode(const uint32_t *px, int w, int h, uint8_t **out, uint32_t *outlen);

typedef struct png_anim png_anim;

png_anim *png_anim_begin(int w, int h);

int png_anim_add(png_anim *a, const uint32_t *px, int stride,
                 int x, int y, int w, int h);

void png_anim_hold(png_anim *a, uint32_t ms);

int  png_anim_finish(png_anim *a, uint8_t **out, uint32_t *outlen);
void png_anim_abort(png_anim *a);

uint32_t png_anim_bytes(const png_anim *a);
int      png_anim_frames(const png_anim *a);

uint32_t png_crc32(uint32_t crc, const uint8_t *d, uint32_t n);
uint32_t png_adler32(const uint8_t *d, uint32_t n);
