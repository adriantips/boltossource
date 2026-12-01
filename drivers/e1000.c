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
#include "pit.h"

// Intel PRO/1000 in three flavours: 8254x, e1000e (8257x, ICH/PCH I217-I219) and igb (82575+, I210, I350).
// All of them still speak the legacy descriptor format, which is all we ask of them.

enum { E1K, E1KE, IGB };

#define REG_CTRL     0x0000
#define REG_STATUS   0x0008
#define REG_EECD     0x0010
#define REG_EERD     0x0014
#define REG_CTRL_EXT 0x0018
#define REG_MDIC     0x0020
#define REG_ICR      0x00C0
#define REG_IMS      0x00D0
#define REG_IMC      0x00D8
#define REG_RCTL     0x0100
#define REG_TCTL     0x0400
#define REG_TIPG     0x0410
#define REG_RDBAL    0x2800
#define REG_RDBAH    0x2804
#define REG_RDLEN    0x2808
#define REG_SRRCTL   0x280C
#define REG_RDH      0x2810
#define REG_RDT      0x2818
#define REG_RXDCTL   0x2828
#define REG_TDBAL    0x3800
#define REG_TDBAH    0x3804
#define REG_TDLEN    0x3808
#define REG_TDH      0x3810
#define REG_TDT      0x3818
#define REG_TXDCTL   0x3828
#define REG_MTA      0x5200
#define REG_RAL0     0x5400
#define REG_RAH0     0x5404

#define CTRL_SLU     0x00000040
#define CTRL_ASDE    0x00000020
#define CTRL_RST     0x04000000
#define CTRL_EXT_DRV_LOAD (1u << 28)
#define QUEUE_ENABLE (1u << 25)

#define RCTL_EN     0x00000002
#define RCTL_MPE    0x00000010
#define RCTL_BAM    0x00008000
#define RCTL_SECRC  0x04000000

#define TCTL_EN     0x00000002
#define TCTL_PSP    0x00000008
#define TCTL_CT     (0x10 << 4)
#define TCTL_COLD   (0x40 << 12)

#define INT_LSC     0x04
#define INT_RXDMT0  0x10
#define INT_RXO     0x40
#define INT_RXT0    0x80

#define TXD_CMD_EOP  0x01
#define TXD_CMD_IFCS 0x02
#define TXD_CMD_RS   0x08
#define TXD_STA_DD   0x01
#define RXD_STA_DD   0x01

#define RX_DESCS  32
#define TX_DESCS  8
#define BUF_SIZE  2048
#define MAX_NICS  4

struct rx_desc { uint64_t addr; uint16_t length, checksum; uint8_t status, errors; uint16_t special; } __attribute__((packed));
struct tx_desc { uint64_t addr; uint16_t length; uint8_t cso, cmd, status, css; uint16_t special; } __attribute__((packed));

struct e1000 {
    int             kind;
    volatile void  *regs;
    struct dma_buf  rx_ring, tx_ring, rx_bufs, tx_bufs;
    struct rx_desc *rx;
    struct tx_desc *tx;
    uint8_t        *rxbuf, *txbuf;
    uint32_t        rx_cur, tx_cur;
    volatile int    busy;
    struct netif    nif;
};

static struct e1000 nics[MAX_NICS];
static int nnics;

static inline uint32_t er(struct e1000 *e, uint32_t r)             { return mmio_read32(e->regs, r); }
static inline void     ew(struct e1000 *e, uint32_t r, uint32_t v) { mmio_write32(e->regs, r, v); }

static uint32_t icr_reg(struct e1000 *e) { (void)e; return REG_ICR; }
static uint32_t ims_reg(struct e1000 *e) { (void)e; return REG_IMS; }
static uint32_t imc_reg(struct e1000 *e) { (void)e; return REG_IMC; }

static void spin_us(uint32_t us) { for (uint32_t i = 0; i < us; i++) io_wait(); }

