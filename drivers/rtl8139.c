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

// Realtek RTL8139 and its many clones: one ring buffer in, four fixed slots out.

#define R_IDR     0x00
#define R_MAR     0x08
#define R_TSD     0x10
#define R_TSAD    0x20
#define R_RBSTART 0x30
#define R_CR      0x37
#define R_CAPR    0x38
#define R_IMR     0x3C
#define R_ISR     0x3E
#define R_TCR     0x40
#define R_RCR     0x44
#define R_CFG1    0x52
#define R_MSR     0x58

#define CR_BUFE   0x01
#define CR_TE     0x04
#define CR_RE     0x08
#define CR_RST    0x10

#define TSD_OWN   (1u << 13)
#define TSD_TOK   (1u << 15)

#define RX_LEN    8192
#define RX_ALLOC  (RX_LEN + 16 + 1536)
#define TX_SLOT   1536

static struct {
    uint16_t io;
    struct dma_buf rx, tx;
    uint32_t rx_off;
    int tx_cur;
    volatile int busy;
    struct netif nif;
} rt;

static uint8_t  r8(int r)              { return inb((uint16_t)(rt.io + r)); }
static uint16_t r16(int r)             { return inw((uint16_t)(rt.io + r)); }
static uint32_t r32(int r)             { return inl((uint16_t)(rt.io + r)); }
static void     w8(int r, uint8_t v)   { outb((uint16_t)(rt.io + r), v); }
static void     w16(int r, uint16_t v) { outw((uint16_t)(rt.io + r), v); }
static void     w32(int r, uint32_t v) { outl((uint16_t)(rt.io + r), v); }

static void rx_drain(void) {
    if (rt.busy) return;
    rt.busy = 1;
    uint8_t *buf = rt.rx.virt;
    for (int guard = 0; guard < 64 && !(r8(R_CR) & CR_BUFE); guard++) {
        uint16_t status = (uint16_t)(buf[rt.rx_off] | buf[rt.rx_off + 1] << 8);
        uint16_t len    = (uint16_t)(buf[rt.rx_off + 2] | buf[rt.rx_off + 3] << 8);
        if (!(status & 1) || len < 64 || len > 1522) {
            // Lost sync with the ring. The datasheet's cure is a receiver restart.
            w8(R_CR, CR_TE);
            w8(R_CR, CR_TE | CR_RE);
            rt.rx_off = 0;
            w16(R_CAPR, (uint16_t)(0 - 16));
            break;
        }
        uint8_t frame[1522];
        uint32_t at = rt.rx_off + 4;
        for (uint32_t i = 0; i < len - 4u; i++) frame[i] = buf[(at + i) % RX_LEN];
        netif_rx(&rt.nif, frame, (uint16_t)(len - 4));
        rt.rx_off = (rt.rx_off + len + 4 + 3) & ~3u;
        rt.rx_off %= RX_LEN;
        w16(R_CAPR, (uint16_t)(rt.rx_off - 16));
    }
    rt.busy = 0;
}

static int rtl_send(struct netif *nif, const void *frame, uint16_t len) {
    (void)nif;
    if (len > TX_SLOT) return -1;
    int i = rt.tx_cur;
    for (int g = 0; g < 1000000 && !(r32(R_TSD + i * 4) & TSD_OWN); g++) io_wait();
    uint8_t *b = (uint8_t *)rt.tx.virt + i * TX_SLOT;
    memcpy(b, frame, len);
    if (len < 60) { memset(b + len, 0, 60u - len); len = 60; }
    w32(R_TSAD + i * 4, (uint32_t)(rt.tx.phys + (uint64_t)i * TX_SLOT));
    w32(R_TSD + i * 4, len);  // clearing OWN starts the send
    rt.tx_cur = (i + 1) & 3;
    return 0;
}

static void rtl_poll(struct netif *nif) {
    (void)nif;
    rt.nif.link_up = !(r8(R_MSR) & 0x04);
    rx_drain();
}

static void rtl_isr(struct registers *r) {
    (void)r;
    uint16_t isr = r16(R_ISR);
    if (!isr) return;
    w16(R_ISR, isr);
    if (isr & 0x01) rx_drain();
    if (isr & 0x20) rt.nif.link_up = !(r8(R_MSR) & 0x04);
}

static int rtl_probe(struct device *d) {
    struct pci_dev *pd = &d->pci;
    if (rt.io) return -1;
    struct pci_bar bar;
    if (pci_bar(pd, 0, &bar) != 0 || bar.is_mmio) { kprintf("[rtl8139] no I/O BAR\n"); return -1; }
    rt.io = bar.port;
    pci_write16(pd, 0x04, (uint16_t)(pci_read16(pd, 0x04) | 0x1));
    pci_enable_bus_master(pd);

    w8(R_CFG1, 0);
    w8(R_CR, CR_RST);
    for (int g = 0; g < 100000 && (r8(R_CR) & CR_RST); g++) io_wait();

    if (dma_alloc(RX_ALLOC, &rt.rx) || dma_alloc(4 * TX_SLOT, &rt.tx)) return -1;
    if ((rt.rx.phys | rt.tx.phys) >> 32) { kprintf("[rtl8139] DMA above 4 GB\n"); return -1; }
    for (int i = 0; i < 6; i++) rt.nif.mac[i] = r8(R_IDR + i);

    w32(R_RBSTART, (uint32_t)rt.rx.phys);
    w32(R_MAR, 0xFFFFFFFF); w32(R_MAR + 4, 0xFFFFFFFF);
    w8(R_CR, CR_TE | CR_RE);
    // Accept broadcast/multicast/ours, 8 KB ring, unlimited DMA burst, wrap off.
    w32(R_RCR, 0x0F | (7u << 8));
    w32(R_TCR, 6u << 8);
    w16(R_CAPR, (uint16_t)(0 - 16));
    rt.rx_off = 0;

    rt.nif.send = rtl_send;
    rt.nif.poll = rtl_poll;
    rt.nif.drv  = &rt;
    rt.nif.link_up = !(r8(R_MSR) & 0x04);
    netif_name_next(rt.nif.name);

    uint8_t line = pci_interrupt_line(pd);
    if (line && line < 16) {
        irq_install_pci(line, rtl_isr);
        w16(R_IMR, 0x0025);  // rx ok, rx error, link change
    }
    kprintf("[rtl8139] %04x:%04x io 0x%x IRQ%u -> %s\n", pd->vendor, pd->device, rt.io, line, rt.nif.name);
    netif_register(&rt.nif);
    return 0;
}

static const struct dev_id rtl8139_ids[] = { PCIMATCH_RTL8139 };
static const struct driver rtl8139_driver = { "rtl8139", BUS_PCI, rtl8139_ids, PCIMATCH_RTL8139_N, rtl_probe };
DRIVER_REGISTER(rtl8139_driver);
