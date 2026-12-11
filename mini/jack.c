#include <stdint.h>
#include "mini.h"
#include "sound.h"
#include "kprintf.h"
#include "stdio.h"
#include "string.h"
#include "stdlib.h"

// The Orange Pi 4 Pro's 3.5 mm jack: an Everest ES8389 on TWI7 (PJ22 clock, PJ23 data), fed
// 16-bit stereo by the A733's I2S4 on PK0-PK4, the A733 driving every clock. Register recipes
// from Orange Pi's 6.6 BSP and Everest's own es8389 driver; the codec is the slave here.

#define CCU   0x02002000u
#define DMAC  0x04601000u
#define I2S   0x02536000u

#define PLL_A0      (CCU + 0x260)   // pll-audio0-4x: 90.3168 MHz, the 44.1 kHz family
#define PLL_A0_PAT0 (CCU + 0x268)
#define PLL_A0_PAT1 (CCU + 0x26C)
#define PLL_A1      (CCU + 0x280)   // pll-audio1: 3072 MHz, /5 = 614.4 MHz for 48 kHz
#define PLL_A1_PAT0 (CCU + 0x288)
#define PLL_A1_PAT1 (CCU + 0x28C)
#define I2S4_CLK    (CCU + 0x1240)
#define I2S4_BGR    (CCU + 0x124C)
#define DMA_BGR     (CCU + 0x0704)
#define MBUS_GATE   0x05E4
#define MBUS_KEY    0x00040302u

#define I_CTL    (I2S + 0x00)
#define I_FMT0   (I2S + 0x04)
#define I_FMT1   (I2S + 0x08)
#define I_ISTA   (I2S + 0x0C)
#define I_FCTL   (I2S + 0x14)
#define I_FSTA   (I2S + 0x18)
#define I_INT    (I2S + 0x1C)
#define I_TXFIFO (I2S + 0x20)
#define I_CLKD   (I2S + 0x24)
#define I_TXCNT  (I2S + 0x28)
#define I_CHCFG  (I2S + 0x30)
#define I_TX0SEL (I2S + 0x34)
#define I_TX0MAP0 (I2S + 0x44)
#define I_TX0MAP1 (I2S + 0x48)

// The A733's DMA ("v106"): the H6 layout, with each channel's IRQ bits inside its own block
// and address bits 32-34 tucked into the descriptor's para word.
#define CH        4
#define DCH(r)    (DMAC + 0x100 + CH * 0x40 + (r))
#define DRQ_DRAM  0
#define DRQ_I2S4  7

#define BANK_J 9
#define BANK_K 10
#define SCL 22
#define SDA 23

static struct {
    int up, addr, ready, rate, on;
    uint8_t id0, id1, state;
    uint32_t *desc;
    int naks;
} J;

// I2C by hand: high = let go (the pull-up does it), low = drive it. Like the PMIC's.
static void line(int pin, int high) {
    if (high) a733_pin_func(BANK_J, pin, 0);
    else board_gpio_out(BANK_J, pin, 0);
    delay_us(4);
}
static void clock_up(void) {
    line(SCL, 1);
    for (int i = 0; i < 100 && !a733_pin_get(BANK_J, SCL); i++) delay_us(5);
}
static void start(void) { line(SDA, 1); clock_up(); line(SDA, 0); line(SCL, 0); }
static void stop(void)  { line(SDA, 0); clock_up(); line(SDA, 1); }
static int put(uint8_t b) {
    for (int i = 7; i >= 0; i--) { line(SDA, (b >> i) & 1); clock_up(); line(SCL, 0); }
    line(SDA, 1);
    clock_up();
    int ack = !a733_pin_get(BANK_J, SDA);
    line(SCL, 0);
    return ack;
}
static uint8_t get(void) {
    uint8_t v = 0;
    line(SDA, 1);
    for (int i = 0; i < 8; i++) { clock_up(); v = (uint8_t)(v << 1 | a733_pin_get(BANK_J, SDA)); line(SCL, 0); }
    clock_up(); line(SCL, 0);
    return v;
}

