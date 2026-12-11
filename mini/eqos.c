#include <stdint.h>
#include "mini.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// The Orange Pi 4 Pro's Ethernet: a DesignWare EQoS 5.20 (Allwinner calls it GMAC210)
// with a Motorcomm YT8531 behind it, same PHY as the Zero3's. Polled, like the EMAC.

#define GMAC   0x04500000u
#define GLUE   0x04508000u
#define CCU    0x02002000u
#define MBUS_KEY 0x00040302u   // the key 0x5E4 wants with every write, or it ignores it

#define MAC_CFG       0x000
#define MAC_PFR       0x008
#define MAC_RXQ_CTRL0 0x0A0
#define MAC_RXQ_CTRL1 0x0A4
#define MAC_1US_TIC   0x0DC
#define MAC_VERSION   0x110
#define MAC_HW_F1     0x120
#define MAC_MDIO_ADDR 0x200
#define MAC_MDIO_DATA 0x204
#define MAC_ADDR0_HI  0x300
#define MAC_ADDR0_LO  0x304
#define MTL_TXQ0_OP   0xD00
#define MTL_TXQ0_QW   0xD18
#define MTL_RXQ0_OP   0xD30
#define DMA_MODE      0x1000
#define DMA_SYSBUS    0x1004
#define DMA_CH_CTRL   0x1100
#define DMA_CH_TXC    0x1104
#define DMA_CH_RXC    0x1108
#define DMA_CH_TXD_HI 0x1110
#define DMA_CH_TXD_LO 0x1114
#define DMA_CH_RXD_HI 0x1118
#define DMA_CH_RXD_LO 0x111C
#define DMA_CH_TXTAIL 0x1120
#define DMA_CH_RXTAIL 0x1128
#define DMA_CH_TXLEN  0x112C
#define DMA_CH_RXLEN  0x1130
#define DMA_CH_STATUS 0x1160

#define CFG_RE   (1u << 0)
#define CFG_TE   (1u << 1)
#define CFG_DM   (1u << 13)
#define CFG_FES  (1u << 14)
#define CFG_PS   (1u << 15)
#define CFG_JE   (1u << 16)
#define CFG_JD   (1u << 17)
#define CFG_WD   (1u << 19)
#define CFG_ACS  (1u << 20)
#define CFG_CST  (1u << 21)
#define CFG_GPSLCE (1u << 23)

#define D3_OWN   (1u << 31)
#define D3_IOC   (1u << 30)
#define D3_FD    (1u << 29)
#define D3_LD    (1u << 28)
#define D3_BUF1V (1u << 24)
#define D3_ES    (1u << 15)

#define NRX   256                // a big TCP window lands in bursts
#define NTX   64
#define BUFSZ 2048
#define MDC_CR 5u

typedef struct { volatile uint32_t d0, d1, d2, d3; } desc_t;

static netif_t eth0;
static desc_t *rx, *tx;
static uint8_t *rxb, *txb;
static int rx_i, tx_i, phy = -1, present, link, speed, duplex, swr_ok;
static uint64_t next_phy_poll, link_at;
static uint32_t phy_id, rx_errs, tqs;

// Who adds the RGMII clock delays, and where the transmit clock comes from (etcs: 1 outside,
// 2 inside). Allwinner's DT says outside, from the PHY's CLK_OUT at 125 MHz, but that never
// gets here (the GMAC stays in reset), and Armbian's port, gigabit on this very board, runs on
// the inside clock with the PHY's CLK_OUT off and no PHY delays. phy_tx 255 leaves the PHY's
// delays as it strapped them.
#define CLK_25  0   // the PHY's CLK_OUT as it boots
#define CLK_125 1   // as Orange Pi's Linux sets it
#define CLK_OFF 2   // as mainline leaves it
typedef struct { uint8_t mac_tx, mac_rx, phy_tx, phy_rx, phy_rxc, etcs, clk; } delays_t;
static delays_t dl = { 12, 10, 0, 0, 0, 2, CLK_OFF };

// With no peer on the LAN to ask (see the sweep further down) it falls back to walking these
// until a DHCP offer comes back
static const delays_t tries[] = {
    { 12, 10, 0, 0, 0, 2, CLK_OFF },
    { 3, 10, 0, 0, 0, 2, CLK_OFF },
    { 12, 10, 255, 0, 0, 2, CLK_25 },
    { 12, 10, 0, 0, 0, 1, CLK_25 },
};
#define NTRIES ((int)(sizeof tries / sizeof tries[0]))
static int try_i = -1, seen_link;
static uint32_t try_tx0, try_rx0;
static uint64_t try_at;

static inline uint32_t gr(uint32_t r) { return r32(GMAC + r); }
static inline void gw(uint32_t r, uint32_t v) { w32(GMAC + r, v); }

