// USB serial ports, ttyUSB0 and on: FTDI, CDC-ACM, Silicon Labs CP210x, WCH CH34x, Prolific PL2303.
// FTDI is checked against QEMU's usb-serial. The others follow their documented control requests
// and have never met a real chip.
#include <stdint.h>
#include <stddef.h>
#include "usb.h"
#include "devids.h"
#include "string.h"
#include "stdio.h"
#include "kprintf.h"
#include "timeout.h"
#include "usbmatch.h"

enum { C_FTDI = 1, C_ACM, C_CP210X, C_CH34X, C_PL2303 };
static const char *const chip_name[] = { "?", "FTDI", "CDC-ACM", "CP210x", "CH34x", "PL2303" };

#define MAX_TTY  8
#define RING     8192
#define RX_SZ    512
#define TX_SZ    512

struct tty {
    struct usbdev   *dev;
    struct usb_pipe *rx, *tx;
    uint8_t  chip, iface, nifaces, hchip, ch_ver;
    uint16_t mps;
    uint32_t baud;
    uint8_t  ring[RING];
    volatile uint32_t rd, wr;
    uint64_t rx_bytes, tx_bytes, dropped;
    int      busy;
    char     name[8], model[64];
};
static struct tty ttys[MAX_TTY];
static int ntty;

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

// ---- FTDI: the divisor encodes eighths, and the H chips run off a 120 MHz clock ----

static uint32_t ftdi_divisor(struct tty *t, uint32_t baud) {
    static const uint8_t frac[8] = { 0, 3, 2, 4, 1, 5, 6, 7 };
    uint32_t d3, div;
    if (t->hchip && baud >= 1200) d3 = (8 * 120000000u + 5 * baud) / (10 * baud);
    else                          d3 = (48000000u + baud) / (2 * baud);
    div = (d3 >> 3) | ((uint32_t)frac[d3 & 7] << 14);
    if (div == 1) div = 0;               // 3 Mbaud
    else if (div == 0x4001) div = 1;     // 2 Mbaud
    if (t->hchip && baud >= 1200) div |= 0x00020000;
    return div;
}

static int ftdi_port(struct tty *t) { return t->nifaces > 1 ? t->iface + 1 : 0; }

static int ftdi_baud(struct tty *t, uint32_t baud) {
    uint32_t div = ftdi_divisor(t, baud);
    uint16_t index = (uint16_t)(div >> 16);
    if (t->nifaces > 1) index = (uint16_t)((index << 8) | ftdi_port(t));
    return usb_control(t->dev, 0x40, 3, (uint16_t)div, index, 0, 0);
}

static int ftdi_setup(struct tty *t) {
    uint16_t p = (uint16_t)ftdi_port(t);
    usb_control(t->dev, 0x40, 0, 0, p, 0, 0);          // reset
    usb_control(t->dev, 0x40, 1, 0x0303, p, 0, 0);     // DTR and RTS up
    usb_control(t->dev, 0x40, 2, 0, p, 0, 0);          // no flow control
    usb_control(t->dev, 0x40, 4, 0x0008, p, 0, 0);     // 8N1
    usb_control(t->dev, 0x40, 9, 1, p, 0, 0);          // 1 ms latency timer: don't sit on short bursts
    return ftdi_baud(t, t->baud);
}

// ---- CDC-ACM, and PL2303 which borrows its line-coding request ----

static int cdc_line(struct tty *t, uint16_t index) {
    uint8_t lc[7];
    put32(lc, t->baud);
    lc[4] = 0; lc[5] = 0; lc[6] = 8;                   // 1 stop bit, no parity, 8 data bits
    if (usb_control(t->dev, 0x21, 0x20, 0, index, lc, 7) < 0) return -1;
    return usb_control(t->dev, 0x21, 0x22, 0x0003, index, 0, 0);   // DTR and RTS up
}