static int wr(uint8_t reg, uint8_t v) {
    start();
    int ok = put((uint8_t)(J.addr << 1)) && put(reg) && put(v);
    stop();
    if (!ok) J.naks++;
    return ok ? 0 : -1;
}
static int rd(uint8_t reg) {
    start();
    int ok = put((uint8_t)(J.addr << 1)) && put(reg);
    uint8_t v = 0;
    if (ok) { start(); ok = put((uint8_t)(J.addr << 1 | 1)); if (ok) v = get(); }
    stop();
    if (!ok) J.naks++;
    return ok ? v : -1;
}
static void upd(uint8_t reg, uint8_t mask, uint8_t v) {
    int o = rd(reg);
    if (o >= 0) wr(reg, (uint8_t)((o & ~mask) | (v & mask)));
}

static int probe(int addr) {
    start();
    int ok = put((uint8_t)(addr << 1));
    stop();
    return ok;
}

// Everest's power-on table, minus the mic and TDM bits nobody asked for.
static const uint8_t init_regs[][2] = {
    { 0xF3, 0x00 }, { 0x00, 0x7E }, { 0xF3, 0x38 }, { 0x24, 0x64 }, { 0x25, 0x04 }, { 0x45, 0x03 },
    { 0x60, 0x2A }, { 0x61, 0xC9 }, { 0x62, 0x4F }, { 0x63, 0x06 }, { 0x6B, 0x00 }, { 0x6D, 0x28 },
    { 0x6E, 0xAA }, { 0x6F, 0x66 }, { 0x70, 0x99 }, { 0x23, 0x20 }, { 0x72, 0x10 }, { 0x73, 0x10 },
    { 0x10, 0xC4 }, { 0x01, 0x08 }, { 0xF1, 0x00 }, { 0x12, 0x01 }, { 0x13, 0x01 }, { 0x14, 0x01 },
    { 0x15, 0x01 }, { 0x16, 0x35 }, { 0x17, 0x09 }, { 0x18, 0x91 }, { 0x19, 0x28 }, { 0x1A, 0x01 },
    { 0x1B, 0x01 }, { 0x1C, 0x11 }, { 0xF0, 0x12 }, { 0x02, 0x00 }, { 0x04, 0x00 }, { 0x05, 0x10 },
    { 0x06, 0x00 }, { 0x07, 0xC0 }, { 0x08, 0x00 }, { 0x09, 0xC0 }, { 0x0A, 0x80 }, { 0x0B, 0x04 },
    { 0x0C, 0x01 }, { 0x0D, 0x00 }, { 0x0F, 0x00 }, { 0x21, 0x1F }, { 0x22, 0x7F }, { 0x2F, 0xC0 },
    { 0x30, 0xF4 }, { 0x41, 0x7F }, { 0x42, 0x7F }, { 0x43, 0x10 }, { 0x49, 0x0F }, { 0x4C, 0xC0 },
    { 0x00, 0x00 }, { 0x03, 0xC1 }, { 0x00, 0x01 }, { 0x4D, 0x02 },
};

// Clock dividers for MCLK = 256 x rate, which is all Mini uses (Everest's rows for 11.2896 MHz at
// 44.1k and 12.288 MHz at 48k are the same bytes). Registers 04 05 06 07 08 09 0A 0F 11 21 22 26
// 30 41 42 43 F0 F1 16 18 19.
static const uint8_t coeff[21][2] = {
    { 0x04, 0x01 }, { 0x05, 0x41 }, { 0x06, 0x04 }, { 0x07, 0xD0 }, { 0x08, 0x10 }, { 0x09, 0xD1 }, { 0x0A, 0x80 },
    { 0x0F, 0x40 }, { 0x11, 0x00 }, { 0x21, 0x1F }, { 0x22, 0x7F }, { 0x26, 0xBF }, { 0x30, 0xC0 }, { 0x41, 0x7F },
    { 0x42, 0x7F }, { 0x43, 0x00 }, { 0xF0, 0x12 }, { 0xF1, 0x00 }, { 0x16, 0x35 }, { 0x18, 0x91 }, { 0x19, 0x28 },
};