static int mdio_wait(void) {
    for (int i = 0; i < 10000; i++) { if (!(gr(MAC_MDIO_ADDR) & 1)) return 0; delay_us(1); }
    return -1;
}
static int mdio_rd(int addr, int reg) {
    if (mdio_wait()) return -1;
    gw(MAC_MDIO_ADDR, ((uint32_t)addr << 21) | ((uint32_t)reg << 16) | (MDC_CR << 8) | (3u << 2) | 1u);
    if (mdio_wait()) return -1;
    return (int)(gr(MAC_MDIO_DATA) & 0xFFFF);
}
static int mdio_wr(int addr, int reg, uint16_t v) {
    if (mdio_wait()) return -1;
    gw(MAC_MDIO_DATA, v);
    gw(MAC_MDIO_ADDR, ((uint32_t)addr << 21) | ((uint32_t)reg << 16) | (MDC_CR << 8) | (1u << 2) | 1u);
    return mdio_wait();
}
static int ext_rd(int reg) { mdio_wr(phy, 0x1E, (uint16_t)reg); return mdio_rd(phy, 0x1F); }
static void ext_wr(int reg, uint16_t v) { mdio_wr(phy, 0x1E, (uint16_t)reg); mdio_wr(phy, 0x1F, v); }
static void ext_mod(int reg, uint16_t mask, uint16_t set) {
    int v = ext_rd(reg);
    if (v < 0) return;
    mdio_wr(phy, 0x1F, (uint16_t)((v & ~mask) | set));
}

static int a012_boot = -1, a001_boot = -1, a003_boot = -1;
static void phy_delays(void) {
    if (a001_boot < 0) { a001_boot = ext_rd(0xA001); a003_boot = ext_rd(0xA003); }
    if (dl.phy_tx == 255) {
        if (a001_boot >= 0) ext_wr(0xA001, (uint16_t)a001_boot);
        if (a003_boot >= 0) ext_wr(0xA003, (uint16_t)a003_boot);
    } else {
        ext_mod(0xA001, 0x0100, dl.phy_rxc ? 0x0100 : 0);
        ext_mod(0xA003, 0x3CFF, (uint16_t)((dl.phy_rx & 15u) << 10 | (dl.phy_tx & 15u) << 4 | (dl.phy_tx & 15u)));
    }
    if (a012_boot < 0) a012_boot = ext_rd(0xA012);
    if (dl.clk == CLK_125) {
        // Orange Pi's Linux, for this very PHY ID: SyncE on at 125 MHz, auto sleep off, and
        // 0x0C bits 2:1 = 11, "125M from pll"
        ext_wr(0xA012, 0xD0);
        ext_mod(0x27, 0x8000, 0);
        ext_mod(0x0C, 0x1006, 0x0006);
        delay_ms(100);
    } else if (a012_boot >= 0)   // bit 6 is the SyncE output itself
        ext_wr(0xA012, (uint16_t)(dl.clk == CLK_OFF ? a012_boot & ~0x40 : a012_boot));
    // and its LEDs on the jack
    ext_wr(0xA00D, 0x2600); ext_wr(0xA00E, 0x2070); ext_wr(0xA00F, 0x000A);
}

static void phy_setup(void) {
    mdio_wr(phy, 0, 0x8000);
    for (int i = 0; i < 100 && (mdio_rd(phy, 0) & 0x8000); i++) delay_ms(1);
    phy_delays();
    ext_mod(0xA010, 0xE030, (3u << 13) | (3u << 4));
    mdio_wr(phy, 4, 0x01E1);
    mdio_wr(phy, 9, 0x0300);
    mdio_wr(phy, 0, 0x1200);
}

// The glue is latched when the stmmaceth reset lets go, so it's written in between.
static void clocks_and_glue(void) {
    clr32(CCU + 0x141C, (1u << 16) | (1u << 17));
    set32(CCU + 0x141C, 1u << 0);
    a733_gate_on(0x5E4, MBUS_KEY, 1u << 11);   // the GMAC's way to RAM: a plain set32 never stuck
    w32(CCU + 0x1400, 1u << 31);
    w32(CCU + 0x1410, (1u << 31) | 5u);
    delay_us(10);
    set32(CCU + 0x141C, 1u << 16);
    delay_us(10);
    uint32_t t = dl.mac_tx & 31u;
    // 0x80 holds the glue's clock gates; Allwinner's driver never writes it, so neither does this
    w32(GLUE + 0x00, (t & 7u) << 10 | (t >> 3) << 16 | (dl.mac_rx & 31u) << 5 | (1u << 2) | (dl.etcs & 3u));
    set32(CCU + 0x141C, 1u << 17);
    delay_us(10);
}

