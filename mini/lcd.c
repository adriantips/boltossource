#include <stdint.h>
#include "mini.h"
#include "kprintf.h"
#include "kheap.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"
#include "fs.h"

#define CCU      0x03001000u
#define PIO       0x0300B000u
#define DMAC      0x03002000u
static uintptr_t SPI = 0x05011000u;   // SPI1 on the Zero3, SPI3 on the 4 Pro
#define A7_CCU    0x02002000u
#define A7_SPI3   0x02543000u

#define SPI_GCR   (SPI + 0x04)
#define SPI_TCR   (SPI + 0x08)
#define SPI_IER   (SPI + 0x10)
#define SPI_ISR   (SPI + 0x14)
#define SPI_FCR   (SPI + 0x18)
#define SPI_FSR   (SPI + 0x1C)
#define SPI_CCR   (SPI + 0x24)
#define SPI_MBC   (SPI + 0x30)
#define SPI_MTC   (SPI + 0x34)
#define SPI_BCC   (SPI + 0x38)
#define SPI_TXD   (SPI + 0x200)
#define SPI_RXD   (SPI + 0x300)
#define GCR_EN     (1u << 0)
#define GCR_MASTER (1u << 1)
#define GCR_TP     (1u << 7)
#define GCR_SRST   (1u << 31)
#define TCR_SS_OWNER (1u << 6)
#define TCR_SS_LEVEL (1u << 7)
#define TCR_DHB    (1u << 8)
#define TCR_SDM    (1u << 13)
#define TCR_XCH    (1u << 31)
#define ISR_TC     (1u << 12)
#define FCR_RF_RST (1u << 15)
#define FCR_TF_DRQ (1u << 24)
#define FCR_TF_RST (1u << 31)
#define FCR_LEVELS ((32u << 16) | 32u)

#define DMA_CH     0
#define DMA_PEND0  (DMAC + 0x10)
#define DMA_GATE   (DMAC + 0x28)
#define DMA_STA    (DMAC + 0x30)
#define DMA_EN     (DMAC + 0x100 + DMA_CH * 0x40)
#define DMA_DESC   (DMA_EN + 0x08)
#define DMA_LEFT   (DMA_EN + 0x18)
#define DRQ_DRAM   1
#define DRQ_SPI1   23
#define DMA_LAST   0xFFFFF800u

typedef struct { uint8_t bank, pin; } gpio_t;
enum { BANK_C = 2, BANK_D = 3, BANK_E = 4, BANK_H = 7, BANK_L = 11 };
// Header pins 23 19 21 24 22 18 16 26 on both boards: SCK MOSI MISO CS DC RST BL T_CS
static gpio_t P_SCK = { BANK_H, 6 }, P_MOSI = { BANK_H, 7 }, P_MISO = { BANK_H, 8 };
static gpio_t P_CS = { BANK_H, 9 }, P_DC = { BANK_C, 7 }, P_RST = { BANK_C, 14 };
static gpio_t P_BL = { BANK_C, 15 }, P_TCS = { BANK_C, 10 };
static int spi_func = 4;

static void pins_for_board(void) {
    if (g_plat != PLAT_A733) return;
    SPI = A7_SPI3; spi_func = 5;
    P_SCK = (gpio_t){ BANK_E, 1 }; P_MOSI = (gpio_t){ BANK_E, 2 }; P_MISO = (gpio_t){ BANK_E, 3 };
    P_CS = (gpio_t){ BANK_E, 12 }; P_DC = (gpio_t){ BANK_D, 23 }; P_RST = (gpio_t){ BANK_L, 2 };
    P_BL = (gpio_t){ BANK_L, 5 }; P_TCS = (gpio_t){ BANK_E, 4 };
}

// The H618: 0x24 a bank. The A733: 0x80 a bank from A, and L on its own controller at 0x30 a bank.
static uintptr_t bank_at(gpio_t g) {
    if (g_plat != PLAT_A733) return PIO + (uint32_t)g.bank * 0x24u;
    if (g.bank >= BANK_L) return 0x07025000u + (uint32_t)(g.bank - BANK_L) * 0x30u;
    return 0x02000080u + (uint32_t)g.bank * 0x80u;
}

static void pin_func(gpio_t g, int f) {
    uintptr_t a = bank_at(g) + (g.pin / 8u) * 4u;
    int sh = (g.pin % 8) * 4;
    w32(a, (r32(a) & ~(0xFu << sh)) | ((uint32_t)f << sh));
}
static void pin_field(uintptr_t base, int pin, int bits, int v) {
    int per = 32 / bits;
    uintptr_t a = base + (uintptr_t)(pin / per) * 4u;
    int sh = (pin % per) * bits;
    uint32_t m = ((1u << bits) - 1) << sh;
    w32(a, (r32(a) & ~m) | (((uint32_t)v << sh) & m));
}
static void pin_pull(gpio_t g, int v) {
    uintptr_t off = g_plat != PLAT_A733 ? 0x1C : g.bank >= BANK_L ? 0x24 : 0x30;
    pin_field(bank_at(g) + off, g.pin, 2, v);
}
static void pin_drive(gpio_t g, int v) {
    if (g_plat != PLAT_A733) { pin_field(bank_at(g) + 0x14, g.pin, 2, v); return; }
    pin_field(bank_at(g) + (g.bank >= BANK_L ? 0x14 : 0x20), g.pin, 4, v);
}
static void pin_set(gpio_t g, int v) {
    uintptr_t a = bank_at(g) + 0x10;
    if (v) set32(a, 1u << g.pin); else clr32(a, 1u << g.pin);
    (void)r32(a);
}
static void pin_out(gpio_t g, int v) { pin_set(g, v); pin_func(g, 1); }

// Pin 18 is PL2 on the 4 Pro (Orange Pi's wiringOP says so), not PK25: the old guess
// never touched the real wire, so the panel sat in reset
static void rst_set(int v) {
    if (g_plat != PLAT_A733) { pin_set(P_RST, v); return; }
    pin_out(P_RST, v);
}

typedef struct {
    uint8_t ver, mode;
    uint8_t flip, inv, rgb, mhz;
    uint8_t swap, madctl;
    int16_t cal[4];
} lcd_cfg_t;
static lcd_cfg_t cfg = { 1, 0, 0, 1, 0, 30, 0, 0, { 200, 3900, 200, 3900 } };

static void cfg_save(void) { keep_put("lcd", &cfg, (int)sizeof cfg); }
static int cfg_load(lcd_cfg_t *c) {
    if (keep_get("lcd", c, (int)sizeof *c) != (int)sizeof *c || c->ver != 1 || c->mode > 2) return 0;
    if (c->mhz < 10 || c->mhz > 50) c->mhz = 30;
    return 1;
}

static int hw;
static int fifo = 64;       // the A733's gets measured
static int up;
static int found;
static int lit;
static int asleep;
static int need_on;
static int touch;
static int use_pio;
static int bpp = 2;         // bytes a pixel: 3 for 18-bit
static int cfg_kept;
static uint8_t probe_a[2], probe_b[2], chip_id[3];
static uint32_t mod_hz, fast_hz;
static uint64_t wake_at, hold_until;

static uint32_t sent_gen;
static int full;
static int src_w, src_h;
static int ox, oy, dw, dh;
static int16_t xmap[LCD_W], ymap[LCD_H];

typedef struct { int16_t x, y, w, h; } lrect_t;
#define QMAX 48
static lrect_t q[QMAX];
static int qn, qi, batch_full;

static uint16_t *buf;
static uint32_t *desc;
enum { X_IDLE, X_DMA, X_PIO, X_BB, X_BURSTS };
static int xfer, xfer_bytes, xfer_off;
static uint32_t burst_fails;
static uint64_t xfer_t0, xfer_moved;
static struct { uint32_t rects, frames, errors; uint64_t bytes, busy_us; } st;

static uint32_t peri1x_hz(void) {
    uint32_t v = r32(CCU + 0x020);
    uint32_t n = ((v >> 8) & 0xFF) + 1, m = ((v >> 1) & 1) + 1, p0 = ((v >> 16) & 7) + 1;
    return 24000000u / m * n / p0 / 2;
}

// The A733's SPI has no divider of its own: SCK is the module clock, a source / M.
// Sources: 0 the 24 MHz crystal, 1 PLL_PERI0's 300 MHz tap, 2 its 200 MHz tap
static const struct { uint8_t mux, m, mhz; } a7_clk[] = {
    { 2, 4, 40 }, { 1, 9, 30 }, { 0, 0, 24 }, { 2, 9, 20 }, { 1, 19, 15 }, { 0, 1, 12 }, { 0, 2, 8 }, { 0, 3, 6 },
};
#define A7_NCLK ((int)(sizeof a7_clk / sizeof a7_clk[0]))
#define A7_24MHZ 2
static int a7_fast = A7_24MHZ;   // until the panel has read back something quicker
static uint32_t cur_hz = 24000000u;
static void a7_clk_set(int mux, uint32_t m, uint32_t hz) {
    w32(A7_CCU + 0x0F20, (1u << 31) | ((uint32_t)mux << 24) | m);
    cur_hz = hz;
}
static void a7_spi_clock(uint32_t d) {
    if (d < 1) d = 1;
    if (d > 32) d = 32;
    a7_clk_set(0, d - 1, 24000000u / d);
}

