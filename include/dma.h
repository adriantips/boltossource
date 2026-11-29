#pragma once
#include <stdint.h>

struct dma_buf {
    void    *virt;
    uint64_t phys;
    uint64_t size;
};

int  dma_alloc(uint64_t size, struct dma_buf *out);
void dma_free(struct dma_buf *buf);
