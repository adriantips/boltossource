// USB Ethernet: CDC-ECM, RNDIS, Realtek RTL8152/8153 and ASIX AX88179.
// ECM and RNDIS are checked against QEMU's usb-net. The Realtek and ASIX paths follow the
// Linux drivers' register recipes and have never met a real chip.
#include <stdint.h>
#include "io.h"
#include <stddef.h>
#include "usb.h"
#include "netif.h"
#include "driver.h"
#include "devids.h"
#include "string.h"
#include "stdio.h"
#include "kprintf.h"
#include "timeout.h"
#include "usbmatch.h"

enum { P_ECM = 1, P_RNDIS, P_RTL, P_AX };
static const char *const proto_name[] = { "?", "CDC-ECM", "RNDIS", "RTL8152/8153", "AX88179" };

#define MAX_NET   4
#define TX_DEPTH  16
#define TX_BUF    2048

struct unet {
    struct netif nif;
    struct usbdev *dev;
    struct usb_pipe *rx, *tx, *irq;
    int      proto, ready, published, tx_reset;
    uint8_t  comm;
    uint16_t txmps;
    uint32_t rid;
    char     model[64];
};
static struct unet nets[MAX_NET];
static int nnet;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Bulk in and out from the data interface, plus the status interrupt from the comm one if it has it.
static int open_pipes(struct unet *n, const struct usb_iface *f, uint8_t data_if, uint8_t alt,
                      uint8_t rxdepth, uint32_t rxsz) {
    struct usb_ep eps[8], ie[4], want[3];
    int cnt = usb_find_eps(f, data_if, alt, eps, 8);
    struct usb_ep *bi = usb_pick_ep(eps, cnt, 2, 1), *bo = usb_pick_ep(eps, cnt, 2, 0);
    if (!bi || !bo) return -1;
    int k = 0;
    want[k] = *bi; want[k].depth = rxdepth;  want[k++].bufsz = rxsz;
    want[k] = *bo; want[k].depth = TX_DEPTH; want[k++].bufsz = TX_BUF;
    int ni = usb_find_eps(f, f->num, 0, ie, 4);
    struct usb_ep *ii = usb_pick_ep(ie, ni, 3, 1);
    if (ii) { want[k] = *ii; want[k].depth = 1; want[k++].bufsz = ii->mps ? ii->mps : 8; }
    if (usb_open(n->dev, want, k) != 0) return -1;
    n->rx = want[0].pipe; n->tx = want[1].pipe; n->irq = ii ? want[2].pipe : 0;
    n->txmps = bo->mps ? bo->mps : 64;
    return 0;
}

// The data interface a CDC comm interface points at, from its union descriptor.
static uint8_t cdc_data_iface(const struct usb_iface *f, uint8_t *imac) {
    uint8_t data = (uint8_t)(f->num + 1);
    const uint8_t *end = f->cfg + f->cfglen;
    for (const uint8_t *x = f->cfg + f->at + f->cfg[f->at]; x + 2 < end && x[0] && x[1] != 4; x += x[0]) {
        if (x[1] != 0x24) continue;
        if (x[2] == 0x06 && x[0] >= 5) data = x[4];
        if (x[2] == 0x0F && x[0] >= 4 && imac) *imac = x[3];
    }
    return data;
}

static void make_up_mac(struct unet *n) {
    uint8_t *m = n->nif.mac;
    m[0] = 0x02; m[1] = 0x42; m[2] = 0x4F;    // locally administered, "BO"
    m[3] = (uint8_t)usb_slot(n->dev); m[4] = (uint8_t)(n - nets); m[5] = 0x01;
}

// ---- CDC-ECM: plain Ethernet frames, one per transfer ----