static void spi_clock_setup(void) {
    if (g_plat == PLAT_A733) {
        a7_clk_set(a7_clk[a7_fast].mux, a7_clk[a7_fast].m, a7_clk[a7_fast].mhz * 1000000u);
        mod_hz = fast_hz = cur_hz;
        return;
    }
    uint32_t src = peri1x_hz(), want = (uint32_t)cfg.mhz * 1000000u;
    uint32_t div = (src + 2 * want - 1) / (2 * want);
    if (div < 6) div = 6;
    if (div > 16) div = 16;
    w32(CCU + 0x944, (1u << 31) | (1u << 24) | (div - 1));
    mod_hz = src / div;
    fast_hz = mod_hz / 2;
}

static void spi_speed(uint32_t hz) {
    if (g_plat == PLAT_A733) {
        if (hz) a7_spi_clock((24000000u + hz - 1) / hz);
        else spi_clock_setup();
        return;
    }
    uint32_t n = 1;
    if (hz) { n = (mod_hz + 2 * hz - 1) / (2 * hz); if (n < 1) n = 1; if (n > 256) n = 256; }
    w32(SPI_CCR, (1u << 12) | (n - 1));
}

static int spi_done(void) { return (r32(SPI_ISR) & ISR_TC) || !(r32(SPI_TCR) & TCR_XCH); }

static void spi_counts(int n) { w32(SPI_MBC, (uint32_t)n); w32(SPI_MTC, (uint32_t)n); w32(SPI_BCC, (uint32_t)n); }

// The A733's SPI3 never raised "done" on the first try: its bytes left, the flag didn't come.
// So a burst that ended oddly gets a freshly reset controller before the next one.
static struct { uint32_t done, drained; } ends;
static void a7_fresh(void) {
    w32(SPI_GCR, GCR_EN | GCR_MASTER | GCR_TP | GCR_SRST);
    for (int i = 0; i < 1000 && (r32(SPI_GCR) & GCR_SRST); i++) delay_us(1);
    w32(SPI_GCR, GCR_EN | GCR_MASTER | GCR_TP);
    w32(SPI_IER, 0);
    w32(SPI_CCR, 0);
}
static int a7_drained(void) {
    if (r32(SPI_FSR) & 0x70FF0000u) return 0;   // bytes in the TX FIFO or its write buffer
    delay_us(16000000u / cur_hz + 1);           // two bytes' worth for the shifter
    return 1;
}

// Working the pins by hand, for when SPI3 won't reach the panel: slow, but it needs only the wires
static int bitbang;
static uintptr_t bb_dat;
static uint32_t bb_sck, bb_mosi;
static void bb_pins(int on) {
    if (!on) { pin_func(P_SCK, spi_func); pin_func(P_MOSI, spi_func); pin_func(P_MISO, spi_func); return; }
    pin_out(P_SCK, 0); pin_out(P_MOSI, 0); pin_func(P_MISO, 0);
    bb_dat = bank_at(P_SCK) + 0x10;
    bb_sck = 1u << P_SCK.pin; bb_mosi = 1u << P_MOSI.pin;
}
static void bb_mode(int on) { bitbang = on; bb_pins(on); }
// Pixels only go one way, so no reads: two writes a bit, about 20x quicker than with them.
// bb_pace doubles each write if the pins would otherwise toggle faster than the panel takes.
static int bb_pace;
static void bb_tx(const uint8_t *tx, int n) {
    volatile uint32_t *d = (volatile uint32_t *)bb_dat;
    uint32_t base = *d & ~(bb_sck | bb_mosi), sck = bb_sck, mosi = bb_mosi;
    for (int i = 0; i < n; i++) {
        uint32_t o = tx[i];
        for (int b = 7; b >= 0; b--) {
            uint32_t v = base | ((o >> b) & 1 ? mosi : 0);
            *d = v;
            if (bb_pace) *d = v;
            *d = v | sck;
            if (bb_pace) *d = v | sck;
        }
    }
    *d = base;
}
static int bb_slow;          // extra reads a half-clock: frame memory reads slower than registers
static void bb_xfer(const uint8_t *tx, uint8_t *rx, int n) {
    if (!rx && tx) { bb_tx(tx, n); return; }
    uintptr_t md = bank_at(P_MISO) + 0x10;
    uint32_t base = r32(bb_dat) & ~(bb_sck | bb_mosi);
    for (int i = 0; i < n; i++) {
        uint8_t o = tx ? tx[i] : 0, in = 0;
        for (int b = 7; b >= 0; b--) {
            uint32_t v = base | ((o >> b) & 1 ? bb_mosi : 0);
            w32(bb_dat, v); (void)r32(bb_dat);     // the reads pace the clock to a few MHz
            for (int k = 0; k < bb_slow; k++) (void)r32(bb_dat);
            w32(bb_dat, v | bb_sck);
            for (int k = 0; k < bb_slow; k++) (void)r32(bb_dat);
            in = (uint8_t)(in << 1 | ((r32(md) >> P_MISO.pin) & 1));
        }
        if (rx) rx[i] = in;
    }
    w32(bb_dat, base);
}

static int spi3_reads;      // only the self-test reads through SPI3
// The A733 quietly drops whatever goes past a full FIFO, and the books overstate how big it is:
// that was the static. So it gets topped up only as it empties, and every byte out shifts one
// in, so n bytes counted back in is done (its own done flag can't be trusted).
static int a7_dirty = 1;
static int a7_pio(const uint8_t *tx, uint8_t *rx, int n) {
    if (a7_dirty) { a7_fresh(); a7_dirty = 0; }
    w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
    w32(SPI_ISR, ~0u);
    uint32_t t = TCR_SS_OWNER | TCR_SS_LEVEL | TCR_SDM;
    w32(SPI_TCR, t);
    spi_counts(n);
    int out = 0, got = 0;
    for (; out < n && out < fifo; out++) w8(SPI_TXD, tx ? tx[out] : 0);
    w32(SPI_TCR, t | TCR_XCH);
    uint64_t t0 = now_us(), least = (uint64_t)n * 8000000u / cur_hz + 1;
    while (got < n) {
        uint32_t fsr = r32(SPI_FSR);
        for (int c = (int)(fsr & 0xFF); c > 0 && got < n; c--, got++) { uint8_t v = r8(SPI_RXD); if (rx) rx[got] = v; }
        int room = fifo - (int)((fsr >> 16) & 0xFF) - (int)((fsr >> 28) & 7);
        for (; room > 0 && out < n; room--, out++) w8(SPI_TXD, tx ? tx[out] : 0);
        uint64_t dt = now_us() - t0;
        if (out >= n && dt >= 2 * least + 20 && a7_drained()) { ends.drained++; a7_dirty = 1; return 0; }
        if (dt > 3 * least + 5000) { st.errors++; a7_dirty = 1; return -1; }
    }
    ends.done++;
    return 0;
}

static int spi_pio(const uint8_t *tx, uint8_t *rx, int n, int sdm) {
    if (bitbang) { bb_xfer(tx, rx, n); return 0; }
    // SPI3 has never read a thing back on the 4 Pro, while the same pins by hand do: so reads go by hand
    if (rx && g_plat == PLAT_A733 && !spi3_reads) { bb_pins(1); bb_xfer(tx, rx, n); bb_pins(0); return 0; }
    if (g_plat == PLAT_A733) return a7_pio(tx, rx, n);
    w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
    w32(SPI_ISR, ~0u);
    uint32_t t = TCR_SS_OWNER | TCR_SS_LEVEL | (rx ? 0 : TCR_DHB) | (sdm ? TCR_SDM : 0);
    w32(SPI_TCR, t);
    spi_counts(n);
    for (int i = 0; i < n; i++) w8(SPI_TXD, tx ? tx[i] : 0);
    w32(SPI_TCR, t | TCR_XCH);
    uint64_t t0 = now_us();
    while (!spi_done()) if (now_us() - t0 > 5000) { st.errors++; return -1; }
    ends.done++;
    if (rx) for (int i = 0; i < n; i++) rx[i] = r8(SPI_RXD);
    return 0;
}

static void cmd(uint8_t c, const uint8_t *p, int n) {
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    spi_pio(&c, 0, 1, 0);
    pin_set(P_DC, 1);
    while (n > 0) { int k = n > 64 ? 64 : n; spi_pio(p, 0, k, 0); p += k; n -= k; }
    pin_set(P_CS, 1);
}
static void cmd0(uint8_t c) { cmd(c, 0, 0); }
static void cmd1(uint8_t c, uint8_t v) { cmd(c, &v, 1); }

static void rddpm(uint8_t out[2]) {
    uint8_t tx[3] = { 0x0A, 0, 0 }, rx[3] = { 0 };
    spi_speed(6000000);
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    spi_pio(tx, rx, 3, 1);
    pin_set(P_CS, 1);
    pin_set(P_DC, 1);
    spi_speed(0);
    out[0] = rx[1];
    out[1] = (uint8_t)((((uint32_t)rx[1] << 8 | rx[2]) >> 7) & 0xFF);
}

