#pragma once
#include <stdint.h>

int inflate_raw(const uint8_t *src, uint32_t slen, uint8_t *dst, uint32_t dcap, uint32_t *dlen);
int gunzip(const uint8_t *src, uint32_t slen, uint8_t *dst, uint32_t dcap, uint32_t *dlen);
