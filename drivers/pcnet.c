#include <stdint.h>
#include "hw.h"
#include "io.h"
#include "dma.h"
#include "netif.h"
#include "driver.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"
#include "pcimatch.h"

// AMD PCnet-PCI II / PCnet-FAST III (Am79C970A/973): VirtualBox's favourite card.
// 32-bit I/O mode, SWSTYLE 2 descriptors.

#define P_APROM 0x00
#define P_RDP   0x10
#define P_RAP   0x14
#define P_RESET 0x18
#define P_BDP   0x1C

#define CSR0_INIT 0x0001
#define CSR0_STRT 0x0002
#define CSR0_TDMD 0x0008
#define CSR0_IENA 0x0040
#define CSR0_IDON 0x0100
#define CSR0_TINT 0x0200
#define CSR0_RINT 0x0400

#define D_OWN (1u << 31)
#define D_ERR (1u << 30)
#define D_STP (1u << 25)
#define D_ENP (1u << 24)

#define RLEN  4  // 16 receive descriptors
#define TLEN  3  // 8 transmit descriptors
#define NRX   (1 << RLEN)
#define NTX   (1 << TLEN)
#define BUFSZ 1544

struct desc { volatile uint32_t addr, flags, misc, user; };
struct initblk {
    uint32_t mode;
    uint8_t  padr[6];
    uint16_t res;
    uint8_t  ladr[8];
    uint32_t rdra, tdra;
} __attribute__((packed));

static struct {
    uint16_t io;
    struct dma_buf init, rxd, txd, rxb, txb;
    struct desc *rx, *tx;
    int rx_cur, tx_cur;
    volatile int busy;
    struct netif nif;
} pc;

static uint32_t csr_r(int n)             { outl((uint16_t)(pc.io + P_RAP), (uint32_t)n); return inl((uint16_t)(pc.io + P_RDP)); }
static void     csr_w(int n, uint32_t v) { outl((uint16_t)(pc.io + P_RAP), (uint32_t)n); outl((uint16_t)(pc.io + P_RDP), v); }
static uint32_t bcr_r(int n)             { outl((uint16_t)(pc.io + P_RAP), (uint32_t)n); return inl((uint16_t)(pc.io + P_BDP)); }
static void     bcr_w(int n, uint32_t v) { outl((uint16_t)(pc.io + P_RAP), (uint32_t)n); outl((uint16_t)(pc.io + P_BDP), v); }

static uint32_t bcnt(uint32_t n) { return (uint32_t)(-(int32_t)n) & 0x0FFF; }

static void rx_give(int i) {
    pc.rx[i].misc = 0;
    __asm__ volatile("" ::: "memory");
    pc.rx[i].flags = D_OWN | 0xF000u | bcnt(BUFSZ);
}

static void rx_drain(void) {
    if (pc.busy) return;
    pc.busy = 1;
    for (int n = 0; n < NRX && !(pc.rx[pc.rx_cur].flags & D_OWN); n++) {
        int i = pc.rx_cur;
        uint32_t f = pc.rx[i].flags;
        uint32_t len = pc.rx[i].misc & 0x0FFF;
        if (!(f & D_ERR) && (f & D_STP) && (f & D_ENP) && len > 4)
            netif_rx(&pc.nif, (uint8_t *)pc.rxb.virt + (uint64_t)i * BUFSZ, (uint16_t)(len - 4));
        else
            pc.nif.rx_dropped++;
        rx_give(i);
        pc.rx_cur = (i + 1) % NRX;
    }
    pc.busy = 0;
}

static int pc_send(struct netif *nif, const void *frame, uint16_t len) {
    (void)nif;
    if (len > BUFSZ) return -1;
    int i = pc.tx_cur;
    for (int g = 0; g < 1000000 && (pc.tx[i].flags & D_OWN); g++) io_wait();
    if (pc.tx[i].flags & D_OWN) return -1;
    uint8_t *b = (uint8_t *)pc.txb.virt + (uint64_t)i * BUFSZ;
    memcpy(b, frame, len);
    if (len < 60) { memset(b + len, 0, 60u - len); len = 60; }
    pc.tx[i].misc = 0;
    __asm__ volatile("" ::: "memory");
    pc.tx[i].flags = D_OWN | D_STP | D_ENP | 0xF000u | bcnt(len);
    csr_w(0, CSR0_TDMD | CSR0_IENA);
    pc.tx_cur = (i + 1) % NTX;
    return 0;
}

static void pc_poll(struct netif *nif) { (void)nif; rx_drain(); }