// RDID4: a dummy bit, then 00 77 96 from an ST7796S or 00 94 88 from an ILI9488
static int read_chip(void) {
    uint8_t tx[6] = { 0xD3 }, rx[6] = { 0 };
    spi_speed(6000000);
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    spi_pio(tx, rx, 6, 1);
    pin_set(P_CS, 1);
    pin_set(P_DC, 1);
    spi_speed(0);
    uint64_t v = 0;
    for (int i = 1; i < 6; i++) v = v << 8 | rx[i];
    memcpy(chip_id, rx + 1, 3);
    for (int sh = 0; sh <= 24; sh++) {
        uint32_t id = (uint32_t)(v >> sh) & 0xFFFF;
        if (id == 0x7796) return 1;
        if (id == 0x9488) return 2;
    }
    return 0;
}

static uint8_t madctl(void) {
    if (cfg.madctl) return cfg.madctl;
    return (uint8_t)((cfg.flip ? 0xE0 : 0x20) | (cfg.rgb ? 0 : 0x08));
}

static void window(int x, int y, int w, int h) {
    uint8_t c[4] = { (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)((x + w - 1) >> 8), (uint8_t)(x + w - 1) };
    uint8_t r[4] = { (uint8_t)(y >> 8), (uint8_t)y, (uint8_t)((y + h - 1) >> 8), (uint8_t)(y + h - 1) };
    cmd(0x2A, c, 4);
    cmd(0x2B, r, 4);
}

static const uint8_t init_seq[] = {
    0xF0, 1, 0xC3,
    0xF0, 1, 0x96,
    0x3A, 1, 0x55,
    0xB4, 1, 0x01,
    0xB6, 3, 0x80, 0x02, 0x3B,
    0xE8, 8, 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33,
    0xC1, 1, 0x06,
    0xC2, 1, 0xA7,
    0xC5, 1, 0x18,
    0xE0, 14, 0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B,
    0xE1, 14, 0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B,
    0xF0, 1, 0x3C,
    0xF0, 1, 0x69,
};

static const uint8_t init_ili[] = {
    0xE0, 15, 0x00, 0x03, 0x09, 0x08, 0x16, 0x0A, 0x3F, 0x78, 0x4C, 0x09, 0x0A, 0x08, 0x16, 0x1A, 0x0F,
    0xE1, 15, 0x00, 0x16, 0x19, 0x03, 0x0F, 0x05, 0x32, 0x45, 0x46, 0x04, 0x0E, 0x0D, 0x35, 0x37, 0x0F,
    0xC0, 2, 0x17, 0x15,
    0xC1, 1, 0x41,
    0xC5, 3, 0x00, 0x12, 0x80,
    0x3A, 1, 0x66,
    0xB0, 1, 0x00,
    0xB1, 1, 0xA0,
    0xB4, 1, 0x02,
    0xB6, 3, 0x02, 0x02, 0x3B,
    0xB7, 1, 0xC6,
    0xF7, 4, 0xA9, 0x51, 0x2C, 0x82,
};

// Both chips take 18-bit pixels over SPI, so a panel that never said who it is gets those
static const uint8_t init_any[] = { 0x3A, 1, 0x66 };

enum { CHIP_ANY, CHIP_ST7796S, CHIP_ILI9488 };
static int chip = CHIP_ST7796S;
static const char *chip_name(void) { return chip == CHIP_ILI9488 ? "ILI9488" : chip == CHIP_ST7796S ? "ST7796S" : "panel"; }

static void panel_settings(void) {
    const uint8_t *seq = chip == CHIP_ILI9488 ? init_ili : chip == CHIP_ANY ? init_any : init_seq;
    unsigned len = chip == CHIP_ILI9488 ? sizeof init_ili : chip == CHIP_ANY ? sizeof init_any : sizeof init_seq;
    bpp = chip == CHIP_ST7796S ? 2 : 3;
    for (unsigned i = 0; i < len; i += 2u + seq[i + 1])
        cmd(seq[i], &seq[i + 2], seq[i + 1]);
    cmd1(0x36, madctl());
    cmd0(cfg.inv ? 0x21 : 0x20);
}

static void light(int on) {
    if (on) { cmd0(0x29); pin_set(P_BL, 1); }
    else { pin_set(P_BL, 0); cmd0(0x28); }
    lit = on;
}

// The header's banks run at 1.8 or 3.3 V, and the A733 knows which: a set bit is 1.8 V
static void bank_power(void) {
    kprintf("[lcd] pin power regs: pio 40 %08x 44 %08x 48 %08x 4c %08x 70 %08x, r_pio 340 %08x 344 %08x 348 %08x\n",
            r32(0x02000040u), r32(0x02000044u), r32(0x02000048u), r32(0x0200004Cu), r32(0x02000070u),
            r32(0x07025340u), r32(0x07025344u), r32(0x07025348u));
}

static void hw_setup(void) {
    if (hw) return;
    if (g_plat == PLAT_A733) {
        clr32(A7_CCU + 0x0F24, (1u << 16) | 1u);
        spi_clock_setup();
        set32(A7_CCU + 0x0F24, 1u << 16); set32(A7_CCU + 0x0F24, 1u);
        bank_power();
        use_pio = 1;   // no DMA driver for the A733 yet
    } else {
        set32(CCU + 0x70C, 1u << 16); set32(CCU + 0x70C, 1u);
        set32(CCU + 0x804, 1u);
        w32(DMA_GATE, 4);
        clr32(CCU + 0x96C, (1u << 17) | (1u << 1));
        spi_clock_setup();
        set32(CCU + 0x96C, 1u << 17); set32(CCU + 0x96C, 1u << 1);
    }
    delay_us(10);

    pin_func(P_SCK, spi_func); pin_func(P_MOSI, spi_func); pin_func(P_MISO, spi_func);
    pin_pull(P_MISO, 1);
    // the A733's level 3 is its strongest (40 mA): sharper edges for the clock over loose wires
    pin_drive(P_SCK, g_plat == PLAT_A733 ? 3 : 2); pin_drive(P_MOSI, g_plat == PLAT_A733 ? 3 : 2);
    pin_drive(P_CS, 2); pin_drive(P_DC, 2);
    pin_out(P_CS, 1); pin_out(P_TCS, 1); pin_out(P_DC, 1);
    if (g_plat == PLAT_A733) rst_set(1); else pin_out(P_RST, 1);
    pin_out(P_BL, 0);

    w32(SPI_GCR, GCR_SRST);
    for (int i = 0; i < 1000 && (r32(SPI_GCR) & GCR_SRST); i++) delay_us(1);
    w32(SPI_GCR, GCR_EN | GCR_MASTER | GCR_TP);
    w32(SPI_IER, ISR_TC);
    w32(SPI_TCR, TCR_SS_OWNER | TCR_SS_LEVEL);
    w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
    if (g_plat == PLAT_A733) {
        w32(SPI_CCR, 0);   // if the old divider is still in there, it divides by 1
        // The books say 128. Stuff it without starting and see where it stops counting.
        for (int i = 0; i < 255; i++) w8(SPI_TXD, 0);
        uint32_t fsr = r32(SPI_FSR), isr = r32(SPI_ISR);
        int held = (int)((fsr >> 16) & 0xFF) + (int)((fsr >> 28) & 7);
        fifo = held >= 16 && held <= 128 ? held : 32;
        w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
        w32(SPI_ISR, ~0u);
        kprintf("[lcd] SPI3's FIFO holds %d bytes (FSR %08x, overflow %s), so bursts top up %d at a time\n",
                held, fsr, isr & (1u << 10) ? "flagged" : "not flagged", fifo);
    }
    spi_speed(0);
    hw = 1;
}

static void hw_release(void) {
    if (!hw) return;
    const gpio_t pins[] = { P_SCK, P_MOSI, P_MISO, P_CS, P_DC, P_RST, P_BL, P_TCS };
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; i++) pin_func(pins[i], g_plat == PLAT_A733 ? 0xF : 7);
    pin_pull(P_MISO, 0);
    if (g_plat == PLAT_A733) clr32(A7_CCU + 0x0F24, 1u);
    else clr32(CCU + 0x96C, 1u << 1);
    hw = 0;
}

static int probe(int force) {
    pin_set(P_CS, 1);
    rst_set(0); delay_us(50); rst_set(1);
    delay_ms(5);
    cmd0(0x01);
    uint64_t t = now_ms();
    delay_ms(8);
    rddpm(probe_a);
    int nothing = (probe_a[0] == 0xFF && probe_a[1] == 0xFF) || (probe_a[0] == 0 && probe_a[1] == 0);
    if (nothing && !force) return 0;
    while (now_ms() - t < 125) delay_ms(1);
    cmd0(0x11);
    delay_ms(8);
    rddpm(probe_b);
    for (int k = 0; k < 2; k++)
        if (!(probe_a[k] & 0x10) && (probe_b[k] & 0x10) && probe_b[k] != 0xFF) return 1;
    return 0;
}

