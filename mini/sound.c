#include <stdint.h>
#include "mini.h"
#include "sound.h"
#include "kheap.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"
#include "math.h"

#define CCU    0x03001000u
#define DMAC   0x03002000u
#define CODEC  0x05096000u
#define AHUB   0x05097000u

#define PLL_AUDIO     (CCU + 0x078)
#define PLL_AUDIO_PAT (CCU + 0x178)
#define CODEC_1X_CLK  (CCU + 0xA50)
#define CODEC_BGR     (CCU + 0xA5C)
#define HUB_CLK       (CCU + 0xA60)
#define HUB_BGR       (CCU + 0xA6C)

#define DAC_DPC    (CODEC + 0x00)
#define DAC_FIFOC  (CODEC + 0x10)
#define DAC_FIFOS  (CODEC + 0x14)
#define DAC_TXDATA (CODEC + 0x20)
#define DAC_CNT    (CODEC + 0x24)
#define DAC_DAP    (CODEC + 0xF0)
#define AC_DAC     (CODEC + 0x310)
#define AC_MIXER   (CODEC + 0x314)
#define AC_RAMP    (CODEC + 0x31C)

// The HDMI controller listens to the audio hub's I2S1, which APBIF TX1 feeds.
#define APB 1
#define TDM 1
#define AH_RST     (AHUB + 0x08)
#define AH_GAT     (AHUB + 0x0C)
#define AH_TX_CTL  (AHUB + 0x10 + APB * 0x30)
#define AH_TX_IRQ  (AHUB + 0x14 + APB * 0x30)
#define AH_TX_STA  (AHUB + 0x18 + APB * 0x30)
#define AH_TXF_CTL (AHUB + 0x20 + APB * 0x30)
#define AH_TXF_STA (AHUB + 0x24 + APB * 0x30)
#define AH_TXFIFO  (AHUB + 0x30 + APB * 0x30)
#define AH_TXF_CNT (AHUB + 0x34 + APB * 0x30)
#define I2S_CTL    (AHUB + 0x200 + (TDM << 8))
#define I2S_FMT0   (AHUB + 0x204 + (TDM << 8))
#define I2S_FMT1   (AHUB + 0x208 + (TDM << 8))
#define I2S_CLKD   (AHUB + 0x20C + (TDM << 8))
#define I2S_RXCONT (AHUB + 0x220 + (TDM << 8))
#define I2S_CHCFG  (AHUB + 0x224 + (TDM << 8))
#define I2S_OSLOT(m) (AHUB + 0x230 + (TDM << 8) + ((m) << 4))
#define I2S_OMAP0  (AHUB + 0x234 + (TDM << 8))
#define I2S_OMAP1  (AHUB + 0x238 + (TDM << 8))

#define CH_CODEC  4
#define CH_HDMI   5
#define DMA_CH(c) (DMAC + 0x100 + (c) * 0x40)
#define DRQ_DRAM  1
#define DRQ_CODEC 6
#define DRQ_AHUB1 4
#define DMA_LAST  0xFFFFF800u

enum { HW_NONE, HW_H618, HW_JACK };

#define RING   65536
#define PERIOD 4096
#define NPER   (RING / PERIOD)
#define GUARD  1024
#define AHEAD  (RING - 2 * PERIOD)

static struct {
    int      up, hw, rate;
    int      lineout, hdmi;
    int16_t *ring, *raw;
    uint32_t *desc_codec, *desc_hdmi;
    uint64_t rd, wr;
    uint64_t base;
    uint32_t last_pos;
    uint64_t last_us, t0_us;
    uint64_t meas_us, meas_rd;
    int      measured;
    int      underruns;
    int      starved;
    int      peak;
    sound_fill_fn fill;
    void    *ctx;
    int      vol, mute, want_hdmi, want_line, want_usb;
    int      gain;
    uint32_t epoch;
    uint64_t filled;
    int      in_pump;
    uint32_t gen;
    int      hdmi_seen;
    int      bclk_div;
    struct { int hz, left, phase; } beep;
    struct { uint8_t *buf; uint32_t cap, len; int on; } rec;
} S;