static int ecm_start(struct unet *n, const struct usb_iface *f) {
    uint8_t imac = 0, data = cdc_data_iface(f, &imac), alt = 0xFF;
    for (uint8_t a = 0; a < 4 && alt == 0xFF; a++) {
        struct usb_ep e[4];
        if (usb_find_eps(f, data, a, e, 4) >= 2) alt = a;
    }
    if (alt == 0xFF || open_pipes(n, f, data, alt, 8, 2048) != 0) return -1;
    usb_set_interface(n->dev, data, 0);   // alt 0 switches the data path off; alt 1 is the working one
    if (alt && usb_set_interface(n->dev, data, alt) != 0) return -1;

    char s[16];
    int ok = imac && usb_string(n->dev, imac, s, sizeof s) >= 12;
    for (int i = 0; ok && i < 6; i++) {
        int hi = hexval(s[2 * i]), lo = hexval(s[2 * i + 1]);
        if (hi < 0 || lo < 0) ok = 0;
        else n->nif.mac[i] = (uint8_t)(hi << 4 | lo);
    }
    if (!ok) make_up_mac(n);
    // directed, broadcast and all multicast; devices that never heard of it may stall, which is fine
    usb_control(n->dev, 0x21, 0x43, 0x000E, f->num, 0, 0);
    usb_claim(n->dev, data, "usbnet");
    n->comm = f->num;
    n->nif.link_up = 1;
    return 0;
}

// QEMU's usb-net ends a frame at the first transfer shorter than 64 bytes, so a frame goes out as
// its whole packets, then the short (maybe empty) tail. On the wire that's what any frame looks like.
static int ecm_send(struct unet *n, const uint8_t *frame, uint16_t len) {
    uint32_t tail = len % n->txmps, body = len - tail;
    if (body && usb_submit(n->tx, frame, body) != 0) return -1;
    return usb_submit(n->tx, frame + body, tail);
}

static void ecm_rx(struct unet *n, uint8_t *b, int len) {
    if (len >= 14) netif_rx(&n->nif, b, (uint16_t)len);
}

// ---- RNDIS: a control channel of encapsulated messages, and a 44-byte header on every frame ----

#define RNDIS_PACKET   0x00000001u
#define RNDIS_INIT     0x00000002u
#define RNDIS_QUERY    0x00000004u
#define RNDIS_SET      0x00000005u
#define OID_MAC        0x01010101u
#define OID_FILTER     0x0001010Eu

static int rndis_cmd(struct unet *n, uint8_t *msg, uint32_t len, uint8_t *resp, int cap) {
    uint32_t type = le32(msg) | 0x80000000u, rid = le32(msg + 8);
    if (usb_control(n->dev, 0x21, 0x00, 0, n->comm, msg, (uint16_t)len) < 0) return -1;
    // the device says "answer ready" on the interrupt pipe; just asking works as well
    for (int tries = 0; tries < 100; tries++) {
        int got = usb_control(n->dev, 0xA1, 0x01, 0, n->comm, resp, (uint16_t)cap);
        if (got >= 16 && le32(resp) == type && le32(resp + 8) == rid)
            return le32(resp + 12) == 0 ? got : -1;
        delay_us(2000);
    }
    return -1;
}

static int rndis_start(struct unet *n, const struct usb_iface *f) {
    uint8_t data = cdc_data_iface(f, 0);
    n->comm = f->num;
    if (open_pipes(n, f, data, 0, 4, 16384) != 0) return -1;

    uint8_t m[80], r[256];
    memset(m, 0, sizeof m);
    put32(m, RNDIS_INIT); put32(m + 4, 24); put32(m + 8, ++n->rid);
    put32(m + 12, 1); put32(m + 16, 0); put32(m + 20, 0x4000);
    if (rndis_cmd(n, m, 24, r, sizeof r) < 0) {
        kprintf("[usbnet] slot %u: RNDIS init went unanswered\n", usb_slot(n->dev));
        return -1;
    }

    // a query carries a zeroed 48-byte buffer, as Linux sends; some devices insist on one
    memset(m, 0, sizeof m);
    put32(m, RNDIS_QUERY); put32(m + 4, 28 + 48); put32(m + 8, ++n->rid);
    put32(m + 12, OID_MAC); put32(m + 16, 48); put32(m + 20, 20);
    int got = rndis_cmd(n, m, 28 + 48, r, sizeof r);
    uint32_t ilen = got > 24 ? le32(r + 16) : 0, ioff = got > 24 ? le32(r + 20) : 0;
    if (ilen >= 6 && 8 + ioff + 6 <= (uint32_t)got) memcpy(n->nif.mac, r + 8 + ioff, 6);
    else make_up_mac(n);

    memset(m, 0, sizeof m);
    put32(m, RNDIS_SET); put32(m + 4, 32); put32(m + 8, ++n->rid);
    put32(m + 12, OID_FILTER); put32(m + 16, 4); put32(m + 20, 20);
    put32(m + 28, 0x0000000Du);   // directed, all multicast, broadcast
    if (rndis_cmd(n, m, 32, r, sizeof r) < 0) {
        kprintf("[usbnet] slot %u: RNDIS refused the packet filter\n", usb_slot(n->dev));
        return -1;
    }
    usb_claim(n->dev, data, "usbnet");
    n->nif.link_up = 1;
    return 0;
}