static struct { int down, on, off, x, y, u, v, z, ok; uint64_t last; } tp;
static int touch_read(int *u, int *v, int *z) {
    static const uint8_t tx[19] = { 0xB1, 0, 0xC1, 0, 0x91, 0, 0x91, 0, 0xD1, 0, 0x91, 0, 0xD1, 0, 0x91, 0, 0xD0, 0, 0 };
    uint8_t rx[19];
    spi_speed(2000000);
    pin_set(P_TCS, 0);
    int r = spi_pio(tx, rx, 19, 1);
    pin_set(P_TCS, 1);
    spi_speed(0);
    if (r) return 0;
    int w[9], any = 0;
    for (int i = 0; i < 9; i++) {
        uint16_t x = (uint16_t)(rx[1 + 2 * i] << 8 | rx[2 + 2 * i]);
        if (x & 0x8007) return 0;
        w[i] = x >> 3;
        any |= w[i];
    }
    if (!any) return 0;
    int a = w[3], b = w[5], c = w[7];
    int d0 = abs(a - b), d1 = abs(a - c), d2 = abs(b - c);
    *u = d0 <= d1 && d0 <= d2 ? (a + b) / 2 : d1 <= d2 ? (a + c) / 2 : (b + c) / 2;
    a = w[4]; b = w[6]; c = w[8];
    d0 = abs(a - b); d1 = abs(a - c); d2 = abs(b - c);
    *v = d0 <= d1 && d0 <= d2 ? (a + b) / 2 : d1 <= d2 ? (a + c) / 2 : (b + c) / 2;
    *z = w[0] + 4095 - w[1];
    return 1;
}

static int touch_probe(void) {
    int u, v, z;
    for (int i = 0; i < 4; i++) { if (!touch_read(&u, &v, &z)) return 0; delay_us(200); }
    return 1;
}

static void fit(int sw, int shh, int *x, int *y, int *w, int *h) {
    if (sw <= 0 || shh <= 0) { *x = *y = 0; *w = LCD_W; *h = LCD_H; return; }
    if ((long)sw * LCD_H >= (long)shh * LCD_W) { *w = LCD_W; *h = (int)((long)shh * LCD_W / sw); }
    else { *h = LCD_H; *w = (int)((long)sw * LCD_H / shh); }
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
    *x = (LCD_W - *w) / 2; *y = (LCD_H - *h) / 2;
}

static void touch_map(int u, int v, int *sx, int *sy) {
    int rx = cfg.swap ? v : u, ry = cfg.swap ? u : v;
    int c0 = cfg.cal[0], c1 = cfg.cal[1], c2 = cfg.cal[2], c3 = cfg.cal[3];
    if (c0 == c1 || c2 == c3) { c0 = c2 = 200; c1 = c3 = 3900; }
    int px = (rx - c0) * (LCD_W - 1) / (c1 - c0), py = (ry - c2) * (LCD_H - 1) / (c3 - c2);
    if (px < 0) px = 0;
    if (px > LCD_W - 1) px = LCD_W - 1;
    if (py < 0) py = 0;
    if (py > LCD_H - 1) py = LCD_H - 1;
    if (cfg.flip) { px = LCD_W - 1 - px; py = LCD_H - 1 - py; }
    int fx, fy, fw, fh;
    fit(scr_w, scr_h, &fx, &fy, &fw, &fh);
    int x = (px - fx) * scr_w / fw, y = (py - fy) * scr_h / fh;
    *sx = x < 0 ? 0 : x >= scr_w ? scr_w - 1 : x;
    *sy = y < 0 ? 0 : y >= scr_h ? scr_h - 1 : y;
}

static const int16_t cal_px[3] = { 40, LCD_W - 41, 40 }, cal_py[3] = { 40, 40, LCD_H - 41 };
static struct { int active, step, armed, n; long su, sv; int ru[3], rv[3]; uint64_t t0; } cal;
static void send_blocking(int x, int y, int w, int h);

static void panel_fill(int x, int y, int w, int h, uint32_t rgb) {
    if (bpp == 3) {
        uint8_t *o = (uint8_t *)buf;
        for (int i = 0; i < w * h; i++, o += 3) { o[0] = (uint8_t)(rgb >> 16); o[1] = (uint8_t)(rgb >> 8); o[2] = (uint8_t)rgb; }
    } else {
        uint16_t v = (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x1F));
        uint16_t be = (uint16_t)(v >> 8 | v << 8);
        for (int i = 0; i < w * h; i++) buf[i] = be;
    }
    send_blocking(x, y, w, h);
}

static void cal_draw(void) {
    panel_fill(0, 0, LCD_W, LCD_H, 0x000000);
    int x = cal_px[cal.step], y = cal_py[cal.step];
    panel_fill(x - 12, y - 1, 25, 3, 0xFFFFFF);
    panel_fill(x - 1, y - 12, 3, 25, 0xFFFFFF);
    cal.armed = 0; cal.n = 0; cal.su = cal.sv = 0;
    cal.t0 = now_ms();
}

static void cal_end(const char *msg) {
    cal.active = 0;
    full = 1; qn = qi = 0;
    if (msg) shell_toast(msg, "the SPI screen's touch");
}

static void cal_finish(void) {
    int tx[3], ty[3];
    for (int i = 0; i < 3; i++) {
        tx[i] = cfg.flip ? LCD_W - 1 - cal_px[i] : cal_px[i];
        ty[i] = cfg.flip ? LCD_H - 1 - cal_py[i] : cal_py[i];
    }
    int swap = abs(cal.rv[1] - cal.rv[0]) > abs(cal.ru[1] - cal.ru[0]);
    int x0 = swap ? cal.rv[0] : cal.ru[0], x1 = swap ? cal.rv[1] : cal.ru[1];
    int y0 = swap ? cal.ru[0] : cal.rv[0], y2 = swap ? cal.ru[2] : cal.rv[2];
    if (abs(x1 - x0) < 300 || abs(y2 - y0) < 200) { cal_end("Calibration didn't take"); return; }
    cfg.swap = (uint8_t)swap;
    cfg.cal[0] = (int16_t)(x0 + (0 - tx[0]) * (x1 - x0) / (tx[1] - tx[0]));
    cfg.cal[1] = (int16_t)(x0 + (LCD_W - 1 - tx[0]) * (x1 - x0) / (tx[1] - tx[0]));
    cfg.cal[2] = (int16_t)(y0 + (0 - ty[0]) * (y2 - y0) / (ty[2] - ty[0]));
    cfg.cal[3] = (int16_t)(y0 + (LCD_H - 1 - ty[0]) * (y2 - y0) / (ty[2] - ty[0]));
    cfg_save();
    kprintf("[lcd] touch calibrated: swap %d, x %d..%d, y %d..%d\n", cfg.swap, cfg.cal[0], cfg.cal[1], cfg.cal[2], cfg.cal[3]);
    cal_end("Touch calibrated");
}

static void cal_feed(int pressed, int u, int v) {
    if (now_ms() - cal.t0 > 30000) { cal_end("Calibration stopped"); return; }
    if (!pressed) {
        if (!cal.armed) { cal.armed = 1; return; }
        if (cal.n < 3) { cal.n = 0; cal.su = cal.sv = 0; return; }
        cal.ru[cal.step] = (int)(cal.su / cal.n);
        cal.rv[cal.step] = (int)(cal.sv / cal.n);
        if (++cal.step == 3) cal_finish();
        else cal_draw();
        return;
    }
    if (!cal.armed) return;
    cal.su += u; cal.sv += v; cal.n++;
}

static void touch_poll(void) {
    if (!touch || now_ms() - tp.last < 15) return;
    tp.last = now_ms();
    int u = 0, v = 0, z = 0;
    tp.ok = touch_read(&u, &v, &z);
    if (tp.ok) { tp.u = u; tp.v = v; tp.z = z; }
    int pressed = tp.ok && z >= (tp.down ? 220 : 350);
    if (cal.active) { cal_feed(pressed, u, v); return; }
    if (pressed) {
        int x, y;
        touch_map(u, v, &x, &y);
        tp.off = 0;
        if (!tp.down) {
            if (++tp.on < 2) return;
            tp.down = 1; tp.x = x; tp.y = y;
        } else {
            tp.x = (tp.x * 3 + x + 2) / 4; tp.y = (tp.y * 3 + y + 2) / 4;
        }
        input_touch(tp.x, tp.y, 1, SRC_TOUCH);
        input_touch_tick();
        return;
    }
    tp.on = 0;
    if (!tp.down) return;
    if (++tp.off >= 2) { tp.down = 0; input_touch(tp.x, tp.y, 0, SRC_TOUCH); }
    else input_touch_tick();
}

static void remap(void) {
    src_w = scr_w; src_h = scr_h;
    fit(src_w, src_h, &ox, &oy, &dw, &dh);
    for (int x = 0; x < LCD_W; x++) xmap[x] = (int16_t)(x >= ox && x < ox + dw ? (x - ox) * src_w / dw : -1);
    for (int y = 0; y < LCD_H; y++) ymap[y] = (int16_t)(y >= oy && y < oy + dh ? (y - oy) * src_h / dh : -1);
}