static int pl2303_setup(struct tty *t) {
    // the vendor's warm-up dance, read for read and write for write
    static const struct { uint8_t rd; uint16_t v, i; } seq[] = {
        { 1, 0x8484, 0 }, { 0, 0x0404, 0 }, { 1, 0x8484, 0 }, { 1, 0x8383, 0 }, { 1, 0x8484, 0 },
        { 0, 0x0404, 1 }, { 1, 0x8484, 0 }, { 1, 0x8383, 0 }, { 0, 0x0000, 1 }, { 0, 0x0001, 0 },
        { 0, 0x0002, 0x44 },
    };
    for (unsigned k = 0; k < sizeof seq / sizeof seq[0]; k++) {
        uint8_t b = 0;
        if (seq[k].rd) usb_control(t->dev, 0xC0, 0x01, seq[k].v, 0, &b, 1);
        else           usb_control(t->dev, 0x40, 0x01, seq[k].v, seq[k].i, 0, 0);
    }
    return cdc_line(t, 0);
}

// ---- Silicon Labs CP210x ----

static int cp210x_baud(struct tty *t, uint32_t baud) {
    uint8_t b[4];
    put32(b, baud);
    return usb_control(t->dev, 0x41, 0x1E, 0, t->iface, b, 4);
}

static int cp210x_setup(struct tty *t) {
    if (usb_control(t->dev, 0x41, 0x00, 1, t->iface, 0, 0) < 0) return -1;   // IFC_ENABLE
    usb_control(t->dev, 0x41, 0x03, 0x0800, t->iface, 0, 0);                 // SET_LINE_CTL: 8N1
    usb_control(t->dev, 0x41, 0x07, 0x0303, t->iface, 0, 0);                 // SET_MHS: DTR, RTS
    return cp210x_baud(t, t->baud);
}

// ---- WCH CH340/CH341: baud = 48 MHz / (2^(12 - 3ps - fact) * div) ----

static int ch34x_baud(struct tty *t, uint32_t baud) {
    if (baud < 50) baud = 50;
    if (baud > 3000000) baud = 3000000;
    int ps;
    uint32_t fact = 1, clk, div;
    for (ps = 3; ps > 0; ps--)   // the slowest rate each prescaler reaches with div 512
        if (baud > 48000000u / ((1u << (12 - 3 * ps - 1)) * 512)) break;
    clk = 1u << (12 - 3 * ps - fact);
    div = 48000000u / (clk * baud);
    if (div < 9 || div > 255) { div /= 2; clk *= 2; fact = 0; }
    if (div < 2) div = 2;
    if (16 * 48000000u / (clk * div) - 16 * baud >= 16 * baud - 16 * 48000000u / (clk * (div + 1)))
        div++;
    if (fact == 1 && div % 2 == 0) { div /= 2; fact = 0; }
    uint16_t val = (uint16_t)((0x100 - div) << 8 | fact << 2 | (uint32_t)ps);
    if (t->ch_ver > 0x27) val |= 0x80;            // don't hold bytes back for a full packet
    if (usb_control(t->dev, 0x40, 0x9A, 0x1312, val, 0, 0) < 0) return -1;
    if (t->ch_ver >= 0x30)
        usb_control(t->dev, 0x40, 0x9A, 0x2518, 0xC3, 0, 0);   // LCR: rx, tx, 8 bits
    return 0;
}

static int ch34x_setup(struct tty *t) {
    uint8_t v[2] = { 0, 0 };
    usb_control(t->dev, 0xC0, 0x5F, 0, 0, v, 2);
    t->ch_ver = v[0];
    if (usb_control(t->dev, 0x40, 0xA1, 0, 0, 0, 0) < 0) return -1;   // serial init
    ch34x_baud(t, t->baud);
    return usb_control(t->dev, 0x40, 0xA4, (uint16_t)~0x60u, 0, 0, 0);   // DTR and RTS, active low
}