typedef struct { uint8_t ver, vol, mute, hdmi, line, pad[3]; } snd_cfg_t;

static void save(void) {
    snd_cfg_t c = { 1, (uint8_t)S.vol, (uint8_t)S.mute, (uint8_t)S.want_hdmi, (uint8_t)S.want_line, { (uint8_t)!S.want_usb } };
    keep_put("snd", &c, (int)sizeof c);
}

static void clean(const void *p, size_t n) {
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)63; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static void set_gain(void) {
    int v = S.mute ? 0 : S.vol;
    S.gain = v * v * 32768 / 10000;
}

// pll-audio-hs: 24 MHz * N.frac / P / 2, with sigma-delta for the fraction.
// 90.3168 MHz for 44.1 kHz and friends, 98.304 MHz for 48 kHz.
static int pll_set(int rate) {
    int k44 = rate % 11025 == 0;
    uint32_t n = k44 ? 22 : 40, p = k44 ? 3 : 5, pat = k44 ? 0xC001288Du : 0xC001EB85u;
    uint32_t v = r32(PLL_AUDIO);
    v &= ~((0xFFu << 8) | (0x3Fu << 16) | (1u << 1));
    v |= ((n - 1) << 8) | ((p - 1) << 16) | 1u | (1u << 24) | (1u << 27) | (1u << 29) | (1u << 30) | (1u << 31);
    w32(PLL_AUDIO_PAT, pat);
    w32(PLL_AUDIO, v);
    for (int i = 0; i < 200; i++) {
        if (r32(PLL_AUDIO) & (1u << 28)) return 0;
        delay_us(50);
    }
    kprintf("[sound] the audio PLL didn't lock (%08x)\n", r32(PLL_AUDIO));
    return -1;
}

static void dma_gate(void) {
    set32(CCU + 0x70C, 1u << 16); set32(CCU + 0x70C, 1u);
    set32(CCU + 0x804, 1u);
    w32(DMAC + 0x28, 4);
}

static uint32_t dma_cfg(int drq, int sw, int dw) {
    return DRQ_DRAM | (2u << 6) | (0u << 8) | ((uint32_t)sw << 9)
         | ((uint32_t)drq << 16) | (2u << 22) | (1u << 24) | ((uint32_t)dw << 25);
}

static void dma_ring(uint32_t *d, uint32_t cfg, uint32_t dst) {
    for (int i = 0; i < NPER; i++) {
        uint32_t *e = d + i * 8;
        e[0] = cfg;
        e[1] = (uint32_t)(uintptr_t)(S.ring + i * PERIOD * 2);
        e[2] = dst;
        e[3] = PERIOD * 4;
        e[4] = 8;
        e[5] = (uint32_t)(uintptr_t)(d + ((i + 1) % NPER) * 8);
    }
}

static void dma_go(int ch, uint32_t *d) {
    w32(DMA_CH(ch), 0);
    w32(DMAC + 0x10, 0xFu << (ch * 4));
    w32(DMA_CH(ch) + 0x08, (uint32_t)(uintptr_t)d);
    w32(DMA_CH(ch), 1);
}