static int map_rect(int sx, int sy, int sw, int shh, lrect_t *r) {
    int x0 = ox + (sx * dw + src_w - 1) / src_w, x1 = ox + ((sx + sw) * dw + src_w - 1) / src_w;
    int y0 = oy + (sy * dh + src_h - 1) / src_h, y1 = oy + ((sy + shh) * dh + src_h - 1) / src_h;
    if (x1 > ox + dw) x1 = ox + dw;
    if (y1 > oy + dh) y1 = oy + dh;
    if (x1 <= x0 || y1 <= y0) return 0;
    r->x = (int16_t)x0; r->y = (int16_t)y0; r->w = (int16_t)(x1 - x0); r->h = (int16_t)(y1 - y0);
    return 1;
}

static void collect(void) {
    qn = qi = 0;
    batch_full = 0;
    if (!g_front || !g_tile_gen || !scr_w || !scr_h) return;
    if (scr_w != src_w || scr_h != src_h) { remap(); full = 1; }
    if (!full && sent_gen == g_front_gen) return;
    uint32_t gen = g_front_gen;
    if (full) {
        q[qn++] = (lrect_t){ 0, 0, LCD_W, LCD_H };
        batch_full = 1;
    } else for (int ty = 0; ty < scr_th; ty++) {
        const uint32_t *tg = g_tile_gen + ty * scr_tw;
        int lo = -1, hi = -1;
        for (int tx = 0; tx < scr_tw; tx++) if ((int32_t)(tg[tx] - sent_gen) > 0) { if (lo < 0) lo = tx; hi = tx; }
        if (lo < 0) continue;
        int sx = lo * SCR_TILE, sy = ty * SCR_TILE;
        int sx1 = (hi + 1) * SCR_TILE < scr_w ? (hi + 1) * SCR_TILE : scr_w;
        int sy1 = sy + SCR_TILE < scr_h ? sy + SCR_TILE : scr_h;
        lrect_t r;
        if (!map_rect(sx, sy, sx1 - sx, sy1 - sy, &r)) continue;
        if (qn) {
            lrect_t *p = &q[qn - 1];
            if (p->y + p->h == r.y) {
                int ux = p->x < r.x ? p->x : r.x;
                int ux1 = p->x + p->w > r.x + r.w ? p->x + p->w : r.x + r.w;
                long ua = (long)(ux1 - ux) * (p->h + r.h), sa = (long)p->w * p->h + (long)r.w * r.h;
                if (ua * 4 <= sa * 5 || qn == QMAX) {
                    p->x = (int16_t)ux; p->w = (int16_t)(ux1 - ux); p->h = (int16_t)(p->h + r.h);
                    continue;
                }
            }
            if (qn == QMAX) {
                int ux = p->x < r.x ? p->x : r.x, uy = p->y;
                int ux1 = p->x + p->w > r.x + r.w ? p->x + p->w : r.x + r.w;
                p->x = (int16_t)ux; p->w = (int16_t)(ux1 - ux); p->h = (int16_t)(r.y + r.h - uy);
                continue;
            }
        }
        q[qn++] = r;
    }
    sent_gen = gen;
    full = 0;
}

static inline uint16_t px565(uint32_t p) {
    uint32_t v = ((p >> 8) & 0xF800) | ((p >> 5) & 0x07E0) | ((p >> 3) & 0x001F);
    return (uint16_t)(v >> 8 | v << 8);
}

static void convert3(const lrect_t *r) {
    uint8_t *o = (uint8_t *)buf;
    for (int y = r->y; y < r->y + r->h; y++) {
        int sy = ymap[y];
        if (sy < 0) { memset(o, 0, (size_t)r->w * 3); o += r->w * 3; continue; }
        const uint32_t *s = g_front + (size_t)sy * scr_w;
        for (int x = r->x; x < r->x + r->w; x++, o += 3) {
            int sx = xmap[x];
            uint32_t p = sx < 0 ? 0 : s[sx];
            o[0] = (uint8_t)(p >> 16); o[1] = (uint8_t)(p >> 8); o[2] = (uint8_t)p;
        }
    }
}

static void convert(const lrect_t *r) {
    if (bpp == 3) { convert3(r); return; }
    uint16_t *o = buf;
    int ident = src_w == LCD_W && src_h == LCD_H;
    for (int y = r->y; y < r->y + r->h; y++) {
        int sy = ymap[y];
        if (sy < 0) { memset(o, 0, (size_t)r->w * 2); o += r->w; continue; }
        const uint32_t *s = g_front + (size_t)sy * scr_w;
        if (ident) {
            s += r->x;
            for (int i = 0; i < r->w; i++) o[i] = px565(s[i]);
            o += r->w;
        } else for (int x = r->x; x < r->x + r->w; x++) {
            int sx = xmap[x];
            *o++ = sx < 0 ? 0 : px565(s[sx]);
        }
    }
}

static void clean(const void *p, size_t n) {
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)63; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static void start(int x, int y, int w, int h) {
    int n = w * h;
    if (bpp == 2 && (n & 1)) buf[n++] = buf[0];
    xfer_bytes = n * bpp;
    window(x, y, w, h);
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    uint8_t c = 0x2C;
    spi_pio(&c, 0, 1, 0);
    pin_set(P_DC, 1);
    xfer_t0 = xfer_moved = now_us();
    st.rects++;
    st.bytes += (uint64_t)xfer_bytes;
    if (bitbang) { xfer_off = 0; xfer = X_BB; return; }
    // The A733 sends a millisecond of pixels per go, topped up as its FIFO empties
    if (g_plat == PLAT_A733) { xfer_off = 0; xfer = X_BURSTS; return; }
    w32(SPI_ISR, ~0u);
    w32(SPI_TCR, TCR_SS_OWNER | TCR_SS_LEVEL | TCR_DHB);
    spi_counts(xfer_bytes);
    if (!use_pio) {
        clean(buf, (size_t)xfer_bytes);
        desc[0] = DRQ_DRAM | (2u << 6) | (0u << 8) | (2u << 9)
                | ((uint32_t)DRQ_SPI1 << 16) | (2u << 22) | (1u << 24) | (2u << 25);
        desc[1] = (uint32_t)(uintptr_t)buf;
        desc[2] = SPI_TXD;
        desc[3] = (uint32_t)xfer_bytes;
        desc[4] = 8;
        desc[5] = DMA_LAST;
        clean(desc, 24);
        w32(DMA_EN, 0);
        w32(DMA_PEND0, 0xFu << (DMA_CH * 4));
        w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
        w32(SPI_FCR, FCR_TF_DRQ | FCR_LEVELS);
        w32(DMA_DESC, (uint32_t)(uintptr_t)desc);
        w32(DMA_EN, 1);
        xfer = X_DMA;
    } else {
        w32(SPI_FCR, FCR_TF_RST | FCR_RF_RST | FCR_LEVELS);
        const uint8_t *b = (const uint8_t *)buf;
        for (xfer_off = 0; xfer_off < fifo && xfer_off < xfer_bytes; xfer_off++) w8(SPI_TXD, b[xfer_off]);
        xfer = X_PIO;
    }
    w32(SPI_TCR, TCR_SS_OWNER | TCR_SS_LEVEL | TCR_DHB | TCR_XCH);
}

static void xfer_end(void) {
    if (g_plat == PLAT_H618) w32(DMA_EN, 0);
    w32(SPI_FCR, FCR_LEVELS);
    pin_set(P_CS, 1);
    st.busy_us += now_us() - xfer_t0;
    xfer = X_IDLE;
}