static int tty_setup(struct tty *t) {
    switch (t->chip) {
        case C_FTDI:   return ftdi_setup(t);
        case C_ACM:    return cdc_line(t, t->iface);
        case C_CP210X: return cp210x_setup(t);
        case C_CH34X:  return ch34x_setup(t);
        case C_PL2303: return pl2303_setup(t);
    }
    return -1;
}

// ---- the byte pump ----

static uint32_t ring_used(const struct tty *t) { return t->wr - t->rd; }

static void ring_put(struct tty *t, const uint8_t *b, int n) {
    for (int i = 0; i < n; i++) {
        if (ring_used(t) >= RING) { t->dropped += (uint64_t)(n - i); return; }
        t->ring[t->wr % RING] = b[i];
        t->wr++;
    }
    t->rx_bytes += (uint64_t)n;
}

static void tty_pump(struct tty *t) {
    if (t->busy) return;
    t->busy = 1;
    uint8_t *b;
    int got;
    while ((got = usb_reap(t->rx, &b)) != USB_EAGAIN) {
        if (got == USB_EIO) { usb_pipe_reset(t->rx); break; }
        if (t->chip == C_FTDI) {
            // every packet starts with two modem/line status bytes
            for (int off = 0; off < got; off += t->mps) {
                int chunk = got - off < t->mps ? got - off : t->mps;
                if (chunk > 2) ring_put(t, b + off + 2, chunk - 2);
            }
        } else if (got > 0) {
            ring_put(t, b, got);
        }
    }
    // only ask for more while there's room for everything it could bring
    while (usb_inflight(t->rx) < usb_depth(t->rx) &&
           RING - ring_used(t) >= (uint32_t)(usb_inflight(t->rx) + 1) * RX_SZ &&
           usb_submit(t->rx, 0, 0) == 0) { }
    t->busy = 0;
}

static int tty_probe(const struct usb_iface *f, const struct usb_id *id) {
    if (ntty >= MAX_TTY) return -1;
    uint8_t data = f->num;
    if (id->data == C_ACM) {
        if (f->proto == 0xFF) return -1;   // that's RNDIS wearing ACM's clothes
        data = (uint8_t)(f->num + 1);
        const uint8_t *end = f->cfg + f->cfglen;
        for (const uint8_t *x = f->cfg + f->at + f->cfg[f->at]; x + 4 < end && x[0] && x[1] != 4; x += x[0])
            if (x[1] == 0x24 && x[2] == 0x06 && x[0] >= 5) data = x[4];
    }
    struct usb_ep eps[6], want[2];
    int n = usb_find_eps(f, data, 0, eps, 6);
    struct usb_ep *bi = usb_pick_ep(eps, n, 2, 1), *bo = usb_pick_ep(eps, n, 2, 0);
    if (!bi || !bo) return -1;
    want[0] = *bi; want[0].depth = 4; want[0].bufsz = RX_SZ;
    want[1] = *bo; want[1].depth = 4; want[1].bufsz = TX_SZ;
    if (usb_open(f->dev, want, 2) != 0) return -1;

    struct tty *t = &ttys[ntty];
    memset(t, 0, sizeof *t);
    t->dev = f->dev; t->rx = want[0].pipe; t->tx = want[1].pipe;
    t->chip = id->data; t->iface = f->num; t->nifaces = f->nifaces;
    t->mps = bi->mps ? bi->mps : 64;
    t->hchip = id->data == C_FTDI && (f->bcd == 0x0700 || f->bcd == 0x0800 || f->bcd == 0x0900);
    t->baud = 115200;
    snprintf(t->name, sizeof t->name, "ttyUSB%d", ntty);
    devid_usb_name(f->vendor, f->product, t->model, sizeof t->model);
    if (tty_setup(t) < 0)
        kprintf("[usbserial] %s: %s did not take its line settings; trying anyway\n", t->name, chip_name[t->chip]);
    if (data != f->num) usb_claim(f->dev, data, "usbserial");
    ntty++;
    tty_pump(t);
    kprintf("[usbserial] %s: %s, %s, %u 8N1%s\n", t->name, t->model, chip_name[t->chip], t->baud,
            t->chip == C_FTDI ? "" : " (untested driver)");
    return 0;
}

