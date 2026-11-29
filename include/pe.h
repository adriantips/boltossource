#pragma once
#include <stdint.h>

int pe_run(const uint8_t *image, uint32_t size);

uint8_t *pe_build_exe(int lang, const uint8_t *src, uint32_t len, uint32_t *out_sz);
