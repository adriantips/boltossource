#pragma once
#include <stdint.h>

typedef struct {
    float ring;
    float spin;
    float bolt;
    float sheen;
    float glow;
    float stroke;
} bm_pose_t;

#define BM_STILL ((bm_pose_t){ 1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f })

void boltmark_raster(const bm_pose_t *p, float size, int x0, int y0, int w, int h,
                     uint8_t *mark, uint8_t *sheen, uint8_t *glow, int stride);

void boltmark_center(int cx, int cy, int size, int *x, int *y);

float bm_stroke_for(int size);

void boltmark_draw(int x, int y, int size, uint32_t c, int alpha);

void boltmark_draw_pose(int x, int y, int size, const bm_pose_t *p,
                        uint32_t mc, int ma, uint32_t sc, int sa, uint32_t gc, int ga);

void boltmark_release(void);

float bm_clamp01(float t);
float bm_ease_out(float t);
float bm_ease_in_out(float t);
float bm_span(float t, float a, float b);
