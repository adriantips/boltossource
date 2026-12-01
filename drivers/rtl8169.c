#include <stdint.h>
#include "hw.h"
#include "io.h"
#include "mmio.h"
#include "dma.h"
#include "netif.h"
#include "driver.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"
#include "pcimatch.h"

// Realtek RTL8169 / RTL8111 / RTL8168 / RTL810x: the onboard NIC on half the PCs ever sold.
// Descriptor rings both ways, no PHY tweaking: we trust the firmware left the PHY sane.

#define R_IDR      0x00
#define R_MAR      0x08
#define R_TNPDS    0x20
#define R_CMD      0x37
#define R_TPPOLL   0x38
#define R_IMR      0x3C
#define R_ISR      0x3E
#define R_TCR      0x40
#define R_RCR      0x44
#define R_9346     0x50
#define R_PHYSTAT  0x6C
#define R_RMS      0xDA
#define R_CPCR     0xE0
#define R_RDSAR    0xE4
#define R_MTPS     0xEC

#define D_OWN  (1u << 31)
#define D_EOR  (1u << 30)
#define D_FS   (1u << 29)
#define D_LS   (1u << 28)
#define D_RES  (1u << 21)

#define NRX     64
#define NTX     16
#define BUFSZ   2048
#define MAX_NICS 2

struct desc { volatile uint32_t opts1, opts2; volatile uint64_t addr; };

struct rtl {
    uint16_t io;
    volatile void *mm;
    struct dma_buf rxd, txd, rxb, txb;
    struct desc *rx, *tx;
    int rx_cur, tx_cur;
    volatile int busy;
    struct netif nif;
};

static struct rtl nics[MAX_NICS];
static int nnics;

static uint8_t r8(struct rtl *t, int r) { return t->mm ? mmio_read8(t->mm, (uint32_t)r) : inb((uint16_t)(t->io + r)); }
static uint16_t r16(struct rtl *t, int r) { return t->mm ? mmio_read16(t->mm, (uint32_t)r) : inw((uint16_t)(t->io + r)); }
static void w8(struct rtl *t, int r, uint8_t v) { if (t->mm) mmio_write8(t->mm, (uint32_t)r, v); else outb((uint16_t)(t->io + r), v); }
static void w16(struct rtl *t, int r, uint16_t v) { if (t->mm) mmio_write16(t->mm, (uint32_t)r, v); else outw((uint16_t)(t->io + r), v); }
static void w32(struct rtl *t, int r, uint32_t v) { if (t->mm) mmio_write32(t->mm, (uint32_t)r, v); else outl((uint16_t)(t->io + r), v); }

static int link_up(struct rtl *t) { return (r8(t, R_PHYSTAT) & 0x02) != 0; }

static void rx_give(struct rtl *t, int i) {
    t->rx[i].addr = t->rxb.phys + (uint64_t)i * BUFSZ;
    t->rx[i].opts2 = 0;
    __asm__ volatile("" ::: "memory");
    t->rx[i].opts1 = D_OWN | (i == NRX - 1 ? D_EOR : 0) | BUFSZ;
}

static void rx_drain(struct rtl *t) {
    if (t->busy) return;
    t->busy = 1;
    for (int n = 0; n < NRX && !(t->rx[t->rx_cur].opts1 & D_OWN); n++) {
        int i = t->rx_cur;
        uint32_t st = t->rx[i].opts1;
        uint32_t len = st & 0x3FFF;
        if (!(st & D_RES) && (st & D_FS) && (st & D_LS) && len > 4 && len <= BUFSZ)
            netif_rx(&t->nif, (uint8_t *)t->rxb.virt + (uint64_t)i * BUFSZ, (uint16_t)(len - 4));
        else
            t->nif.rx_dropped++;
        rx_give(t, i);
        t->rx_cur = (i + 1) % NRX;
    }
    t->busy = 0;
}

static int rtl_send(struct netif *nif, const void *frame, uint16_t len) {
    struct rtl *t = nif->drv;
    if (len > BUFSZ) return -1;
    int i = t->tx_cur;
    for (int g = 0; g < 1000000 && (t->tx[i].opts1 & D_OWN); g++) io_wait();
    if (t->tx[i].opts1 & D_OWN) return -1;
    uint8_t *b = (uint8_t *)t->txb.virt + (uint64_t)i * BUFSZ;
    memcpy(b, frame, len);
    if (len < 60) { memset(b + len, 0, 60u - len); len = 60; }
    t->tx[i].addr = t->txb.phys + (uint64_t)i * BUFSZ;
    t->tx[i].opts2 = 0;
    __asm__ volatile("" ::: "memory");
    t->tx[i].opts1 = D_OWN | D_FS | D_LS | (i == NTX - 1 ? D_EOR : 0) | len;
    w8(t, R_TPPOLL, 0x40);
    t->tx_cur = (i + 1) % NTX;
    return 0;
}