static void rings_init(void) {
    for (int i = 0; i < NRX; i++) {
        rx[i].d0 = dma_addr(rxb + i * BUFSZ);
        rx[i].d1 = 0; rx[i].d2 = 0;
        rx[i].d3 = D3_OWN | D3_IOC | D3_BUF1V;
    }
    for (int i = 0; i < NTX; i++) { tx[i].d0 = tx[i].d1 = tx[i].d2 = tx[i].d3 = 0; }
    rx_i = tx_i = 0;
    dsb();
    gw(DMA_CH_TXD_HI, 0); gw(DMA_CH_TXD_LO, dma_addr(&tx[0])); gw(DMA_CH_TXLEN, NTX - 1);
    gw(DMA_CH_RXD_HI, 0); gw(DMA_CH_RXD_LO, dma_addr(&rx[0])); gw(DMA_CH_RXLEN, NRX - 1);
    gw(DMA_CH_TXTAIL, dma_addr(&tx[0]));
    gw(DMA_CH_RXTAIL, dma_addr(&rx[NRX - 1]));
}

static int quiet;
static int mac_start(void) {
    set32(GMAC + DMA_MODE, 1u);
    for (int i = 0; i < 20000 && (gr(DMA_MODE) & 1); i++) delay_us(10);
    swr_ok = !(gr(DMA_MODE) & 1);
    if (!swr_ok) {
        if (quiet) return -1;
        kprintf("[eth] the GMAC didn't come out of reset (no clock from the PHY?): glue %08x, PHY a012 %04x 27 %04x 0c %04x\n",
                r32(GLUE), ext_rd(0xA012), ext_rd(0x27), ext_rd(0x0C));
        return -1;
    }
    gw(MAC_1US_TIC, 200 - 1);

    uint32_t f1 = gr(MAC_HW_F1);
    uint32_t txf = 128u << ((f1 >> 6) & 0x1F), rxf = 128u << (f1 & 0x1F);
    tqs = txf / 256 - 1;
    uint32_t rqs = rxf / 256 - 1;
    gw(MTL_TXQ0_OP, (tqs << 16) | (2u << 2) | (1u << 1));
    gw(MTL_TXQ0_QW, 0x10);
    gw(MTL_RXQ0_OP, (rqs << 20) | (1u << 5));

    gw(MAC_RXQ_CTRL0, (gr(MAC_RXQ_CTRL0) & ~3u) | 2u);
    set32(GMAC + MAC_RXQ_CTRL1, 1u << 20);
    gw(MAC_PFR, 1u << 4);
    gw(MAC_CFG, (gr(MAC_CFG) & ~(CFG_GPSLCE | CFG_WD | CFG_JD | CFG_JE | CFG_RE | CFG_TE)) | CFG_CST | CFG_ACS);
    const uint8_t *m = eth0.mac;
    gw(MAC_ADDR0_HI, (uint32_t)m[4] | (uint32_t)m[5] << 8);
    gw(MAC_ADDR0_LO, (uint32_t)m[0] | (uint32_t)m[1] << 8 | (uint32_t)m[2] << 16 | (uint32_t)m[3] << 24);

    uint32_t pbl = tqs + 1 > 32 ? 32 : tqs + 1;
    gw(DMA_CH_CTRL, 1u << 16);
    gw(DMA_CH_TXC, (pbl << 16) | (1u << 4));
    gw(DMA_CH_RXC, (8u << 16) | ((uint32_t)BUFSZ << 1));
    gw(DMA_SYSBUS, (2u << 16) | (1u << 11) | (1u << 3) | (1u << 2) | (1u << 1));
    rings_init();
    set32(GMAC + DMA_CH_TXC, 1u);
    set32(GMAC + DMA_CH_RXC, 1u);
    return 0;
}

static void set_speed(void) {
    uint32_t v = gr(MAC_CFG) & ~(CFG_PS | CFG_FES | CFG_DM);
    if (duplex) v |= CFG_DM;
    if (speed == 100) v |= CFG_PS | CFG_FES;
    else if (speed == 10) v |= CFG_PS;
    gw(MAC_CFG, v | CFG_TE | CFG_RE);
}

static int eqos_tx(netif_t *nif, const void *frame, int len) {
    (void)nif;
    if (!link || len > BUFSZ) return -1;
    desc_t *d = &tx[tx_i];
    if (d->d3 & D3_OWN) return -1;
    memcpy(txb + tx_i * BUFSZ, frame, (size_t)len);
    d->d0 = dma_addr(txb + tx_i * BUFSZ);
    d->d1 = 0;
    d->d2 = (uint32_t)len;
    dsb();
    d->d3 = D3_OWN | D3_FD | D3_LD | (uint32_t)len;
    dsb();
    tx_i = (tx_i + 1) % NTX;
    gw(DMA_CH_TXTAIL, dma_addr(&tx[tx_i]));
    return 0;
}

