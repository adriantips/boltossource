#pragma once
#include <stdint.h>

typedef struct {
    int       w, h;
    uint32_t *px;
} image_t;

image_t *image_decode(const uint8_t *buf, uint32_t len);

image_t *image_decode_upto(const uint8_t *buf, uint32_t len, int fit_dim);

void     image_free(image_t *im);
