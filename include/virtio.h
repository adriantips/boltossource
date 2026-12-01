#pragma once
#include <stdint.h>
#include "hw.h"
#include "dma.h"

// virtio 1.0 over PCI (the "modern" transport): capabilities point at register windows in BARs.

struct vring_desc  { uint64_t addr; uint32_t len; uint16_t flags, next; } __attribute__((packed));
struct vring_used_elem { uint32_t id, len; } __attribute__((packed));

#define VRING_F_NEXT  1
#define VRING_F_WRITE 2

struct virtq {
    struct dma_buf mem;
    volatile struct vring_desc *desc;
    volatile uint16_t *avail;              // flags, idx, ring[size]
    volatile uint16_t *used;               // flags, idx, then elems
    uint16_t size, last_used, next_avail;
    volatile uint16_t *notify;
    uint16_t index;
};

struct vdev {
    struct pci_dev pci;
    volatile uint8_t *common, *isr, *devcfg, *notify;
    uint32_t notify_mul;
    uint64_t features;
};

int  vio_open(const struct pci_dev *p, struct vdev *v, uint64_t want_features);
int  vio_queue(struct vdev *v, uint16_t index, uint16_t max, struct virtq *q);
void vio_ready(struct vdev *v);
void vio_push(struct virtq *q, uint16_t head);
int  vio_pop(struct virtq *q, uint32_t *len);
uint8_t vio_isr(struct vdev *v);

static inline volatile struct vring_used_elem *vio_used_elem(struct virtq *q, uint16_t i) {
    return (volatile struct vring_used_elem *)(q->used + 2) + i;
}