static void read_mac(struct e1000 *e, uint8_t mac[6]) {
    uint32_t ral = er(e, REG_RAL0), rah = er(e, REG_RAH0);
    if (ral != 0 && ral != 0xFFFFFFFF) {
        for (int i = 0; i < 4; i++) mac[i] = (uint8_t)(ral >> (8 * i));
        mac[4] = (uint8_t)rah; mac[5] = (uint8_t)(rah >> 8);
        return;
    }
    // ICH/PCH keep the NVM in flash with no EERD; only the 8254x get here with RAL empty.
    for (int i = 0; i < 3; i++) {
        ew(e, REG_EERD, ((uint32_t)i << 8) | 1u);
        uint32_t d = 0;
        for (int g = 0; g < 100000; g++) { d = er(e, REG_EERD); if (d & 0x10) break; }
        mac[i * 2] = (uint8_t)(d >> 16); mac[i * 2 + 1] = (uint8_t)(d >> 24);
    }
}

// PHY 1, register 0: autoneg on, restart it, advertise everything the defaults allow.
static void phy_autoneg(struct e1000 *e) {
    ew(e, REG_MDIC, 0x1340u | (0u << 16) | (1u << 21) | (1u << 26));
    for (int g = 0; g < 100000 && !(er(e, REG_MDIC) & (1u << 28)); g++) io_wait();
}

static int rings_alloc(struct e1000 *e) {
    if (dma_alloc(RX_DESCS * sizeof(struct rx_desc), &e->rx_ring) ||
        dma_alloc(RX_DESCS * BUF_SIZE, &e->rx_bufs) ||
        dma_alloc(TX_DESCS * sizeof(struct tx_desc), &e->tx_ring) ||
        dma_alloc(TX_DESCS * BUF_SIZE, &e->tx_bufs)) return -1;
    e->rx = e->rx_ring.virt; e->rxbuf = e->rx_bufs.virt;
    e->tx = e->tx_ring.virt; e->txbuf = e->tx_bufs.virt;
    return 0;
}

// igb wants advanced one-buffer descriptors: address in, then DD at byte 8 and length at byte 12 out.
static void rx_arm(struct e1000 *e, int i) {
    volatile uint32_t *w = (volatile uint32_t *)&e->rx[i];
    uint64_t a = e->rx_bufs.phys + (uint64_t)i * BUF_SIZE;
    w[0] = (uint32_t)a; w[1] = (uint32_t)(a >> 32); w[2] = 0; w[3] = 0;
}

static void rx_init(struct e1000 *e) {
    for (int i = 0; i < RX_DESCS; i++) rx_arm(e, i);
    ew(e, REG_RDBAL, (uint32_t)e->rx_ring.phys);
    ew(e, REG_RDBAH, (uint32_t)(e->rx_ring.phys >> 32));
    ew(e, REG_RDLEN, RX_DESCS * sizeof(struct rx_desc));
    ew(e, REG_RDH, 0);
    e->rx_cur = 0;
    if (e->kind == IGB) {
        ew(e, REG_SRRCTL, 2u | (1u << 25) | (1u << 31));  // 2 KB, advanced one-buffer, drop when full
        ew(e, REG_RXDCTL, er(e, REG_RXDCTL) | QUEUE_ENABLE);
        for (int g = 0; g < 10000 && !(er(e, REG_RXDCTL) & QUEUE_ENABLE); g++) spin_us(1);
    }
    ew(e, REG_RDT, RX_DESCS - 1);
    ew(e, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_MPE | RCTL_SECRC);
}

static void tx_init(struct e1000 *e) {
    for (int i = 0; i < TX_DESCS; i++) {
        e->tx[i].addr = e->tx_bufs.phys + (uint64_t)i * BUF_SIZE;
        e->tx[i].status = TXD_STA_DD;
    }
    ew(e, REG_TDBAL, (uint32_t)e->tx_ring.phys);
    ew(e, REG_TDBAH, (uint32_t)(e->tx_ring.phys >> 32));
    ew(e, REG_TDLEN, TX_DESCS * sizeof(struct tx_desc));
    ew(e, REG_TDH, 0);
    ew(e, REG_TDT, 0);
    e->tx_cur = 0;
    if (e->kind == IGB) {
        ew(e, REG_TXDCTL, er(e, REG_TXDCTL) | QUEUE_ENABLE);
        for (int g = 0; g < 10000 && !(er(e, REG_TXDCTL) & QUEUE_ENABLE); g++) spin_us(1);
    }
    ew(e, REG_TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);
    ew(e, REG_TIPG, 0x0060200A);
}

