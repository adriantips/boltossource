#pragma once
#include <stdint.h>

typedef struct {
    uint32_t *px;
    int       w, h;
    int       stride;
} surface_t;

typedef struct { int x, y, w, h; } rect_t;

void gfx_bind(surface_t *s, int ox, int oy, int bx, int by, int bw, int bh);
surface_t *gfx_target(int *ox, int *oy);
void gfx_clip_push(int x, int y, int w, int h);
void gfx_clip_pop(void);
void gfx_clip_get(int *x, int *y, int *w, int *h);
int  gfx_clip_empty(void);
int  gfx_clip_hits(int x, int y, int w, int h);

#ifdef GFX_ALPHA
#define GFX_OPAQUE(c) ((uint32_t)(c) | 0xFF000000u)
static inline uint32_t gfx_mix(uint32_t d, uint32_t s, uint32_t a256) {
    s |= 0xFF000000u;
    uint32_t rb = ((s & 0xFF00FFu) * a256 + (d & 0xFF00FFu) * (256u - a256)) >> 8;
    uint32_t ag = ((s >> 8) & 0xFF00FFu) * a256 + ((d >> 8) & 0xFF00FFu) * (256u - a256);
    return (rb & 0xFF00FFu) | (ag & 0xFF00FF00u);
}
#else
#define GFX_OPAQUE(c) (c)
static inline uint32_t gfx_mix(uint32_t d, uint32_t s, uint32_t a256) {
    uint32_t rb = ((s & 0xFF00FFu) * a256 + (d & 0xFF00FFu) * (256u - a256)) >> 8;
    uint32_t g  = ((s & 0x00FF00u) * a256 + (d & 0x00FF00u) * (256u - a256)) >> 8;
    return (rb & 0xFF00FFu) | (g & 0x00FF00u);
}
#endif
static inline uint32_t gfx_a256(int a) { return (uint32_t)(a + (a >> 7)); }
uint32_t gfx_lerp(uint32_t a, uint32_t b, int t, int tmax);
uint32_t gfx_shade(uint32_t c, int pct);
int      gfx_luma(uint32_t c);

void gfx_fill(int x, int y, int w, int h, uint32_t c);
void gfx_fill_a(int x, int y, int w, int h, uint32_t c, int a);
void gfx_vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bot, int a);
void gfx_hgrad(int x, int y, int w, int h, uint32_t left, uint32_t right, int a);

void gfx_rrect(int x, int y, int w, int h, int r, uint32_t c, int a);
void gfx_rrect4(int x, int y, int w, int h, int tl, int tr, int br, int bl, uint32_t c, int a);
void gfx_rrect_vgrad(int x, int y, int w, int h, int r, uint32_t top, uint32_t bot, int a);
void gfx_rrect_stroke(int x, int y, int w, int h, int r, int t, uint32_t c, int a);
void gfx_rrect_stroke2(int x, int y, int w, int h, int r, uint32_t c, int a_top, int a_bot);

void gfx_circle(float cx, float cy, float r, uint32_t c, int a);
void gfx_ring(float cx, float cy, float r, float t, uint32_t c, int a);
void gfx_line(float x0, float y0, float x1, float y1, float width, uint32_t c, int a);
void gfx_arc(float cx, float cy, float r, float t, float a0, float a1, uint32_t c, int a);

void gfx_shadow(int x, int y, int w, int h, int r, int blur, int dy, int spread, int opacity);

void gfx_image(int x, int y, int w, int h, const uint32_t *src, int sw, int sh, int alpha);
void gfx_image_sub(int x, int y, int w, int h, const uint32_t *src, int sw, int sh, int stride, int alpha);
void gfx_image_rr(int x, int y, int w, int h, const uint32_t *src, int sw, int sh, int r, int alpha);
void gfx_mask(int x, int y, const uint8_t *m, int mw, int mh, int mstride, uint32_t c, int a);
void gfx_copy(int dx, int dy, const surface_t *s, int sx, int sy, int w, int h);
void gfx_copy_rr(int dx, int dy, const surface_t *s, int r, int a);
void gfx_surface_scaled(int x, int y, int w, int h, const surface_t *s, int r, int a);

void gfx_memcpy32(uint32_t *d, const uint32_t *s, int n);
void gfx_memset32(uint32_t *d, uint32_t v, int n);

typedef struct {
    uint32_t tint;
    int      tint_a;
    int      sat;
    int      blur;
    int      lift;
} glass_t;

typedef struct {
    int       x, y, w, h;
    int       sw, sh, f;
    uint32_t *small;
    int       cap;
    int       valid;
    uint32_t *full;
    int       fx, fy, fw, fh, fcap;
} backdrop_t;

void gfx_backdrop_capture(backdrop_t *b, int x, int y, int w, int h, const glass_t *g);
void gfx_backdrop_draw(const backdrop_t *b, int x, int y, int w, int h, int r, int a);
void gfx_backdrop_free(backdrop_t *b);
void gfx_backdrop_source(const uint32_t *px, int sw, int sh, int dim);
void gfx_blur_surface(const surface_t *src, surface_t *dst, const glass_t *g);