static void codec_setup(int rate) {
    w32(CODEC_1X_CLK, (1u << 31) | (1u << 24));
    clr32(CODEC_BGR, (1u << 16) | 1u);
    delay_us(10);
    set32(CODEC_BGR, 1u | (1u << 16));
    delay_us(10);
    w32(DAC_DAP, 0);
    set32(DAC_DPC, 1u << 18);
    w32(AC_DAC, (r32(AC_DAC) & ~0x1Fu) | 0x1A);
    clr32(DAC_DPC, 0x3Fu << 12);
    set32(AC_DAC, (1u << 12) | (1u << 10));
    clr32(AC_DAC, 1u << 9);
    set32(AC_DAC, 1u << 8);
    w32(AC_RAMP, (r32(AC_RAMP) & ~(7u << 4)) | (1u << 4));

    set32(DAC_DPC, 1u << 31);
    set32(AC_DAC, (1u << 15) | (1u << 14));
    set32(AC_MIXER, (1u << 21) | (1u << 17) | (1u << 11) | (1u << 10));
    clr32(AC_MIXER, (1u << 20) | (1u << 16));
    clr32(AC_DAC, (1u << 6) | (1u << 5));
    set32(AC_RAMP, 1u);
    delay_ms(25);
    set32(AC_DAC, (1u << 13) | (1u << 11));

    uint32_t f = r32(DAC_FIFOC);
    f &= ~((7u << 29) | (1u << 28) | (1u << 26) | (3u << 24) | (3u << 21) | (0x7Fu << 8) | (1u << 6) | (1u << 5) | (1u << 4));
    f |= (0u << 29) | (3u << 24) | (3u << 21) | (0xFu << 8);
    if (rate <= 32000) f |= 1u << 28;
    w32(DAC_FIFOC, f | 1u);
    w32(DAC_FIFOS, 0xE);
    w32(DAC_CNT, 0);
}

static const uint8_t ratio_map[] = { 0, 1, 2, 0, 3, 0, 4, 0, 5, 0, 0, 0, 6, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 8,
                                     0, 0, 0, 0, 0, 0, 0, 9 };

static void hub_setup(int rate) {
    (void)rate;
    w32(HUB_CLK, (1u << 31) | (1u << 24));
    clr32(HUB_BGR, (1u << 16) | 1u);
    delay_us(10);
    set32(HUB_BGR, 1u | (1u << 16));
    delay_us(10);

    set32(I2S_CTL, 1u);
    set32(AH_RST, 1u << (23 - TDM)); set32(AH_GAT, 1u << (23 - TDM));
    set32(AH_RST, 1u << (31 - APB)); set32(AH_GAT, 1u << (31 - APB));
    w32(I2S_OMAP0, 0x76543210u);
    w32(I2S_OMAP1, 0xFEDCBA98u);
    w32(I2S_FMT1, 0x30);
    w32(AH_TXF_CTL, (r32(AH_TXF_CTL) & ~((0x3Fu << 4) | 1u)) | (0x20u << 4) | 1u);
    w32(I2S_RXCONT, 1u << (31 - APB));

    w32(AH_TX_CTL, (r32(AH_TX_CTL) & ~((7u << 16) | (0xFu << 8))) | (3u << 16) | (1u << 8));
    w32(I2S_FMT0, (r32(I2S_FMT0) & ~((1u << 30) | (1u << 19) | (0x3FFu << 8) | (1u << 7) | (7u << 4) | 7u))
                  | (31u << 8) | (3u << 4) | 7u);
    w32(I2S_CHCFG, (r32(I2S_CHCFG) & ~0xFu) | 1u);
    for (int m = 0; m < 4; m++) w32(I2S_OSLOT(m), (r32(I2S_OSLOT(m)) & ~(3u << 20)) | (1u << 20));
    w32(I2S_OSLOT(0), (r32(I2S_OSLOT(0)) & ~((0xFu << 16) | 0xFFFFu)) | (1u << 16) | 3u);
    int div = S.bclk_div ? S.bclk_div : 16;
    w32(I2S_CLKD, (r32(I2S_CLKD) & ~((1u << 8) | (0xFu << 4))) | ((uint32_t)ratio_map[div] << 4));
    w32(I2S_CTL, (r32(I2S_CTL) & ~(3u << 4)) | (1u << 4) | (1u << 18));

    set32(AH_TXF_CTL, 1u << 12);
    w32(AH_TX_STA, 5);
    w32(AH_TXF_CNT, 0);
    set32(I2S_CTL, (1u << 8) | (1u << 2));
    clr32(I2S_CTL, 1u << 6);
    set32(AH_TX_CTL, 1u << 4);
    set32(AH_TX_IRQ, 1u << 3);
}

static void hub_stop(void) {
    set32(I2S_CTL, 1u << 6);
    clr32(I2S_CTL, (1u << 2) | (1u << 8));
    clr32(AH_TX_CTL, 1u << 4);
    clr32(AH_TX_IRQ, 1u << 3);
}