static void rx_drain(struct e1000 *e) {
    if (e->busy) return;
    e->busy = 1;
    for (;;) {
        struct rx_desc *d = &e->rx[e->rx_cur];
        volatile uint32_t *w = (volatile uint32_t *)d;
        uint8_t *buf = e->rxbuf + (uint64_t)e->rx_cur * BUF_SIZE;
        if (e->kind == IGB) {
            uint32_t st = w[2];
            if (!(st & RXD_STA_DD)) break;
            if (!(st & 0xFFF00000u)) netif_rx(&e->nif, buf, (uint16_t)w[3]);
            else e->nif.rx_dropped++;
            rx_arm(e, (int)e->rx_cur);
        } else {
            if (!(d->status & RXD_STA_DD)) break;
            if (!d->errors) netif_rx(&e->nif, buf, d->length);
            else e->nif.rx_dropped++;
            d->status = 0;
        }
        uint32_t old = e->rx_cur;
        e->rx_cur = (e->rx_cur + 1) % RX_DESCS;
        ew(e, REG_RDT, old);
    }
    e->busy = 0;
}

static int e1000_send(struct netif *nif, const void *frame, uint16_t len) {
    struct e1000 *e = nif->drv;
    if (len > BUF_SIZE) return -1;
    uint32_t i = e->tx_cur;
    for (int g = 0; g < 1000000 && !(e->tx[i].status & TXD_STA_DD); g++) io_wait();
    if (!(e->tx[i].status & TXD_STA_DD)) return -1;
    memcpy(e->txbuf + (uint64_t)i * BUF_SIZE, frame, len);
    e->tx[i].length = len < 60 ? 60 : len;
    if (len < 60) memset(e->txbuf + (uint64_t)i * BUF_SIZE + len, 0, 60u - len);
    if (e->kind == IGB) {
        // Advanced data descriptor: DTYP 3, EOP|IFCS|RS|DEXT. DD lands in the same byte as legacy.
        volatile uint32_t *w = (volatile uint32_t *)&e->tx[i];
        uint32_t n = e->tx[i].length;
        w[3] = n << 14;
        w[2] = n | (3u << 20) | (1u << 24) | (1u << 25) | (1u << 27) | (1u << 29);
    } else {
        e->tx[i].cmd    = TXD_CMD_EOP | TXD_CMD_IFCS | TXD_CMD_RS;
        e->tx[i].status = 0;
    }
    e->tx_cur = (i + 1) % TX_DESCS;
    ew(e, REG_TDT, e->tx_cur);
    return 0;
}

static void e1000_poll(struct netif *nif) {
    struct e1000 *e = nif->drv;
    e->nif.link_up = (er(e, REG_STATUS) & 0x2) ? 1 : 0;
    rx_drain(e);
}

static void e1000_isr(struct registers *r) {
    (void)r;
    for (int i = 0; i < nnics; i++) {
        struct e1000 *e = &nics[i];
        uint32_t icr = er(e, icr_reg(e));
        if (!icr) continue;
        if (icr & INT_LSC) e->nif.link_up = (er(e, REG_STATUS) & 0x2) ? 1 : 0;
        if (icr & (INT_RXT0 | INT_RXDMT0 | INT_RXO)) rx_drain(e);
    }
}