static void codec_clocks(void) {
    for (int i = 0; i < 21; i++) {
        uint8_t r = coeff[i][0], v = coeff[i][1];
        if (r == 0x0F || r == 0x30) upd(r, 0xC0, v);
        else if (r == 0x43) upd(r, 0x81, v);
        else if (r == 0xF0) upd(r, 0x73, v);
        else wr(r, v);
    }
}

static void codec_awake(void) {
    wr(0x69, 0x23); wr(0x61, 0xD9); wr(0x64, 0x8F); wr(0x10, 0xE4);
    wr(0x00, 0x01); wr(0x03, 0xC3); wr(0x24, 0x6A);
    delay_ms(70);
    wr(0x4D, 0x00); wr(0x64, 0x8F);
}

static void codec_doze(void) {
    wr(0x24, 0x64); wr(0x10, 0xD4);
    delay_ms(100);
    wr(0x61, 0x59); wr(0x64, 0x8F); wr(0x03, 0x00); wr(0x00, 0x3E); wr(0x64, 0x8F);
}

static void codec_go(int rate) {
    if (!J.ready) {
        for (unsigned i = 0; i < sizeof init_regs / sizeof init_regs[0]; i++) wr(init_regs[i][0], init_regs[i][1]);
        upd(0x20, 0x03, 0x03);
        upd(0x40, 0x03, 0x03);
        codec_doze();   // where ALSA parks it before the first stream
        J.ready = 1;
    } else if (rate != J.rate) codec_doze();
    if (rate != J.rate || !J.on) {
        upd(0x20, 0x1C, 0x00); upd(0x40, 0x1C, 0x00);   // I2S
        upd(0x20, 0xE0, 0x60); upd(0x40, 0xE0, 0x60);   // 16 bits
        codec_clocks();
        wr(0x46, 0xBF); wr(0x47, 0xBF);                 // DAC at 0 dB: Mini does the volume
        codec_awake();
        J.rate = rate;
        J.on = 1;
    }
    upd(0x40, 0x03, 0x00);
    delay_ms(15);
    int st = rd(0xF1);
    J.state = (uint8_t)(st & 0x1F);
    if (st >= 0 && J.state != 13) {   // Everest's driver kicks it like this when it sulks
        wr(0x69, 0x23); wr(0x61, 0xF9); wr(0x64, 0x8F); wr(0x10, 0xE4);
        wr(0x00, 0x01); wr(0x03, 0xC3); wr(0x4D, 0x00);
        delay_ms(15);
        st = rd(0xF1);
        kprintf("[jack] codec state %u, kicked, now %d\n", J.state, st >= 0 ? st & 0x1F : -1);
        J.state = (uint8_t)(st & 0x1F);
    }
}

static int pll_wait(uintptr_t reg) {
    clr32(reg, 1u << 29); set32(reg, 1u << 29);
    for (int i = 0; i < 400; i++) {
        if (r32(reg) & (1u << 28)) { set32(reg, 1u << 27); return 0; }
        delay_us(50);
    }
    kprintf("[jack] audio PLL %08x didn't lock\n", r32(reg));
    return -1;
}

// The audio PLLs run straight off the crystal, not off pll-ref as Allwinner's clock tree says (a
// stopwatch on the 4 Pro disagreed by 26/24). The crystal is whatever pll-ref multiplies to 24 MHz.
static uint32_t xtal_hz(void) {
    uint32_t v = r32(CCU), n = ((v >> 8) & 0xFF) + 1, m = ((v >> 16) & 0x7F) + 1;
    if (!(v >> 31) || n == m) return 24000000;
    return (uint32_t)(24000000ull * m / n);
}

