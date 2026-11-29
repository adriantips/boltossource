#pragma once
#include <stdint.h>

#define ASM_LOAD_BASE 0x400000ull
#define ASM_MAX_ERR   128

uint8_t *asm_assemble(const char *src, uint32_t *len, char *err, uint32_t errcap);

uint8_t *asm_assemble_obj(const char *src, uint32_t *len, char *err, uint32_t errcap);
