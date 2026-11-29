#pragma once
#include <stdint.h>

typedef struct {
    uint64_t used;
    uint64_t total;
    uint64_t free_bytes;
    uint64_t largest_free;
    uint32_t blocks;
    uint32_t free_blocks;
    uint64_t failures;
    uint64_t bad_frees;
} kheap_stats;

void  kheap_init(void);
void  kheap_window(uint64_t *phys, uint64_t *bytes);
void *kmalloc(uint64_t size);
void  kfree(void *p);
void  kheap_usage(uint64_t *used, uint64_t *total);
void  kheap_get_stats(kheap_stats *s);
int   kheap_check(void);