// Set a PLL to xtal x (N + frac), the fraction through the sigma-delta: pattern0 holds it in
// 17 bits, pattern1 has the switch. A whole N switches the sigma-delta off.
static int pll_set(uintptr_t reg, uintptr_t pat0, uintptr_t pat1, uint32_t sdm_on, uint64_t vco, uint32_t keep_mask, uint32_t keep) {
    uint32_t x = xtal_hz();
    uint32_t n = (uint32_t)(vco / x);
    uint32_t frac = (uint32_t)((((vco % x) << 17) + x / 2) / x);
    if (frac >> 17) { n++; frac = 0; }
    uint32_t pat = frac ? 0xA0020000u | frac : 0;
    uint32_t v = r32(reg);
    if ((v & (1u << 28)) && ((v >> 8) & 0xFF) == n - 1 && (v & keep_mask) == keep && r32(pat0) == pat &&
        !!(r32(pat1) & sdm_on) == !!frac)
        return 0;
    clr32(reg, 1u << 27);
    w32(pat0, pat);
    if (frac) set32(pat1, sdm_on); else clr32(pat1, sdm_on);
    w32(reg, (r32(reg) & ~((0xFFu << 8) | keep_mask)) | ((n - 1) << 8) | keep);
    set32(reg, (1u << 31) | (1u << 30));
    kprintf("[jack] audio PLL %08x: %u MHz crystal x %u + %u/131072\n", (unsigned)reg, x / 1000000, n, frac);
    return pll_wait(reg);
}

// 44.1 kHz: a 1806.336 MHz VCO / 20 = 90.3168 MHz, /4 = 22.5792 MHz.
// 48 kHz: 3072 MHz, /5 = 614.4, /25 = 24.576 MHz. MCLK is half of either, BCLK an eighth.
static int clocks(int rate) {
    if (rate == 44100) {
        if (pll_set(PLL_A0, PLL_A0_PAT0, PLL_A0_PAT1, (1u << 31) | (1u << 27), 1806336000ull, 0x7Fu << 16, 19u << 16) < 0)
            return -1;
        w32(I2S4_CLK, (1u << 31) | (0u << 24) | 3u);
    } else {
        if (pll_set(PLL_A1, PLL_A1_PAT0, PLL_A1_PAT1, 1u << 27, 3072000000ull, (7u << 16) | (7u << 20), (4u << 16) | (1u << 20)) < 0)
            return -1;
        w32(I2S4_CLK, (1u << 31) | (2u << 24) | 24u);
    }
    return 0;
}

static void clean(const void *p, size_t n) {
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)63; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t hi3(uint64_t a) { return (uint32_t)(a >> 32) & 7u; }
static uint32_t link(const void *p) { uint64_t a = (uint64_t)(uintptr_t)p; return ((uint32_t)a & ~3u) | ((uint32_t)(a >> 32) & 3u); }

static void dma_ring(const int16_t *ring, uint32_t bytes, int periods) {
    uint32_t per = bytes / (uint32_t)periods;
    uint32_t cfg = DRQ_DRAM | (2u << 6) | (1u << 9) | ((uint32_t)DRQ_I2S4 << 16) | (2u << 22) | (1u << 24) | (1u << 25);
    for (int i = 0; i < periods; i++) {
        uint32_t *e = J.desc + i * 8;
        uint64_t src = (uint64_t)(uintptr_t)ring + (uint64_t)per * (uint64_t)i;
        e[0] = cfg;
        e[1] = (uint32_t)src;
        e[2] = I_TXFIFO;
        e[3] = per;
        e[4] = 8u | (hi3(src) << 11);
        e[5] = link(J.desc + ((i + 1) % periods) * 8);
    }
    clean(J.desc, (size_t)periods * 32);
}

static void i2s_setup(void) {
    w32(I_CTL, 0);
    w32(I_FMT1, 0);
    w32(I_CTL, (1u << 4) | (1u << 17) | (1u << 18));                   // I2S, we make BCLK and LRCK
    w32(I_FMT0, (31u << 8) | (3u << 4) | 7u);                          // 32-bit slots, 16-bit samples
    w32(I_TX0SEL, (1u << 20) | (1u << 16) | 3u);                       // one bit late, slots 0 and 1
    w32(I_TX0MAP0, 0xFEDCBA98u);
    w32(I_TX0MAP1, 0x76543210u);
    w32(I_CHCFG, 1u);
    w32(I_FCTL, (0x40u << 12) | (1u << 2));
    w32(I_CLKD, (1u << 8) | (5u << 4) | 2u);                           // MCLK /2, BCLK /8
    set32(I_CTL, 1u);
    for (int i = 0; i < 10; i++) { set32(I_FCTL, 1u << 25); delay_us(100); }
    w32(I_TXCNT, 0);
    w32(I_ISTA, 0x77);
}

