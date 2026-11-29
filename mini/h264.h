#pragma once
#include <stdint.h>

typedef struct h264 h264;

typedef struct {
    const uint8_t *y, *u, *v;
    int w, h, stride, cstride;
    int64_t pts;
} h264_pic;

h264 *h264_open(const uint8_t *avcc, int len);
void  h264_close(h264 *d);
int   h264_decode(h264 *d, const uint8_t *au, int len, int64_t pts);
int   h264_output(h264 *d, h264_pic *p);
void  h264_flush(h264 *d);
const char *h264_error(h264 *d);
int   h264_prealloc(h264 *d, int nal_bytes, int pics);