static int hdmi_ready(void) {
    return g_plat == PLAT_H618 && S.want_hdmi && hdmi_shown() && hdmi_sink_hdmi();
}

static void outputs_stop(void) {
    if (S.hw == HW_JACK) jack_stop();
    if (S.hw == HW_H618) {
        w32(DMA_CH(CH_CODEC), 0);
        w32(DMA_CH(CH_HDMI), 0);
        clr32(DAC_FIFOC, 1u << 4);
        if (S.hdmi) hub_stop();
    }
    if (S.hdmi) hdmi_audio(0);
    S.lineout = S.hdmi = 0;
}

static void outputs_start(void) {
    outputs_stop();
    S.gen++;
    memset(S.ring, 0, RING * 4);
    memset(S.raw, 0, RING * 4);
    clean(S.ring, RING * 4);
    S.rd = S.wr = S.filled = 0;
    S.epoch++;
    S.last_pos = 0;
    S.last_us = S.t0_us = now_us();
    S.meas_us = S.last_us; S.meas_rd = 0;
    if (!S.hw) return;
    if (S.hw == HW_JACK) {
        if (S.want_line && jack_start(S.rate, S.ring, RING * 4, NPER) == 0) S.lineout = 1;
        S.last_us = S.t0_us = S.meas_us = now_us();
        kprintf("[sound] %d Hz out:%s\n", S.rate, S.lineout ? " headphone jack" : "");
        return;
    }
    if (pll_set(S.rate) < 0) return;
    S.hdmi_seen = hdmi_ready();
    if (S.want_line) {
        codec_setup(S.rate);
        dma_ring(S.desc_codec, dma_cfg(DRQ_CODEC, 1, 1), DAC_TXDATA);
        clean(S.desc_codec, NPER * 32);
    }
    if (S.hdmi_seen) {
        hub_setup(S.rate);
        dma_ring(S.desc_hdmi, dma_cfg(DRQ_AHUB1, 2, 2), AH_TXFIFO);
        clean(S.desc_hdmi, NPER * 32);
        hdmi_audio(S.rate);
    }
    if (S.want_line) { dma_go(CH_CODEC, S.desc_codec); set32(DAC_FIFOC, 1u << 4); S.lineout = 1; }
    if (S.hdmi_seen) { dma_go(CH_HDMI, S.desc_hdmi); S.hdmi = 1; }
    S.last_us = S.t0_us = S.meas_us = now_us();
    kprintf("[sound] %d Hz out:%s%s\n", S.rate, S.lineout ? " line out" : "", S.hdmi ? " HDMI" : "");
}

static uint32_t hw_pos(void) {
    int ch = S.lineout ? CH_CODEC : S.hdmi ? CH_HDMI : -1;
    if (ch < 0) {
        uint64_t f = (now_us() - S.t0_us) * (uint64_t)S.rate / 1000000u;
        return (uint32_t)(f % RING);
    }
    uint32_t a = S.hw == HW_JACK ? jack_dma_src() : r32(DMA_CH(ch) + 0x10), b = (uint32_t)(uintptr_t)S.ring;
    if (a < b || a >= b + RING * 4) return S.last_pos;
    return (a - b) / 4;
}

static void zero_span(uint64_t a, uint64_t b) {
    if (b - a >= RING) { memset(S.ring, 0, RING * 4); memset(S.raw, 0, RING * 4); clean(S.ring, RING * 4); return; }
    while (a < b) {
        uint32_t i = (uint32_t)(a % RING), n = RING - i;
        if ((uint64_t)n > b - a) n = (uint32_t)(b - a);
        memset(S.ring + i * 2, 0, n * 4);
        memset(S.raw + i * 2, 0, n * 4);
        clean(S.ring + i * 2, n * 4);
        a += n;
    }
}