static int xfer_step(void) {
    if (xfer == X_IDLE) return 1;
    if (xfer == X_BB) {
        const uint8_t *b = (const uint8_t *)buf;
        uint64_t t = now_us();
        while (xfer_off < xfer_bytes && now_us() - t < 2000) {
            int k = xfer_bytes - xfer_off < 1024 ? xfer_bytes - xfer_off : 1024;
            bb_tx(b + xfer_off, k);
            xfer_off += k;
        }
        if (xfer_off < xfer_bytes) return 0;
        xfer_end();
        return 1;
    }
    if (xfer == X_BURSTS) {
        const uint8_t *b = (const uint8_t *)buf;
        uint64_t t = now_us();
        int chunk = (int)(cur_hz / 8000);
        if (chunk < fifo) chunk = fifo;
        if (chunk > 4096) chunk = 4096;
        while (xfer_off < xfer_bytes && now_us() - t < 2000) {
            int k = xfer_bytes - xfer_off < chunk ? xfer_bytes - xfer_off : chunk;
            if (spi_pio(b + xfer_off, 0, k, 0) && ++burst_fails == 50) {
                kprintf("[lcd] SPI3 keeps stalling mid-frame (%u times), so the pins go by hand\n", burst_fails);
                xfer_end();
                bb_mode(1);
                full = 1; qn = qi = 0;
                return 1;
            }
            xfer_off += k;
        }
        if (xfer_off < xfer_bytes) return 0;
        xfer_end();
        return 1;
    }
    if (xfer == X_PIO) {
        const uint8_t *b = (const uint8_t *)buf;
        uint64_t t = now_us();
        while (xfer_off < xfer_bytes && now_us() - t < 2000) {
            uint32_t fsr = r32(SPI_FSR);
            int room = fifo - (int)((fsr >> 16) & 0xFF) - (int)((fsr >> 28) & 7);
            if (room > 0) xfer_moved = now_us();
            while (room-- > 0 && xfer_off < xfer_bytes) w8(SPI_TXD, b[xfer_off++]);
        }
        if (xfer_off >= xfer_bytes && spi_done()) { ends.done++; xfer_end(); return 1; }
        if (xfer_off >= xfer_bytes && g_plat == PLAT_A733 && a7_drained()) { ends.drained++; xfer_end(); return 1; }
        if (now_us() - xfer_moved < 200000) return 0;
    } else {
        if (spi_done() && !(r32(DMA_STA) & (1u << DMA_CH))) { xfer_end(); return 1; }
        uint64_t limit = (uint64_t)xfer_bytes * 8 * 3 / (fast_hz / 1000000u) + 50000;
        if (now_us() - xfer_t0 < limit) return 0;
    }
    st.errors++;
    int dma = g_plat == PLAT_H618;
    kprintf("[lcd] a %d-byte %s transfer didn't finish (ISR %08x FSR %08x DMA %08x, %u left, sent %d)%s\n", xfer_bytes,
            xfer == X_DMA ? "DMA" : "PIO", r32(SPI_ISR), r32(SPI_FSR), dma ? r32(DMA_STA) : 0, dma ? r32(DMA_LEFT) : 0,
            xfer_off, xfer == X_DMA ? ": PIO from now on" : "");
    if (xfer == X_DMA) use_pio = 1;
    if (dma) w32(DMA_EN, 0);
    a7_dirty = 1;
    w32(SPI_GCR, GCR_EN | GCR_MASTER | GCR_TP | GCR_SRST);
    for (int i = 0; i < 1000 && (r32(SPI_GCR) & GCR_SRST); i++) delay_us(1);
    w32(SPI_GCR, GCR_EN | GCR_MASTER | GCR_TP);
    spi_speed(0);
    xfer_end();
    full = 1; qn = qi = 0;
    return 1;
}

static void quiesce(void) { while (!xfer_step()) { } }

static void send_blocking(int x, int y, int w, int h) {
    quiesce();
    start(x, y, w, h);
    quiesce();
}

static void swap_dc_rst(void) {
    gpio_t t = P_DC; P_DC = P_RST; P_RST = t;
    pin_out(P_DC, 1); rst_set(1);
}

// Eight bytes with nothing selected: does SPI3 finish, and what does MISO sit at?
static void a7_selftest(void) {
    uint8_t tx[8] = { 0 }, rx[8] = { 0 };
    uint32_t d0 = ends.done, r0 = ends.drained;
    uint64_t t0 = now_us();
    spi3_reads = 1;
    int r = spi_pio(tx, rx, 8, 1);
    spi3_reads = 0;
    kprintf("[lcd] SPI3 (version %08x) test: %s after %lu us; MISO %02x %02x %02x %02x; FSR %08x ISR %08x TCR %08x counts %x %x %x\n",
            r32(SPI), r ? "no end" : ends.done != d0 ? "said done" : ends.drained != r0 ? "all in, never said done" : "?",
            (unsigned long)(now_us() - t0), rx[0], rx[1], rx[2], rx[3], r32(SPI_FSR), r32(SPI_ISR), r32(SPI_TCR),
            r32(SPI_MBC), r32(SPI_MTC), r32(SPI_BCC));
}

// With nothing answering, the panel gets set up and filled without knowing whether it heard
static void blind_fill(const char *how, uint32_t rgb) {
    probe(1);
    chip = CHIP_ANY;
    panel_settings();
    panel_fill(0, 0, LCD_W, LCD_H, rgb);
    light(1);
    kprintf("[lcd] %s, on blind: filled it with %06x\n", how, rgb);
}

static int try_probe(const char *how) {
    int ok = probe(0);
    kprintf("[lcd] %s: RDDPM %02x %02x%s\n", how, probe_a[0], probe_a[1], ok ? ", awake after SLPOUT: it's there" : "");
    return ok;
}

// MADCTL written one way and read back the other: does what's written land as written?
static uint8_t rb_last;
static int madctl_lands(uint8_t v) {
    cmd(0x36, &v, 1);
    uint8_t tx[3] = { 0x0B, 0, 0 }, rx[3] = { 0 };
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    spi_pio(tx, rx, 3, 1);
    pin_set(P_CS, 1);
    pin_set(P_DC, 1);
    rb_last = rx[1];
    return rx[1] == v || (uint8_t)((((uint32_t)rx[1] << 8 | rx[2]) >> 7) & 0xFF) == v;
}
// Twenty-four writes in a row, every bit flipped both ways, ending on the one the panel wants
static int writes_land(void) {
    static const uint8_t v[6] = { 0x68, 0xD4, 0x1C, 0xB4, 0x48, 0x2C };
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 6; i++) if (!madctl_lands(v[i])) return 0;
    return 1;
}

// Reads by hand work, so SPI3 gets checked the same way: the quickest clock whose writes
// read back right carries the pixels. Bit by bit by hand is what drew the screen top to bottom.
static void spi3_pick(void) {
    int hand = bitbang;
    if (hand && !writes_land()) {
        kprintf("[lcd] by hand, MADCTL reads back %02x, not what was written, so SPI3 can't be checked: staying by hand\n", rb_last);
        return;
    }
    if (hand) bb_mode(0);
    char seen[320];
    int k = 0, got = -1;
    seen[0] = 0;
    for (int i = 0; i < A7_NCLK && got < 0; i++) {
        a7_fast = i;
        spi_speed(0);
        uint32_t e0 = st.errors;
        if (writes_land()) got = i;
        else if (k < (int)sizeof seen - 40)
            k += snprintf(seen + k, sizeof seen - (size_t)k, "%s%u MHz read back %02x%s", k ? ", " : "", a7_clk[i].mhz, rb_last,
                          st.errors != e0 ? " (never finished: no clock?)" : "");
    }
    if (got < 0) {
        a7_fast = A7_24MHZ;
        spi_speed(0);
        if (hand) bb_mode(1);
        kprintf("[lcd] SPI3 didn't reach the panel at any speed (%s), so %s\n", seen,
                hand ? "the pins stay worked by hand" : "it stays at 24 MHz, where SLPOUT got through");
        return;
    }
    // the fastest that passed may be just scraping by over jumper wires: one notch down if that passes too
    int fast = got;
    if (got + 1 < A7_NCLK) {
        a7_fast = got + 1;
        spi_speed(0);
        if (writes_land()) got++;
        else { a7_fast = got; spi_speed(0); }
    }
    kprintf("[lcd] SPI3 at %u MHz: what it writes reads back right%s%s%s, so the pixels go through SPI3%s\n",
            a7_clk[fast].mhz, k ? " (" : "", seen, k ? ")" : "", got != fast ? "" : " (nothing slower passed)");
    if (got != fast) kprintf("[lcd] running one notch down at %u MHz to leave some margin\n", a7_clk[got].mhz);
}

// A strip of pixels written, then read back out of the panel's memory by hand. Red and blue are
// all or nothing and green any of its 64, so they come back the same through the 18-bit store.
#define STRIP 200
static uint8_t rb_px[6];
static uint16_t strip_px(int i) {
    uint32_t g = (uint32_t)(i * 37 + 11) & 63;
    return (uint16_t)((i & 1 ? 0xF800u : 0) | g << 5 | (i & 2 ? 0x1Fu : 0));
}
static uint8_t bits_at(const uint8_t *p, int bit) {
    int k = bit >> 3, sh = bit & 7;
    return (uint8_t)(p[k] << sh | (sh ? p[k + 1] >> (8 - sh) : 0));
}
// 0 if it didn't come back, else 1 + how many bits of dummy came first
static int rb_dc = -1;       // how RAMRD answered: DC high or low through the read
static void strip_read(uint8_t *rx, int n, int dc) {
    memset(rx, 0, (size_t)n);
    window(0, 0, STRIP, 1);
    uint8_t c = 0x2E;
    pin_set(P_CS, 0);
    pin_set(P_DC, 0);
    spi_pio(&c, 0, 1, 0);
    pin_set(P_DC, dc);
    bb_slow = 6;
    spi_pio(0, rx, n, 1);
    bb_slow = 0;
    pin_set(P_CS, 1);
    pin_set(P_DC, 1);
}
static int strip_lands(int *fmt) {
    static uint8_t rx[STRIP * 3 + 8];
    for (int i = 0; i < STRIP; i++) { uint16_t v = strip_px(i); buf[i] = (uint16_t)(v >> 8 | v << 8); }
    send_blocking(0, 0, STRIP, 1);
    int got = 0;
    for (int dc = rb_dc < 0 ? 1 : rb_dc; !got && dc >= 0 && (rb_dc < 0 || dc == rb_dc); dc--) {
        strip_read(rx, (int)sizeof rx, dc);
        for (int i = 0; i < (int)sizeof rx; i++) if (rx[i] != 0xFF && rx[i] != 0) { got = 1; break; }
        if (got && rb_dc < 0) rb_dc = dc;
    }
    memcpy(rb_px, rx, sizeof rb_px);
    for (int off = 0; off <= 24; off++)
        for (int f = 3; f >= 2; f--) {
            int ok = 1;
            for (int i = 0; i < STRIP && ok; i++) {
                uint16_t v = strip_px(i);
                if (f == 3) {
                    int b = off + i * 24;
                    ok = (bits_at(rx, b) & 0xF8) == (v & 0xF800 ? 0xF8 : 0) &&
                         (bits_at(rx, b + 8) & 0xFC) == ((v >> 5 & 63) << 2) &&
                         (bits_at(rx, b + 16) & 0xF8) == (v & 0x1F ? 0xF8 : 0);
                } else {
                    int b = off + i * 16;
                    ok = bits_at(rx, b) == (v >> 8) && bits_at(rx, b + 8) == (uint8_t)v;
                }
            }
            if (ok) { *fmt = f; return off + 1; }
        }
    return 0;
}