static int rndis_send(struct unet *n, const uint8_t *frame, uint16_t len) {
    uint8_t *b = usb_txbuf(n->tx);
    if (!b) return -1;
    uint32_t total = 44 + len;
    memset(b, 0, 44);
    put32(b, RNDIS_PACKET); put32(b + 4, total);
    put32(b + 8, 36); put32(b + 12, len);
    memcpy(b + 44, frame, len);
    if (usb_submit(n->tx, 0, total) != 0) return -1;
    // a whole number of packets needs a zero-length one to end it; a pad byte would be read as
    // the start of the next message
    return total % n->txmps ? 0 : usb_submit(n->tx, 0, 0);
}

static void rndis_rx(struct unet *n, uint8_t *b, int len) {
    int off = 0;
    while (off + 44 <= len) {
        uint32_t type = le32(b + off), mlen = le32(b + off + 4);
        if (type != RNDIS_PACKET || mlen < 44 || off + (int)mlen > len) break;
        uint32_t doff = le32(b + off + 8), dlen = le32(b + off + 12);
        if (dlen >= 14 && 8 + doff + dlen <= mlen)
            netif_rx(&n->nif, b + off + 8 + doff, (uint16_t)dlen);
        off += (int)mlen;
    }
}

// ---- Realtek RTL8152/8153: registers through vendor requests, 24-byte receive descriptors ----

#define RTL_PLA 0x0100
#define RTL_USB 0x0000

static uint32_t rtl_rd(struct unet *n, uint16_t type, uint16_t addr, int size) {
    uint8_t b[4] = { 0 };
    usb_control(n->dev, 0xC0, 0x05, addr & ~3u, type, b, 4);
    uint32_t v = le32(b) >> ((addr & 3) * 8);
    return size == 4 ? v : size == 2 ? (v & 0xFFFF) : (v & 0xFF);
}

static void rtl_wr(struct unet *n, uint16_t type, uint16_t addr, uint32_t v, int size) {
    uint32_t sh = size == 4 ? 0 : size == 2 ? (addr & 2u) : (addr & 3u);
    uint16_t byen = (uint16_t)((size == 4 ? 0xFF : size == 2 ? 0x33 : 0x11) << sh);
    uint8_t b[4];
    put32(b, v << (sh * 8));
    usb_control(n->dev, 0x40, 0x05, addr & ~3u, (uint16_t)(type | byen), b, 4);
}

static void rtl_phy_wr(struct unet *n, uint16_t addr, uint16_t v) {
    rtl_wr(n, RTL_PLA, 0xE86C, addr & 0xF000, 2);            // PLA_OCP_GPHY_BASE
    rtl_wr(n, RTL_PLA, (addr & 0x0FFF) | 0xB000, v, 2);
}

static int rtl_wait(struct unet *n, uint16_t addr, uint32_t mask, int set) {
    for (int i = 0; i < 100; i++) {
        uint32_t v = rtl_rd(n, RTL_PLA, addr, 1);
        if (((v & mask) != 0) == set) return 0;
        delay_us(1000);
    }
    return -1;
}

static void rtl_reset(struct unet *n) {
    rtl_wr(n, RTL_PLA, 0xE813, 0x10, 1);                     // PLA_CR = CR_RST
    rtl_wait(n, 0xE813, 0x10, 0);
}