int jack_init(void) {
    if (g_plat != PLAT_A733) return -1;
    a733_audio_rail();
    for (int p = 0; p <= 4; p++) { a733_pin_func(BANK_K, p, 4); a733_pin_pull(BANK_K, p, 0); a733_pin_drive(BANK_K, p, 1); }
    a733_pin_pull(BANK_J, SCL, 1); a733_pin_pull(BANK_J, SDA, 1);
    line(SDA, 1);
    for (int i = 0; i < 9; i++) { line(SCL, 0); clock_up(); }
    stop();
    for (int a = 0x10; a <= 0x11 && !J.addr; a++) if (probe(a)) J.addr = a;
    if (!J.addr) {
        kprintf("[jack] no codec at 10 or 11 on TWI7 (SCL %d SDA %d): no headphone jack\n",
                a733_pin_get(BANK_J, SCL), a733_pin_get(BANK_J, SDA));
        return -1;
    }
    int a = rd(0xFD), b = rd(0xFE);
    J.id0 = (uint8_t)a; J.id1 = (uint8_t)b;
    set32(I2S4_BGR, 1u << 16); set32(I2S4_BGR, 1u);
    set32(DMA_BGR, 1u << 16); set32(DMA_BGR, 1u);
    a733_gate_on(MBUS_GATE, MBUS_KEY, 1u);
    w32(DMAC + 0x28, 4);
    J.desc = dma_alloc(16 * 32, 64);
    if (!J.desc) return -1;
    J.up = 1;
    kprintf("[jack] ES8389 at %02x (id %02x %02x) on TWI7, I2S4 out\n", J.addr, J.id0, J.id1);
    return 0;
}

int jack_start(int rate, const int16_t *ring, uint32_t bytes, int periods) {
    if (!J.up || periods > 16) return -1;
    clr32(I_INT, 1u << 7);
    w32(DCH(0x00), 0);
    if (clocks(rate) < 0) return -1;
    i2s_setup();
    dma_ring(ring, bytes, periods);
    w32(DCH(0x00), 0);
    w32(DCH(0x38), 0xF);
    w32(DCH(0x08), link(J.desc));
    w32(DCH(0x00), 1);
    set32(I_INT, 1u << 7);
    set32(I_CTL, (1u << 8) | (1u << 2));
    codec_go(rate);
    kprintf("[jack] %d Hz, codec state %u, %d naks\n", rate, J.state, J.naks);
    return 0;
}

void jack_stop(void) {
    if (!J.up) return;
    if (J.ready) upd(0x40, 0x03, 0x03);
    clr32(I_INT, 1u << 7);
    w32(DCH(0x00), 0);
    clr32(I_CTL, (1u << 2) | (1u << 8));
}

uint32_t jack_dma_src(void) { return r32(DCH(0x10)); }

// Left and right the other way round, in case the LRCK polarity turns out backwards.
void jack_swap(int on) { if (J.ready) upd(0x44, 0x30, on ? 0x30 : 0); }

int jack_debug(char *out, int cap) {
    if (!J.up) return snprintf(out, (size_t)cap, "jack: no codec\n");
    int n = snprintf(out, (size_t)cap, "jack: ES8389 at %02x id %02x %02x, state %d (13 = on), dac40 %02x vol %02x %02x hpsw %02x, naks %d\n",
                     J.addr, J.id0, J.id1, rd(0xF1) & 0x1F, rd(0x40), rd(0x46), rd(0x47), rd(0x69), J.naks);
    n += snprintf(out + n, (size_t)(cap - n), "crystal %u MHz, pll-ref %08x pll-a0 %08x pat %08x %08x pll-a1 %08x i2s4clk %08x bgr %08x dma-bgr %08x\n",
                  xtal_hz() / 1000000, r32(CCU), r32(PLL_A0), r32(PLL_A0_PAT0), r32(PLL_A0_PAT1), r32(PLL_A1), r32(I2S4_CLK), r32(I2S4_BGR), r32(DMA_BGR));
    n += snprintf(out + n, (size_t)(cap - n), "i2s4 ctl %08x fmt0 %08x fctl %08x fsta %08x int %08x ista %08x clkd %08x txcnt %u\n",
                  r32(I_CTL), r32(I_FMT0), r32(I_FCTL), r32(I_FSTA), r32(I_INT), r32(I_ISTA), r32(I_CLKD), r32(I_TXCNT));
    n += snprintf(out + n, (size_t)(cap - n), "dma%d en %x desc %08x cfg %08x src %08x dst %08x left %u para %08x\n", CH,
                  r32(DCH(0x00)), r32(DCH(0x08)), r32(DCH(0x0C)), r32(DCH(0x10)), r32(DCH(0x14)), r32(DCH(0x18)), r32(DCH(0x1C)));
    return n;
}