static uint64_t band_us(void) {
    uint64_t t0 = now_us();
    panel_fill(0, 0, LCD_W, 20, 0x000000);
    return now_us() - t0;
}

// Commands reading back right didn't stop a screen of static: so the pixels get checked too
static void pixels_check(void) {
    if (bpp != 2) return;
    int hand = bitbang, fmt = 0;
    if (!hand) bb_mode(1);
    int at = strip_lands(&fmt);
    if (!at) {
        kprintf("[lcd] pixels written by hand don't read back (%02x %02x %02x %02x %02x %02x), so there's nothing to check SPI3 against%s\n",
                rb_px[0], rb_px[1], rb_px[2], rb_px[3], rb_px[4], rb_px[5], hand ? "" : "; SPI3 it is, unchecked");
        if (!hand) bb_mode(0);
        return;
    }
    kprintf("[lcd] pixels written by hand read back (as %d-bit, after %d dummy bits)\n", fmt == 3 ? 18 : 16, at - 1);
    if (hand) return;
    bb_mode(0);
    char seen[128];
    int k = 0;
    seen[0] = 0;
    for (int i = a7_fast; i < A7_NCLK; i++) {
        a7_fast = i;
        spi_speed(0);
        if (strip_lands(&fmt)) {
            kprintf("[lcd] pixels through SPI3 at %u MHz read back right%s%s%s\n", a7_clk[i].mhz, k ? " (" : "", seen, k ? ")" : "");
            uint64_t spi_us = band_us(), hand_us;
            bb_mode(1);
            hand_us = band_us();
            int quicker = hand_us < spi_us;
            if (!quicker) bb_mode(0);
            kprintf("[lcd] 20 rows take %lu us through SPI3, %lu us by hand: %s\n", (unsigned long)spi_us,
                    (unsigned long)hand_us, quicker ? "by hand it is" : "SPI3 it is");
            return;
        }
        if (k < (int)sizeof seen - 40)
            k += snprintf(seen + k, sizeof seen - (size_t)k, "%s%u MHz came back %02x %02x %02x", k ? ", " : "",
                          a7_clk[i].mhz, rb_px[0], rb_px[1], rb_px[2]);
    }
    a7_fast = A7_24MHZ;
    spi_speed(0);
    bb_mode(1);
    kprintf("[lcd] pixels through SPI3 never read back (%s), so the pins go by hand\n", seen);
}

static int card_says_spi3(void) {
    char *d; uint32_t n;
    if (fs_read("/LCD.TXT", &d, &n)) return 0;
    int yes = 0;
    for (uint32_t i = 0; i + 4 <= n; i++)
        if ((d[i] | 0x20) == 's' && (d[i + 1] | 0x20) == 'p' && (d[i + 2] | 0x20) == 'i' && d[i + 3] == '3') yes = 1;
    kfree(d);
    return yes;
}

// How quick the pins go by hand; under ~40 ns a write the clock would outrun the panel
static void bb_speed_check(void) {
    static uint8_t junk[512];
    pin_set(P_CS, 1);   // nobody's listening
    bb_pace = 0;
    uint64_t t0 = now_us();
    bb_tx(junk, (int)sizeof junk);
    uint64_t us = now_us() - t0;
    uint32_t ns = (uint32_t)(us * 1000u / (sizeof junk * 16u));
    bb_pace = ns < 40;
    kprintf("[lcd] by hand: %u ns a pin write, about %u kbit/s%s\n", ns, ns ? 1000000u / (ns * 2u) : 0,
            bb_pace ? ", too quick for the panel so each write goes twice" : "");
}

// The 4 Pro's HDMI never lit, so there the SPI screen goes on even if nothing answers:
// plenty of these boards leave MISO unwired, and they still take pixels fine
static int bring_up(int force) {
    if (g_plat != PLAT_H618 && g_plat != PLAT_A733) return 0;
    pins_for_board();
    if (!buf) {
        buf = (uint16_t *)kmalloc((uint64_t)LCD_W * LCD_H * 3 + 64);
        uint8_t *d = (uint8_t *)kmalloc(192);
        if (!buf || !d) { kprintf("[lcd] no memory\n"); return 0; }
        desc = (uint32_t *)(((uintptr_t)d + 63) & ~(uintptr_t)63);
    }
    hw_setup();
    chip = CHIP_ST7796S;
    if (g_plat == PLAT_A733) {
        a7_selftest();
        for (int hand = 0; hand < 2 && !found; hand++) {
            if (hand) bb_mode(1);
            found = try_probe(hand ? "by hand" : "SPI3 writing, read by hand");
            if (!found) {
                swap_dc_rst();
                found = try_probe(hand ? "by hand, DC and reset swapped" : "SPI3 writing, read by hand, DC and reset swapped");
                if (found) kprintf("[lcd] DC and reset are the other way round (header pins 18 and 22), so that's how they're driven\n");
                else swap_dc_rst();
            }
        }
        // Nobody answered: MISO may just be unwired. So it's tried both ways, each in its own
        // colour, and the colour on the screen says which way reaches it: navy SPI3, green by hand.
        // By hand needs only the wires, so that's the way it stays.
        // LCD.TXT on the card saying "spi3" sends the pixels through SPI3 instead.
        if (!found) {
            force = 1;
            int spi3 = card_says_spi3();
            bb_mode(0);
            blind_fill("through SPI3", 0x1C2A44);
            if (!spi3) {
                delay_ms(1000);
                bb_mode(1);
                probe(1);
                bb_speed_check();
            } else kprintf("[lcd] LCD.TXT says spi3, so the pixels go through SPI3\n");
        }
        if (found) spi3_pick();
        int id = found ? read_chip() : 0;
        // nothing answers, but the module on this board is an ST7796S: 16-bit, a third less to send
        chip = id == 1 ? CHIP_ST7796S : id == 2 ? CHIP_ILI9488 : found ? CHIP_ANY : CHIP_ST7796S;
        if (chip == CHIP_ILI9488 && !cfg_kept) cfg.inv = 0;
    } else found = probe(force);
    if (!found && !force) {
        hw_release();
        kprintf("[lcd] no SPI screen on the header (RDDPM %02x %02x)\n", probe_a[0], probe_a[1]);
        return 0;
    }
    panel_settings();
    if (g_plat == PLAT_A733 && found) pixels_check();
    touch = touch_probe();
    up = 1; lit = 0; asleep = 0; need_on = 1; full = 1; qn = qi = 0; src_w = src_h = 0;
    memset(&tp, 0, sizeof tp);
    char how[24];
    if (bitbang) snprintf(how, sizeof how, "pins worked by hand");
    else snprintf(how, sizeof how, "SPI%d at %u MHz", g_plat == PLAT_A733 ? 3 : 1, fast_hz / 1000000u);
    kprintf("[lcd] %s %d x %d, %s, %d-bit%s (RDDPM %02x %02x -> %02x %02x, ID %02x %02x %02x)%s\n",
            chip_name(), LCD_W, LCD_H, how, bpp == 3 ? 18 : 16,
            found ? "" : g_plat == PLAT_A733 ? ", nothing answered on MISO so it's on blind" : ", turned on in Settings",
            probe_a[0], probe_a[1], probe_b[0], probe_b[1], chip_id[0], chip_id[1], chip_id[2],
            touch ? ", XPT2046 touch" : "");
    if (g_plat == PLAT_A733) {
        // a coloured panel straight away says the wiring's right, long before the desktop is drawn
        uint32_t c = found ? 0x1C2A44 : 0x1F6B3A;
        uint64_t t0 = now_us();
        panel_fill(0, 0, LCD_W, LCD_H, c);
        uint64_t us = now_us() - t0;
        kprintf("[lcd] a whole screen takes %lu ms %s (%lu kbit/s); SPI3 bursts so far: %u ended on bytes in, %u on time, %u stuck\n",
                (unsigned long)(us / 1000), bitbang ? "by hand" : "through SPI3",
                (unsigned long)(us ? (uint64_t)LCD_W * LCD_H * bpp * 8000u / us : 0), ends.done, ends.drained, st.errors);
        light(1);
        need_on = 0;
        if (!found) kprintf("[lcd] by hand, on blind: filled it with %06x\n", c);
    }
    return 1;
}

