#include <stdint.h>
#include <stddef.h>
#include "hw.h"
#include "blk.h"
#include "dma.h"
#include "mmio.h"
#include "string.h"
#include "kprintf.h"
#include "timeout.h"

#define NVME_READY_US 20000000ull
#define NVME_CMD_US    5000000ull

#include "interrupts.h"

#define REG_CAP    0x00
#define REG_VS     0x08
#define REG_CC     0x14
#define REG_INTMS  0x0C
#define REG_CSTS   0x1C
#define REG_AQA    0x24
#define REG_ASQ    0x28
#define REG_ACQ    0x30
#define REG_DBS    0x1000

#define CC_EN      (1u << 0)
#define CSTS_RDY   (1u << 0)
#define CSTS_CFS   (1u << 1)

#define ADMIN_OP_CREATE_SQ  0x01
#define ADMIN_OP_CREATE_CQ  0x05
#define ADMIN_OP_IDENTIFY   0x06
#define IO_OP_FLUSH         0x00
#define IO_OP_WRITE         0x01
#define IO_OP_READ          0x02

#define QDEPTH   8

struct nvme_queue {
    volatile uint32_t *sqes;
    volatile uint32_t *cqes;
    uint64_t sq_phys, cq_phys;
    uint32_t sq_tail, cq_head;
    uint32_t phase;
    uint32_t sq_db, cq_db;
    struct dma_buf sq_buf, cq_buf;
};

static struct {
    int present;
    int irq_ok;
    volatile void *regs;
    uint32_t dstrd;
    struct nvme_queue admin, io;
    struct dma_buf bounce;
    uint64_t nsze;
    uint32_t lbads;
    uint16_t cid;
} nv;

#define NVME_MSI_VECTOR  (MSI_VECTOR_BASE + 1)

static volatile uint64_t nvme_irq_count;
static void nvme_irq(struct registers *r) { (void)r; nvme_irq_count++; }

static inline int ints_on(void) {
    uint64_t f; __asm__ volatile("pushfq; pop %0" : "=r"(f));
    return (int)((f >> 9) & 1u);
}

static inline uint32_t rd32(uint32_t off)            { return mmio_read32(nv.regs, off); }
static inline void     wr32(uint32_t off, uint32_t v){ mmio_write32(nv.regs, off, v); }
static void wr64(uint32_t off, uint64_t v) {
    wr32(off, (uint32_t)v);
    wr32(off + 4, (uint32_t)(v >> 32));
}

static void requeue(struct nvme_queue *q) {
    if (!q->sqes) return;
    memset((void *)q->cqes, 0, QDEPTH * 16);
    memset((void *)q->sqes, 0, QDEPTH * 64);
    q->sq_tail = q->cq_head = 0;
    q->phase   = 1;
}

static int alloc_queue(struct nvme_queue *q, uint32_t qid) {
    if (dma_alloc(QDEPTH * 64, &q->sq_buf) != 0) return -1;
    if (dma_alloc(QDEPTH * 16, &q->cq_buf) != 0) return -1;
    q->sqes    = (volatile uint32_t *)q->sq_buf.virt;
    q->cqes    = (volatile uint32_t *)q->cq_buf.virt;
    q->sq_phys = q->sq_buf.phys;
    q->cq_phys = q->cq_buf.phys;
    q->sq_tail = q->cq_head = 0;
    q->phase   = 1;
    uint32_t stride = 4u << nv.dstrd;
    q->sq_db = REG_DBS + (2 * qid)     * stride;
    q->cq_db = REG_DBS + (2 * qid + 1) * stride;
    return 0;
}

static int submit(struct nvme_queue *q, const uint32_t cmd[16]) {
    uint16_t cid = nv.cid++;
    volatile uint32_t *e = q->sqes + q->sq_tail * 16;
    for (int i = 0; i < 16; i++) e[i] = cmd[i];
    e[0] = (e[0] & 0x0000FFFFu) | ((uint32_t)cid << 16);

    q->sq_tail = (q->sq_tail + 1) % QDEPTH;
    __asm__ volatile("" ::: "memory");
    wr32(q->sq_db, q->sq_tail);

    volatile uint32_t *c = q->cqes + q->cq_head * 4;
    uint64_t deadline = now_us() + NVME_CMD_US;
    for (;;) {
        int expired = now_us() >= deadline;
        uint32_t dw3 = c[3];
        if (((dw3 >> 16) & 1u) == q->phase) {
            uint32_t status = (dw3 >> 17) & 0x7FFu;
            q->cq_head = (q->cq_head + 1) % QDEPTH;
            if (q->cq_head == 0) q->phase ^= 1;
            __asm__ volatile("" ::: "memory");
            wr32(q->cq_db, q->cq_head);
            return (int)status;
        }
        if (nv.irq_ok && ints_on()) __asm__ volatile("hlt");
        else                        __asm__ volatile("pause");
        if (expired) break;
    }
    kprintf("[nvme] submit timeout: sq_tail=%u cq_head=%u phase=%u dw3=%x\n",
            q->sq_tail, q->cq_head, q->phase, c[3]);
    return -1;
}