static int rtl_start(struct unet *n, const struct usb_iface *f) {
    if (open_pipes(n, f, f->num, 0, 4, 16384) != 0) return -1;
    uint8_t mac[8];
    if (usb_control(n->dev, 0xC0, 0x05, 0xC000, RTL_PLA, mac, 8) != 8) return -1;   // PLA_IDR
    memcpy(n->nif.mac, mac, 6);

    rtl_wr(n, RTL_PLA, 0xE85A, rtl_rd(n, RTL_PLA, 0xE85A, 2) | 0x0008, 2);   // RXDY_GATED_EN
    rtl_wr(n, RTL_PLA, 0xC010, rtl_rd(n, RTL_PLA, 0xC010, 4) & ~0xFu, 4);    // RCR: accept nothing yet
    rtl_reset(n);
    // out of OOB mode, then let the MCU rebuild its link list
    rtl_wr(n, RTL_PLA, 0xE84F, rtl_rd(n, RTL_PLA, 0xE84F, 1) & ~0x80u, 1);
    rtl_wr(n, RTL_PLA, 0xE8DE, rtl_rd(n, RTL_PLA, 0xE8DE, 2) & ~0x4000u, 2);
    rtl_wait(n, 0xE84F, 0x02, 1);
    rtl_wr(n, RTL_PLA, 0xE8DE, rtl_rd(n, RTL_PLA, 0xE8DE, 2) | 0x8000, 2);
    rtl_wait(n, 0xE84F, 0x02, 1);
    rtl_wr(n, RTL_PLA, 0xC016, 1522, 2);                                       // PLA_RMS
    rtl_wr(n, RTL_PLA, 0xE610, rtl_rd(n, RTL_PLA, 0xE610, 2) | 0x0080, 2);   // TCR0_AUTO_FIFO
    rtl_reset(n);
    rtl_wr(n, RTL_PLA, 0xC0A0, 0x00080002, 4);                                 // rx/tx fifo thresholds
    rtl_wr(n, RTL_PLA, 0xC0A4, 0x000000A0, 4);
    rtl_wr(n, RTL_PLA, 0xC0A8, 0x00000110, 4);
    rtl_wr(n, RTL_PLA, 0xE618, 0x01000008, 4);
    rtl_wr(n, RTL_USB, 0xD406, rtl_rd(n, RTL_USB, 0xD406, 2) | 0x0010, 2);   // one frame per transfer
    rtl_phy_wr(n, 0xA400, 0x1200);                                              // BMCR: power on, autoneg
    rtl_wr(n, RTL_PLA, 0xC010, (rtl_rd(n, RTL_PLA, 0xC010, 4) & ~0xFu) | 0xE, 4);
    rtl_wr(n, RTL_PLA, 0xE813, rtl_rd(n, RTL_PLA, 0xE813, 1) | 0x0C, 1);     // CR_RE | CR_TE
    rtl_wr(n, RTL_PLA, 0xE85A, rtl_rd(n, RTL_PLA, 0xE85A, 2) & ~0x0008u, 2);
    n->nif.link_up = (rtl_rd(n, RTL_PLA, 0xE908, 1) & 0x02) != 0;            // PLA_PHYSTATUS
    return 0;
}

static int rtl_send(struct unet *n, const uint8_t *frame, uint16_t len) {
    uint8_t *b = usb_txbuf(n->tx);
    if (!b) return -1;
    put32(b, (1u << 31) | (1u << 30) | len);   // first and last segment
    put32(b + 4, 0);
    memcpy(b + 8, frame, len);
    return usb_submit(n->tx, 0, 8u + len);
}

static void rtl_rx(struct unet *n, uint8_t *b, int len) {
    int off = 0;
    while (off + 24 <= len) {
        uint32_t plen = le32(b + off) & 0x7FFF;   // counts the CRC
        if (plen < 18 || off + 24 + (int)plen > len) break;
        netif_rx(&n->nif, b + off + 24, (uint16_t)(plen - 4));
        off = (off + 24 + (int)plen + 7) & ~7;
    }
}

// ---- ASIX AX88179: MAC and PHY through vendor requests, packet headers at the end of each transfer ----

static void ax_wr(struct unet *n, uint8_t reg, uint32_t v, int size) {
    uint8_t b[4];
    put32(b, v);
    usb_control(n->dev, 0x40, 0x01, reg, (uint16_t)size, b, (uint16_t)size);
}

static uint16_t ax_phy(struct unet *n, uint8_t reg) {
    uint8_t b[2] = { 0 };
    usb_control(n->dev, 0xC0, 0x02, 0x03, reg, b, 2);
    return le16(b);
}