static void describe(char *out, int cap) {
    static const char *const clk[] = { "MII", "outside", "inside", "?" };
    static const char *const out_[] = { "PHY 25 MHz out", "PHY 125 MHz out", "PHY clock out off" };
    if (dl.phy_tx == 255)
        snprintf(out, (size_t)cap, "tx clock %s (%s), delays mac %u/%u phy as strapped",
                 clk[dl.etcs & 3], out_[dl.clk % 3], dl.mac_tx, dl.mac_rx);
    else snprintf(out, (size_t)cap, "tx clock %s (%s), delays mac %u/%u phy %u/%u%s",
             clk[dl.etcs & 3], out_[dl.clk % 3],
             dl.mac_tx, dl.mac_rx, dl.phy_tx, dl.phy_rx, dl.phy_rxc ? "+rxc" : "");
}

#define MMC_TX_GB   0x718
#define MMC_TX_UFL  0x748
#define MMC_TX_GOOD 0x768
#define MMC_RX_GB   0x780
#define MMC_RX_CRC  0x794

static void bring_up(void) {
    link = 0; eth0.up = 0;
    clocks_and_glue();
    if (phy >= 0) phy_setup();
    mac_start();
}

static void rx_recycle(void) {
    desc_t *d = &rx[rx_i];
    d->d0 = dma_addr(rxb + rx_i * BUFSZ);
    d->d1 = 0; d->d2 = 0;
    dsb();
    d->d3 = D3_OWN | D3_IOC | D3_BUF1V;
    dsb();
    gw(DMA_CH_RXTAIL, dma_addr(&rx[rx_i]));
    rx_i = (rx_i + 1) % NRX;
}

// Whether frames get out, in a third of a second instead of a 12 s DHCP wait: ask a machine
// already heard on the LAN who has its address (an ARP probe, sender 0.0.0.0 as RFC 5227 does
// it, so nobody learns anything wrong) and see if it answers. Cheap enough to try them all.
static uint32_t peers[4];
static int npeers;

static void sniff(const uint8_t *f, int len) {
    if (len < 42 || f[12] != 0x08 || f[13] != 0x06 || !memcmp(f + 22, eth0.mac, 6) || npeers >= 4) return;
    uint32_t ip = (uint32_t)f[28] << 24 | (uint32_t)f[29] << 16 | (uint32_t)f[30] << 8 | f[31];
    if (!ip) return;
    for (int i = 0; i < npeers; i++) if (peers[i] == ip) return;
    peers[npeers++] = ip;
}

static void arp_probe(uint32_t ip) {
    uint8_t f[60];
    memset(f, 0, sizeof f);
    memset(f, 0xFF, 6);
    memcpy(f + 6, eth0.mac, 6);
    f[12] = 0x08; f[13] = 0x06;
    f[15] = 1; f[16] = 0x08; f[18] = 6; f[19] = 4; f[21] = 1;
    memcpy(f + 22, eth0.mac, 6);
    f[38] = (uint8_t)(ip >> 24); f[39] = (uint8_t)(ip >> 16); f[40] = (uint8_t)(ip >> 8); f[41] = (uint8_t)ip;
    eqos_tx(&eth0, f, (int)sizeof f);
}

// the answer comes back to our MAC alone, so one turning up means the probe got out
static int answered(void) {
    int got = 0;
    for (uint64_t t0 = now_ms(); now_ms() - t0 < 300 && !got; ) {
        uint32_t st = rx[rx_i].d3;
        if (st & D3_OWN) continue;
        const uint8_t *f = rxb + rx_i * BUFSZ;
        int len = (int)(st & 0x7FFF);
        if (!(st & D3_ES) && len >= 42) {
            sniff(f, len);
            if (f[12] == 0x08 && f[13] == 0x06 && f[21] == 2 && !memcmp(f + 32, eth0.mac, 6)) got = 1;
        }
        rx_recycle();
    }
    return got;
}

// How fast frames really leave: 16 full ones back to back, timed from the first one done to
// the last, in tenths of a Mbit/s. At 100 Mbit/s each takes 123 us with preamble and gap.
static int tx_rate(void) {
    static uint8_t f[1514];
    memset(f, 0xFF, 6);
    memcpy(f + 6, eth0.mac, 6);
    f[12] = 0x88; f[13] = 0xB5;   // the ethertype kept for experiments
    int first = tx_i, n = 0, done = 0;
    while (n < 16 && !eqos_tx(&eth0, f, (int)sizeof f)) n++;
    uint64_t t0 = now_us(), a = 0, b = 0;
    while (done < n && now_us() - t0 < 100000) {
        if (tx[(first + done) % NTX].d3 & D3_OWN) continue;
        b = now_us();
        if (!done) a = b;
        done++;
    }
    if (done < n) return -1;
    return b > a ? (int)((uint64_t)(done - 1) * 1538u * 8u * 10u / (b - a)) : 0;
}

