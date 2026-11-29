#pragma once
#include <stdint.h>

#define LD_MAX_ERR    192
#define LD_MAX_INPUT  32

typedef struct {
    const char    *name;
    const uint8_t *data;
    uint32_t       len;
} ld_input_t;

typedef struct {
    uint32_t objects;
    uint32_t from_archives;
    uint32_t relocs;
    uint32_t text, data;
    uint32_t bss;
    uint64_t entry;
} ld_stats_t;

uint8_t *ld_link(const ld_input_t *in, int n, const char *entry,
                 uint32_t *len, ld_stats_t *stats, char *err, uint32_t errcap);