static void shut_down(void) {
    if (!up) return;
    quiesce();
    cal.active = 0;
    if (tp.down) input_touch(tp.x, tp.y, 0, SRC_TOUCH);
    pin_set(P_BL, 0);
    cmd0(0x28); cmd0(0x10);
    up = 0; lit = 0; touch = 0;
    hw_release();
}

int lcd_start(void) {
    lcd_cfg_t c;
    if (cfg_load(&c)) { cfg = c; cfg_kept = 1; }
    if (cfg.mode == 2) return 0;
    return bring_up(cfg.mode == 1);
}

int lcd_restore(void) {
    lcd_cfg_t c;
    if (!cfg_load(&c) || !memcmp(&c, &cfg, sizeof c)) return 0;
    int was = up;
    int redo = c.mode != cfg.mode || c.mhz != cfg.mhz;
    cfg = c;
    if (redo) {
        shut_down();
        if (cfg.mode != 2) bring_up(cfg.mode == 1);
    } else if (up) {
        quiesce();
        cmd1(0x36, madctl()); cmd0(cfg.inv ? 0x21 : 0x20);
        full = 1; qn = qi = 0;
    }
    return was != up;
}

int lcd_on(void) { return up; }
int lcd_lit(void) { return up && !asleep; }
int lcd_touch(void) { return up && touch; }
int lcd_mode(void) { return cfg.mode; }
int lcd_found(void) { return found; }
int lcd_flipped(void) { return cfg.flip; }
int lcd_scaled(void) { return up && (scr_w != LCD_W || scr_h != LCD_H); }

void lcd_set_mode(int m) {
    if (m < 0 || m > 2 || m == cfg.mode) return;
    cfg.mode = (uint8_t)m;
    cfg_save();
    if (m == 2) { shut_down(); return; }
    if (!up) bring_up(m == 1);
}

void lcd_set_flip(int on) {
    cfg.flip = (uint8_t)!!on;
    cfg_save();
    if (!up) return;
    quiesce();
    cmd1(0x36, madctl());
    full = 1; qn = qi = 0;
}

void lcd_calibrate(void) {
    if (!up || !touch || asleep) return;
    quiesce();
    memset(&cal, 0, sizeof cal);
    cal.active = 1;
    if (tp.down) { tp.down = 0; input_touch(tp.x, tp.y, 0, SRC_TOUCH); }
    cal_draw();
}

int lcd_sleep(void) {
    if (!up || asleep) return 0;
    quiesce();
    cal.active = 0;
    light(0);
    cmd0(0x10);
    asleep = 1; wake_at = 0;
    return 1;
}

void lcd_wake(void) {
    if (!up || !asleep) return;
    cmd0(0x11);
    asleep = 0;
    wake_at = now_ms() + 10;
    need_on = 1; full = 1; qn = qi = 0;
}

void lcd_poll(void) {
    if (!up) return;
    if (!xfer_step()) return;
    touch_poll();
    if (asleep || cal.active) return;
    if (wake_at) { if (now_ms() < wake_at) return; wake_at = 0; }
    if (hold_until) { if (now_ms() < hold_until) return; hold_until = 0; full = 1; qn = qi = 0; }
    if (qi < qn && (scr_w != src_w || scr_h != src_h)) qn = qi = 0;
    if (qi >= qn) {
        if (need_on && batch_full && qn) { light(1); need_on = 0; st.frames++; }
        else if (qn) st.frames++;
        collect();
        if (qi >= qn) return;
    }
    const lrect_t *r = &q[qi++];
    convert(r);
    start(r->x, r->y, r->w, r->h);
}

static const char *qarg(const char *q, const char *key) {
    size_t k = strlen(key);
    for (const char *p = q; p && *p; ) {
        if (!strncmp(p, key, k)) return p + k;
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

int lcd_debug(const char *path, char *out, int cap) {
    const char *q = strchr(path, '?');
    q = q ? q + 1 : "";
    const char *a;
    int changed = 0;
    if ((a = qarg(q, "mode=")))   { lcd_set_mode(atoi(a)); changed = 2; }
    if ((a = qarg(q, "flip=")))   { lcd_set_flip(atoi(a)); }
    if ((a = qarg(q, "inv=")))    { cfg.inv = (uint8_t)!!atoi(a); changed = 1; }
    if ((a = qarg(q, "rgb=")))    { cfg.rgb = (uint8_t)!!atoi(a); changed = 1; }
    if ((a = qarg(q, "madctl="))) { cfg.madctl = (uint8_t)strtoul(a, 0, 16); changed = 1; }
    if ((a = qarg(q, "pio=")))    { quiesce(); use_pio = g_plat == PLAT_A733 || !!atoi(a); }
    if ((a = qarg(q, "bb=")) && up) { quiesce(); bb_mode(!!atoi(a)); full = 1; qn = qi = 0; }
    if ((a = qarg(q, "chip=")) && up) { quiesce(); chip = atoi(a) % 3; panel_settings(); full = 1; qn = qi = 0; }
    if ((a = qarg(q, "mhz=")) && atoi(a) >= 10 && atoi(a) <= 50) {
        cfg.mhz = (uint8_t)atoi(a);
        cfg_save();
        if (hw) { quiesce(); spi_clock_setup(); spi_speed(0); }
    }
    if ((a = qarg(q, "cal="))) {
        int v[5] = { 0 }, n = 0;
        for (const char *p = a; n < 5 && p; n++) { v[n] = atoi(p); p = strchr(p, ','); if (p) p++; }
        if (n >= 4) { for (int i = 0; i < 4; i++) cfg.cal[i] = (int16_t)v[i]; cfg.swap = (uint8_t)(n == 5 && v[4]); cfg_save(); }
    } else if (!strcmp(q, "cal")) lcd_calibrate();
    if (changed == 1) {
        cfg_save();
        if (up) { quiesce(); cmd1(0x36, madctl()); cmd0(cfg.inv ? 0x21 : 0x20); full = 1; qn = qi = 0; }
    }
    if (changed == 2) { void display_lcd_changed(void); display_lcd_changed(); }
    if ((a = qarg(q, "fill=")) && up && !asleep) {
        panel_fill(0, 0, LCD_W, LCD_H, (uint32_t)strtoul(a, 0, 16));
        if (!lit) light(1);
        hold_until = now_ms() + 5000;
    }
    int n = snprintf(out, (size_t)cap,
        "SPI screen: %s, mode %s%s%s%s\n"
        "probe: RDDPM after reset %02x %02x, after SLPOUT %02x %02x (bit 4 = awake)\n"
        "%s on SPI%d: module %u Hz, pixels at %u Hz, %d-bit, %s; MADCTL %02x%s, inversion %s; ID %02x %02x %02x\n"
        "sent: %u rects, %u frames, %lu KiB, %lu ms busy, %u errors; bursts said done %u, drained %u\n"
        "screen %d x %d shown at %d,%d %d x %d on the panel\n",
        up ? "on" : "off", cfg.mode == 0 ? "Automatic" : cfg.mode == 1 ? "On" : "Off",
        found ? ", found" : "", asleep ? ", asleep" : lit ? ", lit" : "", cal.active ? ", calibrating" : "",
        probe_a[0], probe_a[1], probe_b[0], probe_b[1],
        chip_name(), g_plat == PLAT_A733 ? 3 : 1, mod_hz, fast_hz, bpp == 3 ? 18 : 16, bitbang ? "by hand" : use_pio ? "PIO" : "DMA",
        madctl(), cfg.madctl ? " (set by hand)" : "", cfg.inv ? "on" : "off", chip_id[0], chip_id[1], chip_id[2],
        st.rects, st.frames, (unsigned long)(st.bytes >> 10), (unsigned long)(st.busy_us / 1000), st.errors, ends.done, ends.drained,
        scr_w, scr_h, ox, oy, dw, dh);
    if (n < cap)
        n += snprintf(out + n, (size_t)(cap - n),
            "touch: %s; raw u %d v %d z %d (%s), %s; cal x %d..%d y %d..%d swap %d\n"
            "set: ?mode=0|1|2 ?flip=0|1 ?inv=0|1 ?rgb=0|1 ?madctl=HEX ?mhz=10..50 ?pio=0|1 ?bb=0|1 ?chip=0|1|2 (any, ST7796S, ILI9488) ?fill=RRGGBB ?cal ?cal=xl,xr,yt,yb,swap\n",
            touch ? "XPT2046" : "none", tp.u, tp.v, tp.z, tp.ok ? "answered" : "no answer", tp.down ? "down" : "up",
            cfg.cal[0], cfg.cal[1], cfg.cal[2], cfg.cal[3], cfg.swap);
    return n;
}