static void advance(void) {
    uint32_t pos = hw_pos();
    uint64_t now = now_us();
    uint32_t d = (pos - S.last_pos + RING) % RING;
    uint64_t expect = (now - S.last_us) * (uint64_t)S.rate / 1000000u;
    if (expect > RING - PERIOD) d += (uint32_t)(((expect - d + RING / 2) / RING) * RING);
    uint64_t was = S.rd;
    S.rd += d;
    S.last_pos = pos;
    S.last_us = now;
    if (d) zero_span(was, S.rd);
    if (S.wr < S.rd + GUARD) {
        if (S.fill && !S.starved && S.wr + 64 < S.rd) S.underruns++;
        S.wr = S.rd + GUARD;
    }
    if (now - S.meas_us >= 2000000) {
        S.measured = (int)((S.rd - S.meas_rd) * 1000000u / (now - S.meas_us));
        S.meas_us = now; S.meas_rd = S.rd;
    }
}

static void put(const int16_t *src, uint32_t at, int n) {
    int16_t *raw = S.raw + at * 2, *out = S.ring + at * 2;
    memcpy(raw, src, (size_t)n * 4);
    int g = S.gain, pk = S.peak;
    for (int i = 0; i < n * 2; i++) {
        int v = (src[i] * g) >> 15;
        out[i] = (int16_t)v;
        if (v < 0) v = -v;
        if (v > pk) pk = v;
    }
    S.peak = pk;
    clean(out, (size_t)n * 4);
    if (S.rec.on && S.rec.len < S.rec.cap) {
        uint32_t k = (uint32_t)n * 4;
        if (k > S.rec.cap - S.rec.len) k = S.rec.cap - S.rec.len;
        memcpy(S.rec.buf + 44 + S.rec.len, out, k);
        S.rec.len += k;
        if (S.rec.len >= S.rec.cap) { S.rec.on = 0; kprintf("[sound] recording done, %u bytes\n", S.rec.len); }
    }
}

static int beep_fill(int16_t *lr, int frames, void *ctx) {
    (void)ctx;
    int n = frames < S.beep.left ? frames : S.beep.left;
    for (int i = 0; i < n; i++) {
        float t = (float)S.beep.phase++ * S.beep.hz / (float)S.rate;
        int left = S.beep.left - i, env = left < 2000 ? left : 2000;
        int v = (int)(sinf(t * 6.2831853f) * 9000.0f * env / 2000.0f);
        lr[2 * i] = lr[2 * i + 1] = (int16_t)v;
    }
    S.beep.left -= n;
    if (!S.beep.left) S.fill = 0;
    return n;
}

void sound_pump(void) {
    if (!S.up || S.in_pump) return;
    S.in_pump = 1;
    if (S.hw == HW_H618 && !!hdmi_ready() != S.hdmi_seen) outputs_start();
    advance();
    int budget = 8192;
    while (S.fill && budget > 0) {
        uint64_t room = S.rd + AHEAD > S.wr ? S.rd + AHEAD - S.wr : 0;
        if (room < 256) break;
        uint32_t at = (uint32_t)(S.wr % RING);
        int n = (int)(RING - at);
        if ((uint64_t)n > room) n = (int)room;
        if (n > budget) n = budget;
        int16_t tmp[1024 * 2];
        if (n > 1024) n = 1024;
        int got = S.fill(tmp, n, S.ctx);
        if (got <= 0) { S.starved = 1; break; }
        S.starved = 0;
        if (got > n) got = n;
        put(tmp, at, got);
        S.wr += (uint64_t)got;
        S.filled = S.wr;
        budget -= got;
    }
    S.in_pump = 0;
    uac_pump();
}