static void ax_link(struct unet *n) {
    static const uint8_t bulkin[4][5] = {
        { 7, 0x4F, 0, 0x12, 0xFF }, { 7, 0x20, 3, 0x16, 0xFF },
        { 7, 0xAE, 7, 0x18, 0xFF }, { 7, 0xCC, 0x4C, 0x18, 8 },
    };
    uint8_t usbsp = 0;
    usb_control(n->dev, 0xC0, 0x01, 0x02, 1, &usbsp, 1);   // PHYSICAL_LINK_STATUS: which USB speed we got
    uint16_t sr = ax_phy(n, 0x11);
    n->nif.link_up = (sr & 0x0400) != 0;
    if (!n->nif.link_up) return;
    uint16_t mode = 0x0100 | 0x0020 | 0x0010;           // receive, both flow controls
    int row = 3;
    if ((sr & 0xC000) == 0x8000) { mode |= 0x0001 | 0x0008; row = (usbsp & 4) ? 0 : (usbsp & 2) ? 1 : 3; }
    else if ((sr & 0xC000) == 0x4000) { mode |= 0x0200; row = (usbsp & 6) ? 2 : 3; }
    if (sr & 0x2000) mode |= 0x0002;
    usb_control(n->dev, 0x40, 0x01, 0x2E, 5, (void *)bulkin[row], 5);
    ax_wr(n, 0x22, mode, 2);
}

static int ax_start(struct unet *n, const struct usb_iface *f) {
    if (open_pipes(n, f, f->num, 0, 4, 32768) != 0) return -1;
    ax_wr(n, 0x26, 0, 2);                    // PHY power: off...
    ax_wr(n, 0x26, 0x0020, 2);               // ...and back on
    delay_us(500000);
    ax_wr(n, 0x33, 0x03, 1);                 // clocks
    delay_us(200000);
    if (usb_control(n->dev, 0xC0, 0x01, 0x10, 6, n->nif.mac, 6) != 6) return -1;
    ax_wr(n, 0x54, 0x34, 1);                 // pause watermarks
    ax_wr(n, 0x55, 0x52, 1);
    ax_wr(n, 0x34, 0, 1);                    // no checksum offload either way
    ax_wr(n, 0x35, 0, 1);
    ax_wr(n, 0x0B, 0x03AA, 2);               // RX: start, IP align, broadcast, all multicast, drop bad CRC
    ax_wr(n, 0x24, 0x64, 1);
    ax_wr(n, 0x22, 0x0133, 2);               // gigabit full duplex until the PHY says otherwise
    uint8_t b[2]; put16(b, 0x1200);          // BMCR: restart autoneg
    usb_control(n->dev, 0x40, 0x02, 0x03, 0x00, b, 2);
    ax_link(n);
    return 0;
}

static int ax_send(struct unet *n, const uint8_t *frame, uint16_t len) {
    uint8_t *b = usb_txbuf(n->tx);
    if (!b) return -1;
    uint32_t total = 8u + len, hdr2 = 0;
    if (total % n->txmps == 0) hdr2 |= 0x80008000u;   // tell it a pad byte follows
    put32(b, len); put32(b + 4, hdr2);
    memcpy(b + 8, frame, len);
    if (hdr2) b[total++] = 0;
    return usb_submit(n->tx, 0, total);
}

static void ax_rx(struct unet *n, uint8_t *b, int len) {
    if (len < 4) return;
    uint32_t hdr = le32(b + len - 4), cnt = hdr & 0xFFFF, hoff = hdr >> 16;
    if (hoff + cnt * 4 > (uint32_t)len - 4) return;
    uint32_t off = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t ph = le32(b + hoff + i * 4), plen = (ph >> 16) & 0x1FFF;
        if (off + plen > hoff) break;
        if (!(ph & 0xA0000000u) && plen >= 16)   // no CRC or drop error; 2 bytes of padding up front
            netif_rx(&n->nif, b + off + 2, (uint16_t)(plen - 2));
        off += (plen + 7) & ~7u;
    }
}

// ---- the netif side ----

static void unet_status(struct unet *n, const uint8_t *b, int len) {
    if (n->proto == P_ECM && len >= 8 && b[0] == 0xA1 && b[1] == 0x00)
        n->nif.link_up = b[2] != 0;                       // NETWORK_CONNECTION
    else if (n->proto == P_RTL && len >= 2)
        n->nif.link_up = (le16(b) & 0x0004) != 0;         // INTR_LINK
    else if (n->proto == P_AX && len >= 8) {
        int up = (le32(b) & 0x00010000u) != 0;            // AX_INT_PPLS_LINK
        if (up && !n->nif.link_up) ax_link(n);
        else n->nif.link_up = up;
    }
}