static int nvme_rw(uint64_t lba, uint32_t count, void *buf, int write) {
    uint8_t *p = buf;
    uint32_t per = 4096 / nv.lbads;
    while (count) {
        uint32_t n = count < per ? count : per;
        if (write) memcpy(nv.bounce.virt, p, n * nv.lbads);

        uint32_t cmd[16]; memset(cmd, 0, sizeof cmd);
        cmd[0]  = write ? IO_OP_WRITE : IO_OP_READ;
        cmd[1]  = 1;
        cmd[6]  = (uint32_t)nv.bounce.phys;
        cmd[7]  = (uint32_t)(nv.bounce.phys >> 32);
        cmd[10] = (uint32_t)lba;
        cmd[11] = (uint32_t)(lba >> 32);
        cmd[12] = (n - 1) & 0xFFFFu;

        if (submit(&nv.io, cmd) != 0) return -1;
        if (!write) memcpy(p, nv.bounce.virt, n * nv.lbads);

        lba   += n;
        p     += n * nv.lbads;
        count -= n;
    }
    return 0;
}
static int nvme_blk_read(blkdev_t *b, uint64_t lba, uint32_t count, void *buf) {
    (void)b; return nvme_rw(lba, count, buf, 0);
}
static int nvme_blk_write(blkdev_t *b, uint64_t lba, uint32_t count, const void *buf) {
    (void)b; return nvme_rw(lba, count, (void *)(uintptr_t)buf, 1);
}
static int nvme_blk_flush(blkdev_t *b) {
    (void)b;
    uint32_t cmd[16]; memset(cmd, 0, sizeof cmd);
    cmd[0] = IO_OP_FLUSH;
    cmd[1] = 1;
    return submit(&nv.io, cmd) == 0 ? 0 : -1;
}

static int identify_ns(void) {
    struct dma_buf id;
    if (dma_alloc(4096, &id) != 0) return -1;
    uint32_t cmd[16]; memset(cmd, 0, sizeof cmd);
    cmd[0]  = ADMIN_OP_IDENTIFY;
    cmd[1]  = 1;
    cmd[6]  = (uint32_t)id.phys;
    cmd[7]  = (uint32_t)(id.phys >> 32);
    cmd[10] = 0;
    if (submit(&nv.admin, cmd) != 0) { dma_free(&id); return -1; }

    uint8_t *d = id.virt;
    nv.nsze = *(uint64_t *)(d + 0);
    uint8_t flbas = d[26] & 0x0F;
    uint32_t fmt = *(uint32_t *)(d + 128 + flbas * 4);
    uint8_t lbads_log = (fmt >> 16) & 0xFF;
    nv.lbads = 1u << lbads_log;
    if (nv.lbads < 512) nv.lbads = 512;
    dma_free(&id);
    return 0;
}

static int register_io_queues(void) {
    uint32_t cmd[16];
    memset(cmd, 0, sizeof cmd);
    cmd[0]  = ADMIN_OP_CREATE_CQ;
    cmd[6]  = (uint32_t)nv.io.cq_phys;
    cmd[7]  = (uint32_t)(nv.io.cq_phys >> 32);
    cmd[10] = ((QDEPTH - 1) << 16) | 1;
    cmd[11] = 1u | (nv.irq_ok ? 2u : 0u);
    if (submit(&nv.admin, cmd) != 0) return -1;

    memset(cmd, 0, sizeof cmd);
    cmd[0]  = ADMIN_OP_CREATE_SQ;
    cmd[6]  = (uint32_t)nv.io.sq_phys;
    cmd[7]  = (uint32_t)(nv.io.sq_phys >> 32);
    cmd[10] = ((QDEPTH - 1) << 16) | 1;
    cmd[11] = (1u << 16) | 1;
    if (submit(&nv.admin, cmd) != 0) return -1;
    return 0;
}

