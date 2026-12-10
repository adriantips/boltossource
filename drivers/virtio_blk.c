#include <stdint.h>
#include "io.h"
#include "virtio.h"
#include "blk.h"
#include "hw.h"
#include "driver.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// virtio-blk: the disk every KVM/QEMU/cloud VM hands you. One request in flight, polled.

#define F_RO     (1ull << 5)
#define F_FLUSH  (1ull << 9)
#define T_IN     0
#define T_OUT    1
#define T_FLUSH  4
#define CHUNK    (64u * 1024)
#define MAX_VBLK 4

struct vblk {
    struct vdev v;
    struct virtq q;
    struct dma_buf io;  // header, status byte, then the data bounce
    int ro, flush;
    uint64_t reqs;
};

static struct vblk disks[MAX_VBLK];
static int ndisks;

static int request(struct vblk *d, uint32_t type, uint64_t lba, void *buf, uint32_t bytes) {
    uint8_t *base = d->io.virt;
    uint32_t *hdr = (uint32_t *)base;
    hdr[0] = type; hdr[1] = 0;
    *(uint64_t *)(base + 8) = lba;
    volatile uint8_t *status = base + 16;
    *status = 0xFF;
    uint8_t *data = base + 512;
    if (type == T_OUT && bytes) memcpy(data, buf, bytes);

    volatile struct vring_desc *ds = d->q.desc;
    ds[0].addr = d->io.phys;       ds[0].len = 16; ds[0].flags = VRING_F_NEXT; ds[0].next = 1;
    if (bytes) {
        ds[1].addr = d->io.phys + 512; ds[1].len = bytes;
        ds[1].flags = (uint16_t)(VRING_F_NEXT | (type == T_IN ? VRING_F_WRITE : 0)); ds[1].next = 2;
    } else {
        ds[0].next = 2;
    }
    ds[2].addr = d->io.phys + 16; ds[2].len = 1; ds[2].flags = VRING_F_WRITE; ds[2].next = 0;
    vio_push(&d->q, 0);
    for (uint32_t g = 0; g < 200000000u; g++) {
        if (vio_pop(&d->q, 0) >= 0) break;
        cpu_pause();
    }
    (void)vio_isr(&d->v);
    d->reqs++;
    if (*status != 0) return -1;
    if (type == T_IN && bytes) memcpy(buf, data, bytes);
    return 0;
}

static int vb_rw(blkdev_t *b, uint64_t lba, uint32_t count, void *buf, uint32_t type) {
    struct vblk *d = b->drv;
    uint8_t *p = buf;
    while (count) {
        uint32_t n = count > CHUNK / 512 ? CHUNK / 512 : count;
        if (request(d, type, lba, p, n * 512)) return -1;
        lba += n; p += n * 512; count -= n;
    }
    return 0;
}

static int vb_read(blkdev_t *b, uint64_t lba, uint32_t count, void *buf) { return vb_rw(b, lba, count, buf, T_IN); }
static int vb_write(blkdev_t *b, uint64_t lba, uint32_t count, const void *buf) {
    struct vblk *d = b->drv;
    if (d->ro) return -1;
    return vb_rw(b, lba, count, (void *)buf, T_OUT);
}
static int vb_flush(blkdev_t *b) {
    struct vblk *d = b->drv;
    return d->flush ? request(d, T_FLUSH, 0, 0, 0) : 0;
}

static void attach(const struct pci_dev *p) {
    if (ndisks >= MAX_VBLK) return;
    struct vblk *d = &disks[ndisks];
    memset(d, 0, sizeof *d);
    if (vio_open(p, &d->v, F_RO | F_FLUSH) || !d->v.devcfg) {
        kprintf("[virtio-blk] %x:%x.%x has no virtio 1.0 interface\n", p->bus, p->slot, p->func);
        return;
    }
    if (vio_queue(&d->v, 0, 16, &d->q) || dma_alloc(512 + CHUNK, &d->io)) return;
    vio_ready(&d->v);
    d->ro = (d->v.features & F_RO) != 0;
    d->flush = (d->v.features & F_FLUSH) != 0;
    uint64_t cap = *(volatile uint32_t *)d->v.devcfg | (uint64_t)*(volatile uint32_t *)(d->v.devcfg + 4) << 32;

    blkdev_t b;
    memset(&b, 0, sizeof b);
    snprintf(b.name, sizeof b.name, "vd%c", 'a' + ndisks);
    strlcpy(b.model, "virtio block device", sizeof b.model);
    b.sectors = cap;
    b.sector_size = 512;
    b.is_ssd = 1;
    b.drv = d;
    b.read = vb_read; b.write = vb_write; b.flush = vb_flush;
    ndisks++;
    driver_claim(p, "virtio-blk");
    kprintf("[virtio-blk] %04x:%04x -> %s, %lu MB%s\n", p->vendor, p->device, b.name,
            (unsigned long)(cap >> 11), d->ro ? " (read-only)" : "");
    blk_register(&b);
}

void virtio_blk_init(void) {
    static struct pci_dev all[128];
    int n = pci_scan(all, 128);
    for (int i = 0; i < n; i++)
        if (all[i].vendor == 0x1AF4 && (all[i].device == 0x1001 || all[i].device == 0x1042)) attach(&all[i]);
}