static void unet_rx(struct unet *n, uint8_t *b, int len) {
    switch (n->proto) {
        case P_ECM:   ecm_rx(n, b, len);   break;
        case P_RNDIS: rndis_rx(n, b, len); break;
        case P_RTL:   rtl_rx(n, b, len);   break;
        case P_AX:    ax_rx(n, b, len);    break;
    }
}

static void unet_poll(struct netif *nif) {
    struct unet *n = (struct unet *)nif->drv;
    if (!n->ready) return;
    uint8_t *b;
    int got;
    for (int budget = 0; budget < 32; budget++) {
        got = usb_reap(n->rx, &b);
        if (got == USB_EAGAIN) break;
        if (got == USB_EIO) { nif->rx_dropped++; usb_pipe_reset(n->rx); break; }
        if (got > 0) unet_rx(n, b, got);
        usb_submit(n->rx, 0, 0);
    }
    while (usb_inflight(n->rx) < usb_depth(n->rx) && usb_submit(n->rx, 0, 0) == 0) { }

    while ((got = usb_reap(n->tx, 0)) != USB_EAGAIN)
        if (got == USB_EIO) n->tx_reset = 1;
    if (n->tx_reset) { n->tx_reset = 0; usb_pipe_reset(n->tx); }

    if (n->irq) {
        got = usb_reap(n->irq, &b);
        if (got > 0) unet_status(n, b, got);
        else if (got == USB_EIO) usb_pipe_reset(n->irq);
        if (!usb_inflight(n->irq)) usb_submit(n->irq, 0, 0);
    }
}

static int unet_send(struct netif *nif, const void *frame, uint16_t len) {
    struct unet *n = (struct unet *)nif->drv;
    if (!n->ready || len > 1518) return -1;
    int need = n->proto == P_ECM || n->proto == P_RNDIS ? 2 : 1;
    uint64_t deadline = now_us() + 100000;
    for (;;) {
        int got;
        while ((got = usb_reap(n->tx, 0)) != USB_EAGAIN)
            if (got == USB_EIO) { n->tx_reset = 1; return -1; }   // the poll unsticks it
        if (usb_depth(n->tx) - usb_inflight(n->tx) >= need) break;
        if (now_us() >= deadline) return -1;
        cpu_pause();
    }
    const uint8_t *p = (const uint8_t *)frame;
    switch (n->proto) {
        case P_ECM:   return ecm_send(n, p, len);
        case P_RNDIS: return rndis_send(n, p, len);
        case P_RTL:   return rtl_send(n, p, len);
        case P_AX:    return ax_send(n, p, len);
    }
    return -1;
}

static int unet_start(struct unet *n, const struct usb_iface *f, int proto) {
    n->proto = proto;
    n->rx = n->tx = n->irq = 0;
    int rc = proto == P_ECM ? ecm_start(n, f) : proto == P_RNDIS ? rndis_start(n, f)
           : proto == P_RTL ? rtl_start(n, f) : ax_start(n, f);
    if (rc != 0) return -1;
    while (usb_inflight(n->rx) < usb_depth(n->rx) && usb_submit(n->rx, 0, 0) == 0) { }
    if (n->irq) usb_submit(n->irq, 0, 0);
    n->ready = 1;
    return 0;
}

static int net_probe(const struct usb_iface *f, const struct usb_id *id) {
    if (nnet >= MAX_NET) return -1;
    struct unet *n = &nets[nnet];
    memset(n, 0, sizeof *n);
    n->dev = f->dev;
    devid_usb_name(f->vendor, f->product, n->model, sizeof n->model);
    if (unet_start(n, f, id->data) != 0) {
        kprintf("[usbnet] slot %u: %s (%s) would not start\n",
                usb_slot(f->dev), n->model, proto_name[id->data]);
        return -1;
    }
    n->nif.drv  = n;
    n->nif.send = unet_send;
    n->nif.poll = unet_poll;
    nnet++;
    const uint8_t *m = n->nif.mac;
    kprintf("[usbnet] slot %u: %s, %s, %02x:%02x:%02x:%02x:%02x:%02x%s\n",
            usb_slot(f->dev), n->model, proto_name[id->data], m[0], m[1], m[2], m[3], m[4], m[5],
            id->data >= P_RTL ? " (untested driver)" : "");
    return 0;
}