// The settings it sweeps, in four runs
#define SW_A 32   // inside clock, PHY adds nothing: every MAC tx delay
#define SW_B 8    // inside, the PHY adding its most
#define SW_C 8    // inside, the PHY as strapped
#define SW_D 16   // outside, on the PHY's 25 MHz
#define SW_N (SW_A + SW_B + SW_C + SW_D)
static const int sw_from[] = { 0, SW_A, SW_A + SW_B, SW_A + SW_B + SW_C, SW_N };
static const char *const sw_name[] = {
    "inside clock, PHY adds nothing, mac tx 0-31",
    "inside clock, PHY tx delay 15, mac tx 0-28 by 4",
    "inside clock, PHY delays as strapped, mac tx 0-28 by 4",
    "outside clock (PHY 25 MHz), mac tx 0-30 by 2",
};
static int sw_i = -1, sw_twice, sw_rate[4];
static uint64_t sw_next;
static char sw_marks[SW_N + 1];

static int sweep_cfg(int i, delays_t *c) {
    *c = (delays_t){ 0, 10, 0, 0, 0, 2, CLK_OFF };
    if (i < SW_A) { c->mac_tx = (uint8_t)i; return 0; }
    if ((i -= SW_A) < SW_B) { c->mac_tx = (uint8_t)(4 * i); c->phy_tx = 15; return 1; }
    if ((i -= SW_B) < SW_C) { c->mac_tx = (uint8_t)(4 * i); c->phy_tx = 255; return 2; }
    i -= SW_C;
    c->mac_tx = (uint8_t)(2 * i); c->etcs = 1; c->clk = CLK_25;
    return 3;
}

// a new glue and a fresh MAC under a link that stays up
static void mac_redo(void) {
    clocks_and_glue();
    phy_delays();
    quiet = 1;
    if (!mac_start()) set_speed();
    quiet = 0;
}

static void sw_say(int g, int upto) {
    char m[SW_N + 1], r[40];
    int n = upto - sw_from[g];
    memcpy(m, sw_marks + sw_from[g], (size_t)n);
    m[n] = 0;
    if (sw_rate[g] == -2) snprintf(r, sizeof r, "the MAC stayed in reset");
    else if (sw_rate[g] == -1) snprintf(r, sizeof r, "frames never left");
    else snprintf(r, sizeof r, "frames leave at %d.%d Mbit/s", sw_rate[g] / 10, sw_rate[g] % 10);
    kprintf("[eth] %s, %s: %s\n", sw_name[g], r, m);
}

