#include <stdint.h>
#include "virtio.h"
#include "hw.h"
#include "kprintf.h"
#include "string.h"

#define C_DFSEL   0x00
#define C_DF      0x04
#define C_GFSEL   0x08
#define C_GF      0x0C
#define C_STATUS  0x14
#define C_QSEL    0x16
#define C_QSIZE   0x18
#define C_QENABLE 0x1C
#define C_QNOFF   0x1E
#define C_QDESC   0x20
#define C_QAVAIL  0x28
#define C_QUSED   0x30

#define S_ACK      1
#define S_DRIVER   2
#define S_OK       4
#define S_FEAT_OK  8

static void w8(volatile uint8_t *b, int o, uint8_t v)   { *(volatile uint8_t *)(b + o) = v; }
static void w16(volatile uint8_t *b, int o, uint16_t v) { *(volatile uint16_t *)(b + o) = v; }
static void w32(volatile uint8_t *b, int o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static uint8_t  r8(volatile uint8_t *b, int o)  { return *(volatile uint8_t *)(b + o); }
static uint16_t r16(volatile uint8_t *b, int o) { return *(volatile uint16_t *)(b + o); }
static uint32_t r32(volatile uint8_t *b, int o) { return *(volatile uint32_t *)(b + o); }
static void w64(volatile uint8_t *b, int o, uint64_t v) { w32(b, o, (uint32_t)v); w32(b, o + 4, (uint32_t)(v >> 32)); }

static volatile uint8_t *map(const struct pci_dev *p, int bar, uint32_t off) {
    static struct { struct pci_dev p; int bar; volatile uint8_t *virt; } cache[16];
    for (int i = 0; i < 16; i++)
        if (cache[i].virt && cache[i].bar == bar && cache[i].p.bus == p->bus &&
            cache[i].p.slot == p->slot && cache[i].p.func == p->func)
            return cache[i].virt + off;
    struct pci_bar b;
    if (pci_bar(p, bar, &b) != 0 || !b.is_mmio || !pci_map_bar(&b)) return 0;
    for (int i = 0; i < 16; i++)
        if (!cache[i].virt) { cache[i].p = *p; cache[i].bar = bar; cache[i].virt = b.virt; break; }
    return (volatile uint8_t *)b.virt + off;
}

int vio_open(const struct pci_dev *p, struct vdev *v, uint64_t want) {
    memset(v, 0, sizeof *v);
    v->pci = *p;
    if (!(pci_read16(p, 0x06) & 0x10)) return -1;
    uint8_t cap = (uint8_t)(pci_cfg_read8(p->bus, p->slot, p->func, 0x34) & 0xFC);
    for (int guard = 0; cap && guard < 48; guard++) {
        uint8_t id   = pci_cfg_read8(p->bus, p->slot, p->func, cap);
        uint8_t next = pci_cfg_read8(p->bus, p->slot, p->func, (uint8_t)(cap + 1));
        if (id == 0x09) {
            uint8_t type = pci_cfg_read8(p->bus, p->slot, p->func, (uint8_t)(cap + 3));
            uint8_t bar  = pci_cfg_read8(p->bus, p->slot, p->func, (uint8_t)(cap + 4));
            uint32_t off = pci_cfg_read32(p->bus, p->slot, p->func, (uint8_t)(cap + 8));
            volatile uint8_t *m = bar < 6 ? map(p, bar, off) : 0;
            if (type == 1) v->common = m;
            else if (type == 2) {
                v->notify = m;
                v->notify_mul = pci_cfg_read32(p->bus, p->slot, p->func, (uint8_t)(cap + 16));
            }
            else if (type == 3) v->isr = m;
            else if (type == 4) v->devcfg = m;
        }
        cap = (uint8_t)(next & 0xFC);
    }
    if (!v->common || !v->notify || !v->isr) return -1;
    pci_write16(p, 0x04, (uint16_t)(pci_read16(p, 0x04) | 0x6));

    w8(v->common, C_STATUS, 0);
    for (int g = 0; g < 100000 && r8(v->common, C_STATUS); g++) { }
    w8(v->common, C_STATUS, S_ACK);
    w8(v->common, C_STATUS, S_ACK | S_DRIVER);
    w32(v->common, C_DFSEL, 0);
    uint64_t have = r32(v->common, C_DF);
    w32(v->common, C_DFSEL, 1);
    have |= (uint64_t)r32(v->common, C_DF) << 32;
    uint64_t take = (have & want) | (1ull << 32);  // VERSION_1 is the price of admission
    w32(v->common, C_GFSEL, 0); w32(v->common, C_GF, (uint32_t)take);
    w32(v->common, C_GFSEL, 1); w32(v->common, C_GF, (uint32_t)(take >> 32));
    w8(v->common, C_STATUS, S_ACK | S_DRIVER | S_FEAT_OK);
    if (!(r8(v->common, C_STATUS) & S_FEAT_OK)) return -1;
    v->features = take;
    return 0;
}

int vio_queue(struct vdev *v, uint16_t index, uint16_t max, struct virtq *q) {
    memset(q, 0, sizeof *q);
    w16(v->common, C_QSEL, index);
    uint16_t n = r16(v->common, C_QSIZE);
    if (!n) return -1;
    if (n > max) { n = max; w16(v->common, C_QSIZE, n); }
    uint64_t dsz = 16ull * n, asz = 6 + 2ull * n, usz = 6 + 8ull * n;
    uint64_t aoff = dsz, uoff = (dsz + asz + 3) & ~3ull;
    if (dma_alloc(uoff + usz, &q->mem)) return -1;
    q->desc  = q->mem.virt;
    q->avail = (volatile uint16_t *)((uint8_t *)q->mem.virt + aoff);
    q->used  = (volatile uint16_t *)((uint8_t *)q->mem.virt + uoff);
    q->size  = n;
    q->index = index;
    w64(v->common, C_QDESC, q->mem.phys);
    w64(v->common, C_QAVAIL, q->mem.phys + aoff);
    w64(v->common, C_QUSED, q->mem.phys + uoff);
    q->notify = (volatile uint16_t *)(v->notify + (uint32_t)r16(v->common, C_QNOFF) * v->notify_mul);
    w16(v->common, C_QENABLE, 1);
    return 0;
}

void vio_ready(struct vdev *v) {
    w8(v->common, C_STATUS, S_ACK | S_DRIVER | S_FEAT_OK | S_OK);
}

void vio_push(struct virtq *q, uint16_t head) {
    q->avail[2 + q->next_avail % q->size] = head;
    __asm__ volatile("mfence" ::: "memory");
    q->next_avail++;
    q->avail[1] = q->next_avail;
    __asm__ volatile("mfence" ::: "memory");
    *q->notify = q->index;
}

// The next finished chain's head, or -1. len gets what the device wrote.
int vio_pop(struct virtq *q, uint32_t *len) {
    if (q->last_used == q->used[1]) return -1;
    __asm__ volatile("" ::: "memory");
    volatile struct vring_used_elem *e = vio_used_elem(q, (uint16_t)(q->last_used % q->size));
    if (len) *len = e->len;
    q->last_used++;
    return (int)e->id;
}

uint8_t vio_isr(struct vdev *v) { return r8(v->isr, 0); }