static int create_io_queues(void) {
    if (alloc_queue(&nv.io, 1) != 0) return -1;
    return register_io_queues();
}

static int controller_start(void) {
    wr32(REG_CC, 0);
    wait_until(!(rd32(REG_CSTS) & CSTS_RDY), NVME_READY_US);
    if (!nv.irq_ok) wr32(REG_INTMS, 0xFFFFFFFFu);

    wr32(REG_AQA, ((QDEPTH - 1) << 16) | (QDEPTH - 1));
    wr64(REG_ASQ, nv.admin.sq_phys);
    wr64(REG_ACQ, nv.admin.cq_phys);

    wr32(REG_CC, (6u << 16) | (4u << 20) | (0u << 7) | CC_EN);

    uint64_t deadline = now_us() + NVME_READY_US;
    for (;;) {
        int expired = now_us() >= deadline;
        uint32_t s = rd32(REG_CSTS);
        if (s & CSTS_CFS) { kprintf("[nvme] controller fatal status\n"); return -1; }
        if (s & CSTS_RDY) return 0;
        if (expired) break;
    }
    kprintf("[nvme] controller not ready\n");
    return -1;
}

static int pci_reattach(void) {
    struct pci_dev pd;
    if (!pci_find_by_class(0x01, 0x08, &pd)) return -1;
    struct pci_bar bar;
    if (pci_bar(&pd, 0, &bar) != 0 || !bar.is_mmio) return -1;
    volatile void *regs = pci_map_bar(&bar);
    if (!regs) return -1;
    nv.regs = regs;
    pci_enable_bus_master(&pd);
    if (nv.irq_ok && pci_msi_enable(&pd, NVME_MSI_VECTOR) != 0) nv.irq_ok = 0;
    if (!nv.irq_ok) pci_write16(&pd, 0x04, pci_read16(&pd, 0x04) | (1u << 10));
    return 0;
}

static int nvme_blk_resume(blkdev_t *b) {
    (void)b;
    if (!nv.present) return 0;
    if (pci_reattach() != 0) return -1;
    requeue(&nv.admin);
    requeue(&nv.io);
    if (controller_start() != 0) return -1;
    return register_io_queues();
}

void nvme_init(void) {
    struct pci_dev pd;
    if (!pci_find_by_class(0x01, 0x08, &pd)) return;

    struct pci_bar bar;
    if (pci_bar(&pd, 0, &bar) != 0 || !bar.is_mmio || !pci_map_bar(&bar)) {
        kprintf("[nvme] BAR0 map failed\n");
        return;
    }
    nv.regs = bar.virt;
    pci_enable_bus_master(&pd);

    if (pci_msi_enable(&pd, NVME_MSI_VECTOR) == 0) {
        msi_install(NVME_MSI_VECTOR, nvme_irq);
        nv.irq_ok = 1;
    } else {
        pci_write16(&pd, 0x04, pci_read16(&pd, 0x04) | (1u << 10));
    }

    uint64_t cap = (uint64_t)rd32(REG_CAP) | ((uint64_t)rd32(REG_CAP + 4) << 32);
    nv.dstrd = (cap >> 32) & 0xF;

    if (alloc_queue(&nv.admin, 0) != 0) { kprintf("[nvme] admin queue OOM\n"); return; }
    if (controller_start() != 0) return;

    if (dma_alloc(4096, &nv.bounce) != 0) { kprintf("[nvme] bounce OOM\n"); return; }

    if (identify_ns() != 0)     { kprintf("[nvme] identify ns failed\n"); return; }
    if (create_io_queues() != 0){ kprintf("[nvme] create io queues failed\n"); return; }

    nv.present = 1;
    uint64_t mb = (nv.nsze * nv.lbads) / (1024 * 1024);
    kprintf("[nvme] %x:%x ns1 %luMiB %u-byte blocks (%s)\n",
            pd.vendor, pd.device, (unsigned long)mb, nv.lbads,
            nv.irq_ok ? "MSI irq" : "polled");

    blkdev_t b; memset(&b, 0, sizeof b);
    b.sectors     = nv.nsze;
    b.sector_size = nv.lbads;
    b.is_ssd      = 1;
    b.is_boot     = 0;
    b.read  = nvme_blk_read;
    b.write = nvme_blk_write;
    b.flush = nvme_blk_flush;
    b.resume = nvme_blk_resume;
    strncpy(b.name,  "nvme0n1",   sizeof b.name - 1);
    strncpy(b.model, "QEMU NVMe",  sizeof b.model - 1);
    blk_register(&b);
}