static int probe(struct device *d, int kind) {
    struct pci_dev *pd = &d->pci;
    if (nnics >= MAX_NICS) return -1;
    struct pci_bar bar;
    if (pci_bar(pd, 0, &bar) != 0 || !bar.is_mmio || !pci_map_bar(&bar)) {
        kprintf("[e1000] %04x:%04x BAR0 map failed\n", pd->vendor, pd->device);
        return -1;
    }
    struct e1000 *e = &nics[nnics];
    memset(e, 0, sizeof *e);
    e->kind = kind;
    e->regs = bar.virt;
    pci_enable_bus_master(pd);

    ew(e, imc_reg(e), 0xFFFFFFFF); (void)er(e, icr_reg(e));
    ew(e, REG_RCTL, 0);
    ew(e, REG_TCTL, TCTL_PSP);
    spin_us(10000);
    ew(e, REG_CTRL, er(e, REG_CTRL) | CTRL_RST);
    spin_us(kind == E1K ? 1000 : 20000);
    for (int g = 0; g < 1000000 && (er(e, REG_CTRL) & CTRL_RST); g++) io_wait();
    if (kind != E1K) {
        // Let the NVM autoload finish, then tell the firmware a driver owns the port.
        for (int g = 0; g < 100000 && !(er(e, REG_EECD) & (1u << 9)); g++) io_wait();
        ew(e, REG_CTRL_EXT, er(e, REG_CTRL_EXT) | CTRL_EXT_DRV_LOAD);
    }
    ew(e, imc_reg(e), 0xFFFFFFFF); (void)er(e, icr_reg(e));

    ew(e, REG_CTRL, er(e, REG_CTRL) | CTRL_SLU | CTRL_ASDE);
    for (int i = 0; i < (kind == E1K ? 128 : 32); i++) ew(e, REG_MTA + i * 4, 0);

    read_mac(e, e->nif.mac);
    const uint8_t *m = e->nif.mac;
    ew(e, REG_RAL0, (uint32_t)m[0] | (uint32_t)m[1] << 8 | (uint32_t)m[2] << 16 | (uint32_t)m[3] << 24);
    ew(e, REG_RAH0, (uint32_t)m[4] | (uint32_t)m[5] << 8 | 0x80000000u);

    if (rings_alloc(e)) { kprintf("[e1000] out of DMA memory\n"); return -1; }
    rx_init(e);
    tx_init(e);

    // A reset drops the link; give autonegotiation a moment so DHCP isn't shouting into a dead wire.
    uint64_t t0 = pit_ticks();
    int kicked = 0;
    for (uint32_t spin = 0; !(er(e, REG_STATUS) & 0x2) && pit_ticks() - t0 < 3000 && spin < 300000000u; spin++) {
        if (!kicked && pit_ticks() - t0 > 300) { phy_autoneg(e); kicked = 1; }
        __asm__ volatile("pause");
    }
    e->nif.link_up = (er(e, REG_STATUS) & 0x2) ? 1 : 0;
    e->nif.send = e1000_send;
    e->nif.poll = e1000_poll;
    e->nif.drv  = e;
    nnics++;
    netif_name_next(e->nif.name);

    uint8_t line = pci_interrupt_line(pd);
    if (line && line < 16) {
        irq_install_pci(line, e1000_isr);
        ew(e, ims_reg(e), INT_RXT0 | INT_RXDMT0 | INT_RXO | INT_LSC);
        (void)er(e, icr_reg(e));
    }
    static const char *const kinds[] = { "e1000", "e1000e", "igb" };
    kprintf("[%s] %04x:%04x @ PCI %x:%x.%x BAR0=0x%lx IRQ%u -> %s\n", kinds[kind],
            pd->vendor, pd->device, pd->bus, pd->slot, pd->func, bar.phys, line, e->nif.name);
    netif_register(&e->nif);
    return 0;
}

static int probe_e1000(struct device *d)  { return probe(d, E1K); }
static int probe_e1000e(struct device *d) { return probe(d, E1KE); }
static int probe_igb(struct device *d)    { return probe(d, IGB); }

static const struct dev_id e1000_ids[]  = { PCIMATCH_E1000 };
static const struct dev_id e1000e_ids[] = { PCIMATCH_E1000E };
static const struct dev_id igb_ids[]    = { PCIMATCH_IGB };

static const struct driver e1000_driver  = { "e1000",  BUS_PCI, e1000_ids,  PCIMATCH_E1000_N,  probe_e1000 };
static const struct driver e1000e_driver = { "e1000e", BUS_PCI, e1000e_ids, PCIMATCH_E1000E_N, probe_e1000e };
static const struct driver igb_driver    = { "igb",    BUS_PCI, igb_ids,    PCIMATCH_IGB_N,    probe_igb };
DRIVER_REGISTER(e1000_driver);
DRIVER_REGISTER(e1000e_driver);
DRIVER_REGISTER(igb_driver);
