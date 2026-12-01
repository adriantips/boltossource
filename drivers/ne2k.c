#include <stdint.h>
#include "hw.h"
#include "io.h"
#include "netif.h"
#include "driver.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"
#include "pcimatch.h"

// NE2000 on PCI (RTL8029 and friends). No bus mastering: every byte goes through a port.
// 16 KB of card RAM: pages 0x40-0x45 hold the frame going out, 0x46-0x7F the receive ring.

#define N_CR     0x00
#define N_PSTART 0x01
#define N_PSTOP  0x02
#define N_BNRY   0x03
#define N_TPSR   0x04
#define N_TBCR0  0x05
#define N_TBCR1  0x06
#define N_ISR    0x07
#define N_RSAR0  0x08
#define N_RSAR1  0x09
#define N_RBCR0  0x0A
#define N_RBCR1  0x0B
#define N_RCR    0x0C
#define N_TCR    0x0D
#define N_DCR    0x0E
#define N_IMR    0x0F
#define N_DATA   0x10
#define N_RESET  0x1F
#define P1_PAR   0x01
#define P1_CURR  0x07
#define P1_MAR   0x08

#define TX_PAGE  0x40
#define RX_START 0x46
#define RX_STOP  0x80

static struct {
    uint16_t io;
    volatile int busy;
    struct netif nif;
} ne;

static uint8_t rd(int r)            { return inb((uint16_t)(ne.io + r)); }
static void    wr(int r, uint8_t v) { outb((uint16_t)(ne.io + r), v); }

static void dma_setup(uint16_t addr, uint16_t len, uint8_t cmd) {
    wr(N_RBCR0, (uint8_t)len); wr(N_RBCR1, (uint8_t)(len >> 8));
    wr(N_RSAR0, (uint8_t)addr); wr(N_RSAR1, (uint8_t)(addr >> 8));
    wr(N_CR, cmd);
}

static void dma_done(void) {
    for (int g = 0; g < 100000 && !(rd(N_ISR) & 0x40); g++) io_wait();
    wr(N_ISR, 0x40);
}

static void card_read(uint16_t addr, uint8_t *buf, uint16_t len) {
    uint16_t n = (uint16_t)((len + 1) & ~1);
    dma_setup(addr, n, 0x0A);
    for (uint16_t i = 0; i < n; i += 2) {
        uint16_t w = inw((uint16_t)(ne.io + N_DATA));
        buf[i] = (uint8_t)w;
        if (i + 1 < len) buf[i + 1] = (uint8_t)(w >> 8);
    }
    dma_done();
}

static void card_write(uint16_t addr, const uint8_t *buf, uint16_t len) {
    uint16_t n = (uint16_t)((len + 1) & ~1);
    wr(N_ISR, 0x40);
    dma_setup(addr, n, 0x12);
    for (uint16_t i = 0; i < n; i += 2)
        outw((uint16_t)(ne.io + N_DATA), (uint16_t)(buf[i] | (i + 1 < len ? buf[i + 1] << 8 : 0)));
    dma_done();
}

static void rx_drain(void) {
    if (ne.busy) return;
    ne.busy = 1;
    for (int guard = 0; guard < 64; guard++) {
        wr(N_CR, 0x62);
        uint8_t curr = rd(P1_CURR);
        wr(N_CR, 0x22);
        uint8_t next = (uint8_t)(rd(N_BNRY) + 1);
        if (next >= RX_STOP) next = RX_START;
        if (next == curr) break;
        uint8_t hdr[4];
        card_read((uint16_t)(next << 8), hdr, 4);
        uint16_t len = (uint16_t)(hdr[2] | hdr[3] << 8);
        if (hdr[1] < RX_START || hdr[1] >= RX_STOP || len < 64 || len > 1522 + 4) {
            wr(N_BNRY, (uint8_t)(curr == RX_START ? RX_STOP - 1 : curr - 1));  // lost the thread: skip all
            break;
        }
        static uint8_t frame[1536];
        uint16_t flen = (uint16_t)(len - 4), at = (uint16_t)((next << 8) + 4);
        uint16_t room = (uint16_t)((RX_STOP << 8) - at);
        if (flen > room) {
            card_read(at, frame, room);
            card_read((uint16_t)(RX_START << 8), frame + room, (uint16_t)(flen - room));
        } else {
            card_read(at, frame, flen);
        }
        // Real cards keep the CRC, QEMU doesn't; IP trims by its own length either way.
        if (hdr[0] & 0x01) netif_rx(&ne.nif, frame, flen);
        else ne.nif.rx_dropped++;
        wr(N_BNRY, (uint8_t)(hdr[1] == RX_START ? RX_STOP - 1 : hdr[1] - 1));
    }
    ne.busy = 0;
}