static void ip_str(char *b, int cap, uint32_t ip) {
    snprintf(b, (size_t)cap, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

// try_i -2 means waiting to sweep: it starts once someone's been heard, and with nobody
// heard in 25 s it falls back to the DHCP walk
static void sweep_step(void) {
    if (!link) return;
    if (sw_i < 0) {
        if (try_i != -2) return;
        if (!npeers) {
            if (now_ms() - link_at < 25000) return;
            kprintf("[eth] nobody to ask on the LAN in 25 s, so it walks the list against DHCP instead\n");
            try_i = 0; try_at = link_at = now_ms();
            return;
        }
        char b[80] = "", ip[16];
        for (int i = 0; i < npeers; i++) { ip_str(ip, sizeof ip, peers[i]); strcat(b, i ? ", " : ""); strcat(b, ip); }
        kprintf("[eth] trying %d settings at %d Mbit/s, asking %s (heard on the LAN) after each\n", SW_N, speed, b);
        sw_i = 0; sw_twice = 0;
    }
    if (now_ms() < sw_next) return;
    int g = sweep_cfg(sw_i, &dl);
    mac_redo();
    if (sw_i == sw_from[g]) sw_rate[g] = swr_ok ? tx_rate() : -2;
    int ok = 0;
    if (swr_ok) {
        for (int p = 0; p < npeers; p++) arp_probe(peers[p]);
        ok = answered();
    }
    if (ok && !sw_twice) { sw_twice = 1; sw_next = now_ms() + 50; return; }   // once more, to be sure
    sw_marks[sw_i] = !swr_ok ? 'x' : ok ? '+' : sw_twice ? '?' : '.';
    sw_twice = 0;
    sw_i++;
    if (ok || sw_i == sw_from[g + 1]) sw_say(g, sw_i);
    if (ok) {
        char how[96];
        describe(how, sizeof how);
        kprintf("[eth] answered twice with %s, keeping it\n", how);
        keep_put("eqos2", &dl, (int)sizeof dl);
        try_i = sw_i = -1;
        return;
    }
    if (sw_i >= SW_N) {
        kprintf("[eth] nobody answered with any of the %d; + answered, . didn't, x the MAC stayed in reset, ? answered only once\n", SW_N);
        dl = tries[0];
        mac_redo();
        try_i = sw_i = -1;
        return;
    }
    sw_next = now_ms() + 20;
}

int eqos_init(void) {
    if (g_plat != PLAT_A733) return -1;
    delays_t k;
    if (keep_get("eqos2", &k, (int)sizeof k) == (int)sizeof k) dl = k;
    else { dl = tries[0]; try_i = -2; }
    uint32_t glue0 = r32(GLUE), gate0 = r32(GLUE + 0x80), stat0 = r32(GLUE + 0x4C), mbus0 = r32(CCU + 0x5E4);
    // pulled up and driven hard (level 3, 40 mA), as Armbian's gigabit port has them
    for (int p = 0; p < 16; p++) { a733_pin_func(7, p, 5); a733_pin_pull(7, p, 1); a733_pin_drive(7, p, 3); }
    board_gpio_out(7, 16, 0);
    delay_ms(10);
    board_gpio_out(7, 16, 1);
    delay_ms(150);
    clocks_and_glue();

    for (int a = 1; a < 32 + 1 && phy < 0; a++) {
        int addr = a & 31;
        int id1 = mdio_rd(addr, 2), id2 = mdio_rd(addr, 3);
        if (id1 > 0 && id1 != 0xFFFF && id2 >= 0) { phy = addr; phy_id = (uint32_t)id1 << 16 | (uint32_t)id2; }
    }
    if (phy < 0) { kprintf("[eth] no PHY answers on MDIO (GMAC %08x)\n", gr(MAC_VERSION)); return -1; }
    present = 1;

    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 4; i++) { h ^= r32(0x03006200u + 4u * (uint32_t)i); h *= 16777619u; }
    uint8_t m[6] = { 0x02, 0xE0, (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h };
    memcpy(eth0.mac, m, 6);
    eth0.name = "eth0";
    eth0.tx = eqos_tx;

    rx = dma_alloc(NRX * sizeof(desc_t), 64);
    tx = dma_alloc(NTX * sizeof(desc_t), 64);
    rxb = dma_alloc(NRX * BUFSZ, 64);
    txb = dma_alloc(NTX * BUFSZ, 64);
    if (!rx || !tx || !rxb || !txb) { kprintf("[eth] no DMA memory\n"); present = 0; return -1; }

    net_register(&eth0);
    int kept = try_i == -1;
    bring_up();
    char how[96];
    describe(how, sizeof how);
    kprintf("[eth] GMAC0 (EQoS %02x), PHY %08x at MDIO %d (%s), %s%s\n",
            gr(MAC_VERSION) & 0xFF, phy_id, phy,
            (phy_id & 0xFFFFFFF0u) == 0x4F51E910u ? "Motorcomm YT8531" : "unknown PHY",
            how, kept ? " (kept)" : ", nothing kept so it'll sweep settings once the link is up");
    kprintf("[eth] the glue as U-Boot left it: cfg %08x gates %08x status %08x; RAM gate %08x, now %08x\n",
            glue0, gate0, stat0, mbus0, r32(CCU + 0x5E4));
    next_phy_poll = now_ms();
    return 0;
}

static void phy_poll(void) {
    if (now_ms() < next_phy_poll) return;
    next_phy_poll = now_ms() + 500;
    mdio_rd(phy, 1);
    int bmsr = mdio_rd(phy, 1);
    int up = bmsr >= 0 && (bmsr & 4);
    if (up && !link) {
        int st = mdio_rd(phy, 0x11);
        if (st < 0 || !(st & (1 << 11))) return;
        int sm = (st >> 14) & 3;
        speed = sm == 2 ? 1000 : sm == 1 ? 100 : 10;
        duplex = (st >> 13) & 1;
        if (!swr_ok && !mac_start()) kprintf("[eth] the GMAC came out of reset once the link was up\n");
        set_speed();
        link = 1;
        link_at = now_ms();
        try_tx0 = gr(MMC_TX_GB); try_rx0 = gr(MMC_RX_GB);
        eth0.up = 1;
        kprintf("[eth] link up: %d Mbit/s, %s duplex\n", speed, duplex ? "full" : "half");
        shell_toast("Ethernet connected", speed == 1000 ? "1 Gbit/s" : speed == 100 ? "100 Mbit/s" : "10 Mbit/s");
    } else if (!up && link) {
        link = 0;
        eth0.up = 0;
        eth0.ip = 0; eth0.gw = 0; eth0.mask = 0;
        kprintf("[eth] link down\n");
        shell_toast("Ethernet disconnected", "the cable is out");
    }
}

// kprintf stops at 512 characters, so a long report goes a line at a time
static void print_lines(char *b) {
    for (char *p = b; *p; ) {
        char *e = p;
        while (*e && *e != '\n') e++;
        char c = *e;
        *e = 0;
        kprintf("%s\n", p);
        p = c ? e + 1 : e;
    }
}

// 12 s into a link with no address: say what the MAC saw, then the next try
static void tune_step(void) {
    static char b[1536];
    static int dumped;
    if (try_i < 0) return;
    if (link) seen_link = 1;
    // a try that loses the link entirely gets 20 s to find it again
    int lost = !link && seen_link && now_ms() - try_at >= 20000;
    if (!link && !lost) return;
    char how[96];
    describe(how, sizeof how);
    if (link && eth0.ip) {
        kprintf("[eth] try %d got an address, keeping it: %s\n", try_i + 1, how);
        keep_put("eqos2", &dl, (int)sizeof dl);
        try_i = -1;
        return;
    }
    if (lost) kprintf("[eth] try %d of %d, %s: no link in 20 s\n", try_i + 1, NTRIES, how);
    else if (now_ms() - link_at < 12000) return;
    else kprintf("[eth] try %d of %d, %s: the MAC sent %u frames (%u good, %u underflows), got %u (%u bad CRC), no DHCP answer\n",
            try_i + 1, NTRIES, how, gr(MMC_TX_GB) - try_tx0, gr(MMC_TX_GOOD), gr(MMC_TX_UFL),
            gr(MMC_RX_GB) - try_rx0, gr(MMC_RX_CRC));
    if (!dumped) { dumped = 1; eqos_debug(b, (int)sizeof b); print_lines(b); }
    if (++try_i >= NTRIES) {
        eqos_debug(b, (int)sizeof b);
        kprintf("[eth] none of the %d tries got an answer, back to the first:\n", NTRIES);
        print_lines(b);
        try_i = -1;
        dl = tries[0];
    } else dl = tries[try_i];
    bring_up();
    try_at = next_phy_poll = now_ms();
}

void eqos_poll(void) {
    static int in;
    if (!present || in) return;
    in = 1;
    phy_poll();
    sweep_step();
    tune_step();
    // DMA memory isn't cached: one bulk copy out beats the stack reading it a byte at a time
    static uint8_t frame[BUFSZ] __attribute__((aligned(64)));
    int n = 0, last = -1;
    while (n < NRX) {
        desc_t *d = &rx[rx_i];
        uint32_t st = d->d3;
        if (st & D3_OWN) break;
        int len = (int)(st & 0x7FFF);
        if ((st & D3_ES) || (st & (D3_FD | D3_LD)) != (D3_FD | D3_LD)) rx_errs++;
        else if (len >= 14 && len <= BUFSZ) {
            memcpy(frame, rxb + rx_i * BUFSZ, (size_t)len);
            sniff(frame, len);
            net_rx(&eth0, frame, len);
        }
        d->d0 = dma_addr(rxb + rx_i * BUFSZ);
        d->d1 = 0; d->d2 = 0;
        dsb();
        d->d3 = D3_OWN | D3_IOC | D3_BUF1V;
        last = rx_i;
        rx_i = (rx_i + 1) % NRX;
        n++;
    }
    if (last >= 0) { dsb(); gw(DMA_CH_RXTAIL, dma_addr(&rx[last])); }
    uint32_t s = gr(DMA_CH_STATUS);
    if (s) gw(DMA_CH_STATUS, s);
    in = 0;
}

int eqos_link(void) { return link ? speed : 0; }

// For the heartbeat: no link at all is a cable (or PHY) story, not a DHCP one
void eqos_say(void) {
    if (!present || link) return;
    kprintf("[eth] still no link: bmcr %04x bmsr %04x lpa %04x spec %04x, GMAC reset %s, PHY a012 %04x\n",
            mdio_rd(phy, 0), mdio_rd(phy, 1), mdio_rd(phy, 5), mdio_rd(phy, 0x11), swr_ok ? "done" : "stuck", ext_rd(0xA012));
}
netif_t *eqos_netif(void) { return present ? &eth0 : 0; }

int eqos_debug(char *out, int cap) {
    if (!present) return snprintf(out, (size_t)cap, "eth: no PHY (GMAC %08x, glue %08x)\n", gr(MAC_VERSION), r32(GLUE));
    int n = snprintf(out, (size_t)cap, "eth: phy %08x @%d bmcr %04x bmsr %04x anar %04x anlpar %04x gctl %04x gsts %04x spec %04x\n",
                     phy_id, phy, mdio_rd(phy, 0), mdio_rd(phy, 1), mdio_rd(phy, 4), mdio_rd(phy, 5),
                     mdio_rd(phy, 9), mdio_rd(phy, 10), mdio_rd(phy, 0x11));
    char how[96];
    describe(how, sizeof how);
    n += snprintf(out + n, (size_t)(cap - n), "     ext a001 %04x a003 %04x a010 %04x a012 %04x  glue %08x gates %08x status %08x  %s\n",
                  ext_rd(0xA001), ext_rd(0xA003), ext_rd(0xA010), ext_rd(0xA012), r32(GLUE), r32(GLUE + 0x80),
                  r32(GLUE + 0x4C), how);
    n += snprintf(out + n, (size_t)(cap - n), "     mac cfg %08x pfr %08x ver %08x  dma mode %08x status %08x swr %d  mtl tx %08x rx %08x\n",
                  gr(MAC_CFG), gr(MAC_PFR), gr(MAC_VERSION), gr(DMA_MODE), gr(DMA_CH_STATUS), swr_ok,
                  gr(MTL_TXQ0_OP), gr(MTL_RXQ0_OP));
    n += snprintf(out + n, (size_t)(cap - n), "     ccu bgr %08x ptp %08x phyclk %08x  rx_i %d tx_i %d rx errs %u  rx %lu tx %lu drops %lu\n",
                  r32(CCU + 0x141C), r32(CCU + 0x1400), r32(CCU + 0x1410), rx_i, tx_i, rx_errs,
                  (unsigned long)eth0.rx_pkts, (unsigned long)eth0.tx_pkts, (unsigned long)eth0.tx_drops);
    n += snprintf(out + n, (size_t)(cap - n), "     mmc tx %u (%u good, %u underflow) rx %u (%u crc)  mac dbg %08x dma dbg %08x txq dbg %08x cur txd %08x (ring %08x)\n",
                  gr(MMC_TX_GB), gr(MMC_TX_GOOD), gr(MMC_TX_UFL), gr(MMC_RX_GB), gr(MMC_RX_CRC),
                  gr(0x114), gr(0x100C), gr(0xD08), gr(0x1144), dma_addr(&tx[0]));
    // where a received frame stops: the MAC's counts, the RX queue, then the DMA
    n += snprintf(out + n, (size_t)(cap - n), "     rx bcast %u mcast %u ucast %u fifo overflow %u  rxq dbg %08x  cur rxd %08x buf %08x (ring %08x)  dma rx ctl %08x  ram gate %08x\n",
                  gr(0x78C), gr(0x790), gr(0x7C4), gr(0x7D4), gr(0xD38), gr(0x114C), gr(0x115C), dma_addr(&rx[0]),
                  gr(DMA_CH_RXC), r32(CCU + 0x5E4));
    return n;
}

static int num_after(const char *q, const char *key, int *a, int *b) {
    const char *p = strstr(q, key);
    if (!p) return 0;
    p += strlen(key);
    int n = 0, x = 0, y = 0;
    while (*p >= '0' && *p <= '9') { x = x * 10 + (*p++ - '0'); n = 1; }
    if (*p == ',') { p++; while (*p >= '0' && *p <= '9') y = y * 10 + (*p++ - '0'); }
    *a = x; *b = y;
    return n;
}

// /eth?mac=TX,RX&phy=TX,RX&rxc=0|1&clk=ETCS,OUT (OUT 0 25 MHz, 1 125 MHz, 2 off): try other settings without a rebuild; they stick.
int eqos_tune(const char *q, char *out, int cap) {
    if (g_plat != PLAT_A733) return snprintf(out, (size_t)cap, "only on the A733\n");
    int a, b, changed = 0;
    if (num_after(q, "mac=", &a, &b) && a <= 31 && b <= 31) { dl.mac_tx = (uint8_t)a; dl.mac_rx = (uint8_t)b; changed = 1; }
    if (num_after(q, "phy=", &a, &b) && a <= 15 && b <= 15) { dl.phy_tx = (uint8_t)a; dl.phy_rx = (uint8_t)b; changed = 1; }
    if (num_after(q, "rxc=", &a, &b)) { dl.phy_rxc = a ? 1 : 0; changed = 1; }
    if (num_after(q, "clk=", &a, &b) && a <= 2 && b <= 2) { dl.etcs = (uint8_t)a; dl.clk = (uint8_t)b; changed = 1; }
    if (changed && present) {
        try_i = sw_i = -1;
        keep_put("eqos2", &dl, (int)sizeof dl);
        bring_up();
        next_phy_poll = now_ms();
    }
    return eqos_debug(out, cap);
}
