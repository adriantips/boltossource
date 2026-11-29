#pragma once
#include <stdint.h>

typedef struct {
    uint64_t off;
    uint32_t size;
    int64_t  dts, pts;
    uint8_t  key;
} mp4_sample;

typedef struct {
    int         timescale;
    int64_t     duration;
    mp4_sample *s; int n;
} mp4_track;

typedef struct {
    mp4_track video, audio;
    int       w, h;
    uint8_t   avcc[512]; int avcc_len;
    uint8_t   asc[64];   int asc_len;
    int       channels, rate;
} mp4_t;

int  mp4_find_box(const uint8_t *buf, uint64_t len, const char *type, uint64_t *off, uint64_t *size);
int  mp4_parse(const uint8_t *moov, uint64_t len, mp4_t *m);
void mp4_free(mp4_t *m);