void sound_init(void) {
    if (S.up) return;
    snd_cfg_t c;
    S.vol = 70; S.want_hdmi = 1; S.want_line = 1; S.want_usb = 1;
    if (keep_get("snd", &c, (int)sizeof c) == (int)sizeof c && c.ver == 1 && c.vol <= 100) {
        S.vol = c.vol; S.mute = c.mute; S.want_hdmi = c.hdmi; S.want_line = c.line; S.want_usb = !c.pad[0];
    }
    set_gain();
    hdmi_set_sink_hdmi(S.want_hdmi);
    S.ring = kmalloc(RING * 4 + 64);
    S.raw = kmalloc(RING * 4);
    if (!S.ring || !S.raw) { kprintf("[sound] no memory for the ring\n"); return; }
    S.ring = (int16_t *)(((uintptr_t)S.ring + 63) & ~(uintptr_t)63);
    memset(S.raw, 0, RING * 4);
    S.hw = g_plat == PLAT_H618 ? HW_H618 : g_plat == PLAT_A733 && jack_init() == 0 ? HW_JACK : HW_NONE;
    if (S.hw == HW_H618) {
        S.desc_codec = dma_alloc(NPER * 32, 64);
        S.desc_hdmi = dma_alloc(NPER * 32, 64);
        dma_gate();
    }
    S.rate = 44100;
    S.up = 1;
    outputs_start();
    kprintf("[sound] %s, volume %d%%%s\n", S.hw == HW_H618 ? "H618 codec + audio hub" : S.hw == HW_JACK ? "ES8389 headphone jack"
            : "no sound hardware (timed)", S.vol,
            S.mute ? " (muted)" : "");
}

int sound_start(int rate, sound_fill_fn fill, void *ctx) {
    if (!S.up) return -1;
    if (rate != 44100 && rate != 48000) return -1;
    S.fill = 0;
    if (rate != S.rate) { S.rate = rate; outputs_start(); }
    else sound_flush();
    S.ctx = ctx;
    S.fill = fill;
    S.starved = 0;
    return 0;
}

void sound_stop(void *ctx) {
    if (ctx && S.ctx != ctx) return;
    S.fill = 0; S.ctx = 0;
    sound_flush();
}

void sound_flush(void) {
    if (!S.up) return;
    advance();
    uint64_t keep = S.rd + GUARD;
    if (S.wr > keep) zero_span(keep, S.wr);
    S.wr = keep;
    if (S.filled > keep) S.filled = keep;
    S.gen++;
    S.epoch++;
}

uint32_t sound_gen(void) { return S.gen; }
int sound_active(void *ctx) { return S.up && S.fill && S.ctx == ctx; }

int sound_rate(void) { return S.rate; }
uint64_t sound_played(void) { if (S.up) advance(); return S.rd; }
uint64_t sound_written(void) { return S.wr; }
int sound_buffered_ms(void) { return S.up && S.wr > S.rd ? (int)((S.wr - S.rd) * 1000 / (uint64_t)S.rate) : 0; }
int sound_underruns(void) { return S.underruns; }
int sound_level(void) { int p = S.peak; S.peak = p * 7 / 8; return p * 100 / 32768; }

static void regain(void) {
    set_gain();
    if (!S.up) return;
    advance();
    S.epoch++;
    for (uint64_t a = S.rd + GUARD; a < S.wr; ) {
        uint32_t i = (uint32_t)(a % RING), n = RING - i;
        if ((uint64_t)n > S.wr - a) n = (uint32_t)(S.wr - a);
        int16_t *raw = S.raw + i * 2, *out = S.ring + i * 2;
        for (uint32_t k = 0; k < n * 2; k++) out[k] = (int16_t)((raw[k] * S.gain) >> 15);
        clean(out, n * 4);
        a += n;
    }
}

int sound_volume(void) { return S.vol; }
void sound_set_volume(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    S.vol = pct;
    if (pct) S.mute = 0;
    regain();
    save();
}
int sound_muted(void) { return S.mute; }
void sound_set_mute(int on) { S.mute = !!on; regain(); save(); }
int sound_outputs(void) { return (S.lineout ? SND_LINEOUT : 0) | (S.hdmi ? SND_HDMI : 0) | (uac_playing() ? SND_USB : 0); }
int sound_hdmi_wanted(void) { return S.want_hdmi; }
int sound_lineout_wanted(void) { return S.want_line; }
void sound_set_hdmi(int on) {
    S.want_hdmi = !!on;
    hdmi_set_sink_hdmi(S.want_hdmi);
    save();
    if (S.up) outputs_start();
}
void sound_set_lineout(int on) {
    S.want_line = !!on;
    save();
    if (S.up) outputs_start();
}
int sound_usb_wanted(void) { return S.want_usb; }
void sound_set_usb(int on) { S.want_usb = !!on; save(); }

