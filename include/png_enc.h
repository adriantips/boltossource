#pragma once
#include <stdint.h>

/* PNG encoder: 8-bit truecolour, LZ77 over a 32 KiB window, fixed-Huffman deflate.
 * Flat UI screenshots shrink 20-50x. */

/* Encode w*h ARGB pixels (0xAARRGGBB, row-major) as an RGB PNG. Alpha is
 * dropped: everything that produces one of these is opaque, and a colour
 * type nobody needs costs a byte a pixel.
 *
 * On success returns 0 and hands back a kmalloc'd buffer in *out (free it with
 * kfree) and its length in *outlen. Returns -1 on bad arguments or OOM. */
int png_encode(const uint32_t *px, int w, int h, uint8_t **out, uint32_t *outlen);

/* Animated PNG: same encoder, more frames. Frames after the first only carry the
 * rectangle that changed. */
typedef struct png_anim png_anim;

png_anim *png_anim_begin(int w, int h);

/* Add a frame from the `stride`-pixel-wide image `px`, covering (x,y,w,h).
 * The first frame must cover the whole image; it becomes the PNG's own. */
int png_anim_add(png_anim *a, const uint32_t *px, int stride,
                 int x, int y, int w, int h);

/* How long the newest frame has been on screen, in ms. Call it as often as you
 * like; it overwrites rather than accumulating. */
void png_anim_hold(png_anim *a, uint32_t ms);

/* Close the file. Hands back a kmalloc'd buffer (kfree it) and frees `a`
 * either way. -1 if anything went wrong along the way. */
int  png_anim_finish(png_anim *a, uint8_t **out, uint32_t *outlen);
void png_anim_abort(png_anim *a);

uint32_t png_anim_bytes(const png_anim *a);    /* written so far */
int      png_anim_frames(const png_anim *a);

/* The pieces, exposed because they are generally useful and because the host
 * test checks them against known vectors. */
uint32_t png_crc32(uint32_t crc, const uint8_t *d, uint32_t n);   /* seed 0 */
uint32_t png_adler32(const uint8_t *d, uint32_t n);