static void pc_isr(struct registers *r) {
    (void)r;
    uint32_t c0 = csr_r(0);
    if (!(c0 & 0x0080)) return;
    csr_w(0, (c0 & 0xFF00u) | CSR0_IENA);  // ack what fired, keep interrupts on
    if (c0 & CSR0_RINT) rx_drain();
}

static int pc_probe(struct device *d) {
    struct pci_dev *pd = &d->pci;
    if (pc.io) return -1;
    struct pci_bar bar;
    if (pci_bar(pd, 0, &bar) != 0 || bar.is_mmio) { kprintf("[pcnet] no I/O BAR\n"); return -1; }
    pc.io = bar.port;
    pci_write16(pd, 0x04, (uint16_t)(pci_read16(pd, 0x04) | 0x1));
    pci_enable_bus_master(pd);

    (void)inl((uint16_t)(pc.io + P_RESET));
    (void)inw((uint16_t)(pc.io + 0x14));
    for (int i = 0; i < 1000; i++) io_wait();
    outl((uint16_t)(pc.io + P_RDP), 0);  // a 32-bit write flips the chip into DWIO mode

    for (int i = 0; i < 6; i++) pc.nif.mac[i] = inb((uint16_t)(pc.io + P_APROM + i));
    bcr_w(20, (bcr_r(20) & ~0xFFu) | 2u);  // SWSTYLE 2: 32-bit descriptors
    bcr_w(2, bcr_r(2) | 0x2);              // auto-select media

    if (dma_alloc(sizeof(struct initblk), &pc.init) || dma_alloc(NRX * sizeof(struct desc), &pc.rxd) ||
        dma_alloc(NTX * sizeof(struct desc), &pc.txd) || dma_alloc(NRX * BUFSZ, &pc.rxb) ||
        dma_alloc(NTX * BUFSZ, &pc.txb)) return -1;
    if ((pc.init.phys | pc.rxd.phys | pc.txd.phys | pc.rxb.phys | pc.txb.phys) >> 32) {
        kprintf("[pcnet] DMA above 4 GB\n");
        return -1;
    }
    pc.rx = pc.rxd.virt; pc.tx = pc.txd.virt;
    for (int i = 0; i < NRX; i++) { pc.rx[i].addr = (uint32_t)(pc.rxb.phys + (uint64_t)i * BUFSZ); rx_give(i); }
    for (int i = 0; i < NTX; i++) { pc.tx[i].addr = (uint32_t)(pc.txb.phys + (uint64_t)i * BUFSZ); pc.tx[i].flags = 0; }

    struct initblk *ib = pc.init.virt;
    ib->mode = ((uint32_t)RLEN << 20) | ((uint32_t)TLEN << 28);
    memcpy(ib->padr, pc.nif.mac, 6);
    memset(ib->ladr, 0xFF, 8);
    ib->rdra = (uint32_t)pc.rxd.phys;
    ib->tdra = (uint32_t)pc.txd.phys;

    csr_w(1, (uint32_t)pc.init.phys & 0xFFFF);
    csr_w(2, (uint32_t)pc.init.phys >> 16);
    csr_w(3, 0);                                   // all interrupts unmasked
    csr_w(4, csr_r(4) | (1u << 11) | (1u << 10));  // auto-pad short frames, strip pad on receive
    csr_w(0, CSR0_INIT);
    for (int g = 0; g < 1000000 && !(csr_r(0) & CSR0_IDON); g++) io_wait();
    if (!(csr_r(0) & CSR0_IDON)) { kprintf("[pcnet] init block never acknowledged\n"); return -1; }
    csr_w(0, CSR0_IDON | CSR0_STRT);

    pc.nif.send = pc_send;
    pc.nif.poll = pc_poll;
    pc.nif.drv  = &pc;
    pc.nif.link_up = 1;
    netif_name_next(pc.nif.name);

    uint8_t line = pci_interrupt_line(pd);
    if (line && line < 16) {
        irq_install_pci(line, pc_isr);
        csr_w(0, CSR0_IENA);
    }
    kprintf("[pcnet] %04x:%04x io 0x%x IRQ%u -> %s\n", pd->vendor, pd->device, pc.io, line, pc.nif.name);
    netif_register(&pc.nif);
    return 0;
}

static const struct dev_id pcnet_ids[] = { PCIMATCH_PCNET };
static const struct driver pcnet_driver = { "pcnet", BUS_PCI, pcnet_ids, PCIMATCH_PCNET_N, pc_probe };
DRIVER_REGISTER(pcnet_driver);
