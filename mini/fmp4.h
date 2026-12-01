#pragma once
#include <stdint.h>

// Fragmented MP4 audio (HLS fMP4, CMAF): the init segment and the media segments after it.
typedef struct {
    uint8_t  asc[64];
    int      asc_len;
    uint32_t timescale;
    int64_t  skip;
    int      channels, rate;
} fmp4_init_t;

typedef struct { uint32_t off, size; } fmp4_frame_t;

int fmp4_init(const uint8_t *p, uint32_t len, fmp4_init_t *out);
int fmp4_frames(const uint8_t *p, uint32_t len, fmp4_frame_t *out, int max, uint64_t *first_dts);