static void rtl_poll(struct netif *nif) {
    struct rtl *t = nif->drv;
    t->nif.link_up = link_up(t);
    rx_drain(t);
}

static void rtl_isr(struct registers *r) {
    (void)r;
    for (int i = 0; i < nnics; i++) {
        struct rtl *t = &nics[i];
        uint16_t s = r16(t, R_ISR);
        if (!s || s == 0xFFFF) continue;
        w16(t, R_ISR, s);
        if (s & 0x20) t->nif.link_up = link_up(t);
        if (s & 0x53) rx_drain(t);
    }
}

static int rtl_probe(struct device *d) {
    struct pci_dev *pd = &d->pci;
    if (nnics >= MAX_NICS) return -1;
    struct rtl *t = &nics[nnics];
    memset(t, 0, sizeof *t);
    // Prefer the I/O window; PCIe-only parts without one get the memory BAR.
    for (int b = 0; b < 6 && !t->io && !t->mm; b++) {
        struct pci_bar bar;
        if (pci_bar(pd, b, &bar) != 0) continue;
        if (!bar.is_mmio && bar.port) t->io = bar.port;
    }
    for (int b = 0; b < 6 && !t->io && !t->mm; b++) {
        struct pci_bar bar;
        if (pci_bar(pd, b, &bar) == 0 && bar.is_mmio && bar.phys && pci_map_bar(&bar)) t->mm = bar.virt;
    }
    if (!t->io && !t->mm) { kprintf("[rtl8169] no usable BAR\n"); return -1; }
    pci_write16(pd, 0x04, (uint16_t)(pci_read16(pd, 0x04) | 0x3));
    pci_enable_bus_master(pd);

    w16(t, R_IMR, 0);
    w8(t, R_CMD, 0x10);
    for (int g = 0; g < 100000 && (r8(t, R_CMD) & 0x10); g++) io_wait();
    for (int i = 0; i < 6; i++) t->nif.mac[i] = r8(t, R_IDR + i);

    if (dma_alloc(NRX * sizeof(struct desc), &t->rxd) || dma_alloc(NTX * sizeof(struct desc), &t->txd) ||
        dma_alloc(NRX * BUFSZ, &t->rxb) || dma_alloc(NTX * BUFSZ, &t->txb)) return -1;
    t->rx = t->rxd.virt; t->tx = t->txd.virt;
    for (int i = 0; i < NRX; i++) rx_give(t, i);
    for (int i = 0; i < NTX; i++) t->tx[i].opts1 = i == NTX - 1 ? D_EOR : 0;

    w8(t, R_9346, 0xC0);
    w8(t, R_MTPS, 0x3B);
    w16(t, R_RMS, BUFSZ);
    w16(t, R_CPCR, (uint16_t)(r16(t, R_CPCR) | (1u << 3)));
    w32(t, R_TNPDS, (uint32_t)t->txd.phys);
    w32(t, R_TNPDS + 4, (uint32_t)(t->txd.phys >> 32));
    w32(t, R_RDSAR, (uint32_t)t->rxd.phys);
    w32(t, R_RDSAR + 4, (uint32_t)(t->rxd.phys >> 32));
    w8(t, R_CMD, 0x0C);
    w32(t, R_TCR, (3u << 24) | (7u << 8));
    w32(t, R_RCR, (7u << 13) | (7u << 8) | 0x0E);  // broadcast, multicast, ours
    w32(t, R_MAR, 0xFFFFFFFF); w32(t, R_MAR + 4, 0xFFFFFFFF);
    w8(t, R_9346, 0x00);

    t->nif.send = rtl_send;
    t->nif.poll = rtl_poll;
    t->nif.drv  = t;
    t->nif.link_up = link_up(t);
    nnics++;
    netif_name_next(t->nif.name);

    uint8_t line = pci_interrupt_line(pd);
    if (line && line < 16) {
        irq_install_pci(line, rtl_isr);
        w16(t, R_ISR, 0xFFFF);
        w16(t, R_IMR, 0x0073);  // rx ok/err, no descriptors, link change, fifo overflow
    }
    kprintf("[rtl8169] %04x:%04x %s 0x%x IRQ%u -> %s\n", pd->vendor, pd->device, t->io ? "io" : "mmio",
            t->io ? t->io : 0, line, t->nif.name);
    netif_register(&t->nif);
    return 0;
}

static const struct dev_id rtl8169_ids[] = { PCIMATCH_RTL8169 };
static const struct driver rtl8169_driver = { "rtl8169", BUS_PCI, rtl8169_ids, PCIMATCH_RTL8169_N, rtl_probe };
DRIVER_REGISTER(rtl8169_driver);