void sound_tap(sound_tap_t *t) {
    t->ring = S.ring; t->frames = RING; t->rate = S.rate;
    t->rd = S.rd; t->filled = S.filled; t->epoch = S.epoch;
}

void sound_beep(int hz, int ms) {
    if (!S.up) return;
    S.beep.hz = hz; S.beep.phase = 0;
    S.beep.left = S.rate * ms / 1000;
    sound_start(S.rate, beep_fill, &S.beep);
}

void sound_describe(char *out, int cap) {
    if (!S.up) { snprintf(out, (size_t)cap, "No sound"); return; }
    const char *o[3]; int k = 0;
    if (S.lineout) o[k++] = S.hw == HW_JACK ? "Headphones" : "Line out";
    if (S.hdmi) o[k++] = "HDMI";
    if (uac_playing()) o[k++] = "USB speaker";
    if (!k && !S.hw) { snprintf(out, (size_t)cap, "No sound hardware here"); return; }
    if (!k) o[k++] = "Nowhere";
    char l[48];
    snprintf(l, sizeof l, "%s%s%s%s%s", o[0], k > 1 ? (k > 2 ? ", " : " and ") : "", k > 1 ? o[1] : "",
             k > 2 ? " and " : "", k > 2 ? o[2] : "");
    snprintf(out, (size_t)cap, "%s, %d.%d kHz", l, S.rate / 1000, S.rate % 1000 / 100);
}

int sound_take_wav(uint8_t **buf, uint32_t *len) {
    if (!S.rec.buf || S.rec.on) return -1;
    uint8_t *b = S.rec.buf;
    uint32_t n = S.rec.len;
    uint32_t v[] = { 36 + n, 0x45564157u, 0x20746D66u, 16, 0x00020001u, (uint32_t)S.rate, (uint32_t)S.rate * 4, 0x00100004u,
                     0x61746164u, n };
    memcpy(b, "RIFF", 4);
    memcpy(b + 4, v, sizeof v);
    *buf = b; *len = 44 + n;
    S.rec.buf = 0; S.rec.len = 0;
    return 0;
}

static const char *arg(const char *q, const char *key) {
    const char *p = strstr(q, key);
    return p ? p + strlen(key) : 0;
}