static const struct usb_id tty_ids[] = {
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, C_FTDI },
    USBMATCH_FTDI
#undef USBID
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, C_CP210X },
    USBMATCH_CP210X
#undef USBID
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, C_CH34X },
    USBMATCH_CH34X
#undef USBID
#define USBID(v, p) { v, p, 0xFF, USB_ANY8, USB_ANY8, C_PL2303 },
    USBMATCH_PL2303
#undef USBID
    { USB_ANY, USB_ANY, 0x02, 0x02, USB_ANY8, C_ACM },
};
const struct usb_driver usbserial_driver = { "usbserial", tty_ids, (int)(sizeof tty_ids / sizeof tty_ids[0]), tty_probe };

void usbserial_poll(void) {
    for (int i = 0; i < ntty; i++) tty_pump(&ttys[i]);
}

int usbserial_count(void) { return ntty; }
const char *usbserial_name(int i) { return i >= 0 && i < ntty ? ttys[i].name : ""; }

int usbserial_find(const char *name) {
    for (int i = 0; i < ntty; i++)
        if (!strcmp(ttys[i].name, name)) return i;
    return -1;
}

int usbserial_describe(int i, char *out, int cap) {
    if (i < 0 || i >= ntty) return -1;
    struct tty *t = &ttys[i];
    return snprintf(out, cap, "%-8s %-8s %u 8N1, rx %lu tx %lu%s  %s", t->name, chip_name[t->chip],
                    t->baud, (unsigned long)t->rx_bytes, (unsigned long)t->tx_bytes,
                    t->dropped ? " (overran)" : "", t->model);
}

int usbserial_read(int i, void *buf, int cap) {
    if (i < 0 || i >= ntty || cap <= 0) return -1;
    struct tty *t = &ttys[i];
    tty_pump(t);
    int n = 0;
    uint8_t *o = (uint8_t *)buf;
    while (n < cap && t->rd != t->wr) { o[n++] = t->ring[t->rd % RING]; t->rd++; }
    if (n) tty_pump(t);   // room again: queue the receives that were held back
    return n;
}

int usbserial_write(int i, const void *buf, int len) {
    if (i < 0 || i >= ntty || len < 0) return -1;
    struct tty *t = &ttys[i];
    const uint8_t *p = (const uint8_t *)buf;
    int sent = 0;
    while (sent < len) {
        uint64_t deadline = now_us() + 1000000;
        for (;;) {
            int got;
            while ((got = usb_reap(t->tx, 0)) != USB_EAGAIN)
                if (got == USB_EIO) usb_pipe_reset(t->tx);
            if (usb_inflight(t->tx) < usb_depth(t->tx)) break;
            if (now_us() >= deadline) return sent ? sent : -1;
            tty_pump(t);
        }
        int chunk = len - sent > TX_SZ ? TX_SZ : len - sent;
        if (usb_submit(t->tx, p + sent, (uint32_t)chunk) != 0) return sent ? sent : -1;
        sent += chunk;
        t->tx_bytes += (uint64_t)chunk;
    }
    return sent;
}

int usbserial_baud(int i, uint32_t baud) {
    if (i < 0 || i >= ntty || baud < 50 || baud > 12000000) return -1;
    struct tty *t = &ttys[i];
    t->baud = baud;
    switch (t->chip) {
        case C_FTDI:   return ftdi_baud(t, baud) < 0 ? -1 : 0;
        case C_CP210X: return cp210x_baud(t, baud) < 0 ? -1 : 0;
        case C_CH34X:  return ch34x_baud(t, baud);
        case C_ACM:    return cdc_line(t, t->iface) < 0 ? -1 : 0;
        case C_PL2303: return cdc_line(t, 0) < 0 ? -1 : 0;
    }
    return -1;
}