// USB adapters turn up before net_init() starts its interface list from scratch, so they wait
// here and go public when PCI probing reaches the USB controller.
static int publish(struct device *dev) {
    (void)dev;
    for (int i = 0; i < nnet; i++) {
        if (nets[i].published) continue;
        netif_name_next(nets[i].nif.name);
        netif_register(&nets[i].nif);
        nets[i].published = 1;
    }
    return -1;
}
static const struct dev_id hook_ids[] = { { DRV_ANY16, DRV_ANY16, 0x0C, 0x03, 1 } };
static const struct driver usbnet_hook = { "usbnet", BUS_PCI, hook_ids, 1, publish };
DRIVER_REGISTER(usbnet_hook);

static const struct usb_id net_ids[] = {
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, P_RTL },
    USBMATCH_RTL8152
#undef USBID
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, P_AX },
    USBMATCH_AX88179
#undef USBID
    { USB_ANY, USB_ANY, 0x02, 0x06, 0x00, P_ECM },
    { USB_ANY, USB_ANY, 0x02, 0x02, 0xFF, P_RNDIS },
    { USB_ANY, USB_ANY, 0xE0, 0x01, 0x03, P_RNDIS },   // wireless-controller RNDIS (phones)
    { USB_ANY, USB_ANY, 0xEF, 0x04, 0x01, P_RNDIS },   // misc-class RNDIS
};
const struct usb_driver usbnet_driver = { "usbnet", net_ids, (int)(sizeof net_ids / sizeof net_ids[0]), net_probe };

int usbnet_count(void) { return nnet; }

int usbnet_describe(int i, char *out, int cap) {
    if (i < 0 || i >= nnet) return -1;
    struct unet *n = &nets[i];
    const uint8_t *m = n->nif.mac;
    return snprintf(out, cap, "%-5s %-12s %02x:%02x:%02x:%02x:%02x:%02x link %s, rx %lu tx %lu  %s",
                    n->published ? n->nif.name : "-", proto_name[n->proto],
                    m[0], m[1], m[2], m[3], m[4], m[5], n->nif.link_up ? "up" : "down",
                    (unsigned long)n->nif.rx_packets, (unsigned long)n->nif.tx_packets, n->model);
}

// Move a CDC adapter to its other configuration: usb-net offers both, real phones often do too.
int usbnet_switch(const char *name, const char *proto) {
    struct unet *n = 0;
    for (int i = 0; i < nnet; i++)
        if (!strcmp(nets[i].nif.name, name)) n = &nets[i];
    if (!n) return -1;
    int want = !strcmp(proto, "ecm") ? P_ECM : !strcmp(proto, "rndis") ? P_RNDIS : 0;
    if (!want || (n->proto != P_ECM && n->proto != P_RNDIS)) return -2;

    static uint8_t cfg[1024];
    for (uint8_t idx = 0; idx < 4; idx++) {
        int len = usb_get_config(n->dev, idx, cfg, sizeof cfg);
        if (len <= 9) break;
        for (int i = 0; i + 8 < len && cfg[i]; i += cfg[i]) {
            const uint8_t *x = cfg + i;
            if (x[1] != 4 || x[3] != 0) continue;
            int hit = want == P_ECM ? (x[5] == 2 && x[6] == 6)
                                    : ((x[5] == 2 && x[6] == 2 && x[7] == 0xFF) ||
                                       (x[5] == 0xE0 && x[6] == 1 && x[7] == 3) ||
                                       (x[5] == 0xEF && x[6] == 4 && x[7] == 1));
            if (!hit) continue;
            n->ready = 0;
            if (usb_set_config(n->dev, cfg[5]) != 0) return -3;
            struct usb_iface f;
            memset(&f, 0, sizeof f);
            f.dev = n->dev; f.num = x[2]; f.cls = x[5]; f.sub = x[6]; f.proto = x[7];
            f.nifaces = cfg[4]; f.config = cfg[5];
            f.cfg = cfg; f.cfglen = (uint16_t)len; f.at = (uint16_t)i;
            if (unet_start(n, &f, want) != 0) return -3;
            usb_claim(n->dev, f.num, "usbnet");
            kprintf("[usbnet] %s: now %s on configuration %u\n", n->nif.name, proto_name[want], cfg[5]);
            return 0;
        }
    }
    return -4;
}