int sound_debug(const char *q, char *out, int cap) {
    const char *a;
    if ((a = arg(q, "tone="))) { const char *m = arg(q, "ms="); sound_beep(atoi(a), m ? atoi(m) : 1000); }
    if ((a = arg(q, "vol="))) sound_set_volume(atoi(a));
    if ((a = arg(q, "mute="))) sound_set_mute(atoi(a));
    if ((a = arg(q, "hdmi="))) sound_set_hdmi(atoi(a));
    if ((a = arg(q, "line="))) sound_set_lineout(atoi(a));
    if ((a = arg(q, "usb="))) sound_set_usb(atoi(a));
    if ((a = arg(q, "bclk="))) { S.bclk_div = atoi(a); outputs_start(); }
    if ((a = arg(q, "swap="))) jack_swap(atoi(a));
    if ((a = arg(q, "rate="))) { int r = atoi(a); if (r == 44100 || r == 48000) { S.fill = 0; S.rate = r; outputs_start(); } }
    if (arg(q, "restart")) outputs_start();
    if ((a = arg(q, "rec="))) {
        int sec = atoi(a);
        if (sec < 1) sec = 1;
        if (sec > 60) sec = 60;
        if (S.rec.buf) kfree(S.rec.buf);
        S.rec.cap = (uint32_t)(S.rate * 4 * sec);
        S.rec.buf = kmalloc(S.rec.cap + 44);
        S.rec.len = 0;
        if (S.rec.buf) S.rec.on = 1;
    }
    if (S.up) advance();
    int n = 0;
#ifdef MINI_NET_KERNEL
    if (g_plat == PLAT_A733 && S.up && S.hw == HW_NONE && arg(q, "jackinit") && jack_init() == 0) {   // another go, no restart
        S.hw = HW_JACK;
        outputs_start();
    }
    if (g_plat == PLAT_A733) n += jack_poke(q, out + n, cap - n);
#endif
    n += snprintf(out + n, (size_t)(cap - n), "sound: %s, rate %d, measured %d frames/s\n",
                  S.hw == HW_H618 ? "H618" : S.hw == HW_JACK ? "A733 jack" : "timed",
                  S.rate, S.measured);
    n += snprintf(out + n, (size_t)(cap - n), "outputs: line %d (want %d), hdmi %d (want %d, shown %d, hdmi-mode %d)\n",
                  S.lineout, S.want_line, S.hdmi, S.want_hdmi, hdmi_shown() != 0, hdmi_sink_hdmi());
    n += snprintf(out + n, (size_t)(cap - n), "rd %llu wr %llu ahead %d ms, underruns %d, source %s%s, volume %d%s\n",
                  (unsigned long long)S.rd, (unsigned long long)S.wr, sound_buffered_ms(), S.underruns,
                  S.fill ? "yes" : "none", S.starved ? " (starved)" : "", S.vol, S.mute ? " muted" : "");
    if (S.rec.buf || S.rec.len) n += snprintf(out + n, (size_t)(cap - n), "recording: %u of %u bytes%s\n", S.rec.len, S.rec.cap,
                                              S.rec.on ? "" : " (done: GET /sound.wav)");
    if (S.hw == HW_JACK) n += jack_debug(out + n, cap - n);
    if (S.hw == HW_H618) {
        n += snprintf(out + n, (size_t)(cap - n), "pll %08x pat %08x codec1x %08x codec-bgr %08x hub %08x hub-bgr %08x\n",
                      r32(PLL_AUDIO), r32(PLL_AUDIO_PAT), r32(CODEC_1X_CLK), r32(CODEC_BGR), r32(HUB_CLK), r32(HUB_BGR));
        n += snprintf(out + n, (size_t)(cap - n), "codec dpc %08x fifoc %08x fifos %08x cnt %08x dac %08x mixer %08x ramp %08x\n",
                      r32(DAC_DPC), r32(DAC_FIFOC), r32(DAC_FIFOS), r32(DAC_CNT), r32(AC_DAC), r32(AC_MIXER), r32(AC_RAMP));
        n += snprintf(out + n, (size_t)(cap - n), "hub i2s ctl %08x fmt0 %08x clkd %08x chcfg %08x oslot %08x rxcont %08x\n",
                      r32(I2S_CTL), r32(I2S_FMT0), r32(I2S_CLKD), r32(I2S_CHCFG), r32(I2S_OSLOT(0)), r32(I2S_RXCONT));
        n += snprintf(out + n, (size_t)(cap - n), "hub tx ctl %08x irq %08x sta %08x fctl %08x fsta %08x fcnt %08x rst %08x gat %08x\n",
                      r32(AH_TX_CTL), r32(AH_TX_IRQ), r32(AH_TX_STA), r32(AH_TXF_CTL), r32(AH_TXF_STA), r32(AH_TXF_CNT),
                      r32(AH_RST), r32(AH_GAT));
        for (int ch = CH_CODEC; ch <= CH_HDMI; ch++)
            n += snprintf(out + n, (size_t)(cap - n), "dma%d en %x desc %08x cfg %08x src %08x dst %08x left %u\n", ch,
                          r32(DMA_CH(ch)), r32(DMA_CH(ch) + 0x08), r32(DMA_CH(ch) + 0x0C), r32(DMA_CH(ch) + 0x10),
                          r32(DMA_CH(ch) + 0x14), r32(DMA_CH(ch) + 0x18));
        n += snprintf(out + n, (size_t)(cap - n), "dma sta %08x pend0 %08x ring %p\n", r32(DMAC + 0x30), r32(DMAC + 0x10),
                      (void *)S.ring);
    }
    if (n < cap - 1) n += uac_debug(out + n, cap - n);
    return n;
}