static int ne_send(struct netif *nif, const void *frame, uint16_t len) {
    (void)nif;
    if (len > 1514) return -1;
    static uint8_t pad[60];
    if (len < 60) { memset(pad, 0, 60); memcpy(pad, frame, len); frame = pad; len = 60; }
    for (int g = 0; g < 100000 && (rd(N_CR) & 0x04); g++) io_wait();
    card_write((uint16_t)(TX_PAGE << 8), frame, len);
    wr(N_TPSR, TX_PAGE);
    wr(N_TBCR0, (uint8_t)len); wr(N_TBCR1, (uint8_t)(len >> 8));
    wr(N_CR, 0x26);
    return 0;
}

static void ne_poll(struct netif *nif) { (void)nif; rx_drain(); }

static void ne_isr(struct registers *r) {
    (void)r;
    uint8_t isr = rd(N_ISR);
    if (!isr) return;
    wr(N_ISR, (uint8_t)(isr & ~0x40));
    if (isr & 0x11) rx_drain();
}

static int ne_probe(struct device *d) {
    struct pci_dev *pd = &d->pci;
    if (ne.io) return -1;
    struct pci_bar bar;
    if (pci_bar(pd, 0, &bar) != 0 || bar.is_mmio) { kprintf("[ne2k] no I/O BAR\n"); return -1; }
    ne.io = bar.port;
    pci_write16(pd, 0x04, (uint16_t)(pci_read16(pd, 0x04) | 0x1));

    wr(N_RESET, rd(N_RESET));
    for (int g = 0; g < 100000 && !(rd(N_ISR) & 0x80); g++) io_wait();
    wr(N_ISR, 0xFF);

    wr(N_CR, 0x21);
    wr(N_DCR, 0x49);  // word transfers, normal mode, 8-byte FIFO threshold
    wr(N_RBCR0, 0); wr(N_RBCR1, 0);
    wr(N_RCR, 0x20);
    wr(N_TCR, 0x02);
    uint8_t prom[32];
    card_read(0, prom, 32);
    for (int i = 0; i < 6; i++) ne.nif.mac[i] = prom[i * 2];

    wr(N_PSTART, RX_START);
    wr(N_PSTOP, RX_STOP);
    wr(N_BNRY, RX_START);
    wr(N_CR, 0x61);
    for (int i = 0; i < 6; i++) wr(P1_PAR + i, ne.nif.mac[i]);
    for (int i = 0; i < 8; i++) wr(P1_MAR + i, 0xFF);
    wr(P1_CURR, RX_START + 1);
    wr(N_CR, 0x22);
    wr(N_ISR, 0xFF);
    wr(N_TCR, 0x00);
    wr(N_RCR, 0x0C);  // broadcast + multicast

    ne.nif.send = ne_send;
    ne.nif.poll = ne_poll;
    ne.nif.drv  = &ne;
    ne.nif.link_up = 1;
    netif_name_next(ne.nif.name);

    uint8_t line = pci_interrupt_line(pd);
    if (line && line < 16) {
        irq_install_pci(line, ne_isr);
        wr(N_IMR, 0x11);  // packet received, ring overflow
    }
    kprintf("[ne2k] %04x:%04x io 0x%x IRQ%u -> %s\n", pd->vendor, pd->device, ne.io, line, ne.nif.name);
    netif_register(&ne.nif);
    return 0;
}

static const struct dev_id ne2k_ids[] = { PCIMATCH_NE2K };
static const struct driver ne2k_driver = { "ne2k", BUS_PCI, ne2k_ids, PCIMATCH_NE2K_N, ne_probe };
DRIVER_REGISTER(ne2k_driver);