#ifdef MINI_NET_KERNEL
// Dev kernels: poke the codec and the audio blocks live, since every restart costs the
// site two minutes. /sound?cr=4a reads, ?cw=4a00 writes, ?jw=ADDR,VAL writes I2S4, our DMA
// channel or the audio clocks, ?cdump lists every codec register, ?jscan walks TWI7.
static int poke_ok(uint32_t a) {
    return (a >= I2S && a < I2S + 0x100) || (a >= DCH(0) && a < DCH(0x40)) ||
           (a >= PLL_A0 && a < PLL_A1_PAT1 + 4) || (a >= I2S4_CLK && a < I2S4_BGR + 4);
}

int jack_poke(const char *q, char *out, int cap) {
    int n = 0;
    const char *a;
    if (strstr(q, "jscan")) {
        n += snprintf(out + n, (size_t)(cap - n), "TWI7 answers at:");
        for (int x = 0x08; x < 0x78; x++) if (probe(x)) n += snprintf(out + n, (size_t)(cap - n), " %02x", x);
        n += snprintf(out + n, (size_t)(cap - n), " (SCL %d SDA %d)\n", a733_pin_get(BANK_J, SCL), a733_pin_get(BANK_J, SDA));
    }
    if (!J.addr) return n;
    if ((a = strstr(q, "cw="))) {
        unsigned long v = strtoul(a + 3, 0, 16);
        int bad = wr((uint8_t)(v >> 8), (uint8_t)v);
        n += snprintf(out + n, (size_t)(cap - n), "codec %02lx <- %02lx%s\n", (v >> 8) & 0xFF, v & 0xFF, bad ? " (nak)" : "");
    }
    if ((a = strstr(q, "cr="))) {
        unsigned long r = strtoul(a + 3, 0, 16);
        int v = rd((uint8_t)r);
        if (v < 0) n += snprintf(out + n, (size_t)(cap - n), "codec %02lx: nak\n", r & 0xFF);
        else n += snprintf(out + n, (size_t)(cap - n), "codec %02lx = %02x\n", r & 0xFF, v);
    }
    if ((a = strstr(q, "jw="))) {
        char *e;
        uint32_t addr = (uint32_t)strtoul(a + 3, &e, 16);
        uint32_t v = *e == ',' ? (uint32_t)strtoul(e + 1, 0, 16) : 0;
        if (*e != ',' || !poke_ok(addr)) n += snprintf(out + n, (size_t)(cap - n), "jw: not one of ours\n");
        else { w32(addr, v); n += snprintf(out + n, (size_t)(cap - n), "%08x <- %08x, reads %08x\n", addr, v, r32(addr)); }
    }
    if (strstr(q, "cdump")) {
        for (int r = 0; r <= 0xFF; r++) {
            if (r > 0x73 && r < 0xF0) continue;
            if (!(r & 15) || r == 0xF0) n += snprintf(out + n, (size_t)(cap - n), "%s%02x:", r ? "\n" : "", r);
            n += snprintf(out + n, (size_t)(cap - n), " %02x", rd((uint8_t)r) & 0xFF);
        }
        n += snprintf(out + n, (size_t)(cap - n), "\n");
    }
    return n;
}
#endif
