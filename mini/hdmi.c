#include <stdint.h>
#include "mini.h"
#include "sound.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

#define SYSCON      0x03000000u
#define CCU         0x03001000u
#define DE          0x01000000u
#define DE_CLK      (DE + 0x8000)
#define DE_TOP      (DE + 0x8100)
#define DE_UI       (DE + 0x100000 + 6 * 0x20000 + 0x1000)
#define DE_BLD      (DE + 0x280000 + 0x1000)
#define HDMI        0x06000000u
#define HDMI_PHY    0x06010000u
#define TCON_TOP    0x06510000u
#define TCON_TV     0x06515000u

#define M(khz, w, hfp, hs, hbp, h, vfp, vs, vbp, hp, vp) \
    { w, h, 0, khz, hfp, hs, hbp, vfp, vs, vbp, hp, vp }
static const video_mode_t known[] = {
    M( 25175,  640, 16,  96,  48,  480, 10, 2, 33, 0, 0),
    M( 27000,  720, 16,  62,  60,  480,  9, 6, 30, 0, 0),
    M( 27000,  720, 12,  64,  68,  576,  5, 5, 39, 0, 0),
    M( 29500,  800, 24,  72,  96,  480,  3, 7, 10, 0, 1),
    M( 40000,  800, 40, 128,  88,  600,  1, 4, 23, 1, 1),
    M( 27000,  480, 100,  62,  108,  320,  50,  6,  220, 0, 0),
    M( 48960, 1024, 40, 104, 144,  600,  3, 10, 11, 0, 1),
    M( 65000, 1024, 24, 136, 160,  768,  3, 6, 29, 0, 0),
    M( 74250, 1280, 110, 40, 220,  720,  5, 5, 20, 1, 1),
    M( 74250, 1280, 440, 40, 220,  720,  5, 5, 20, 1, 1),
    M( 83500, 1280, 72, 128, 200,  800,  3, 6, 22, 0, 1),
    M(108000, 1280, 48, 112, 248, 1024,  1, 3, 38, 1, 1),
    M( 85500, 1366, 70, 143, 213,  768,  3, 3, 24, 1, 1),
    M(106500, 1440, 80, 152, 232,  900,  3, 6, 25, 0, 1),
    M(108000, 1600, 24,  80,  96,  900,  1, 3, 96, 1, 1),
    M(146250, 1680, 104, 176, 280, 1050, 3, 6, 30, 0, 1),
    M(148500, 1920, 88,  44, 148, 1080,  4, 5, 36, 1, 1),
    M(148500, 1920, 528, 44, 148, 1080,  4, 5, 36, 1, 1),
    M( 74250, 1920, 88,  44, 148, 1080,  4, 5, 36, 1, 1),
    M(154000, 1920, 48,  32,  80, 1200,  3, 6, 26, 1, 0),
};
#define NKNOWN ((int)(sizeof known / sizeof known[0]))
static const struct { uint8_t vic; int16_t w, h, hz; } vics[] = {
    { 1, 640, 480, 60 }, { 2, 720, 480, 60 }, { 3, 720, 480, 60 }, { 4, 1280, 720, 60 },
    { 16, 1920, 1080, 60 }, { 17, 720, 576, 50 }, { 18, 720, 576, 50 }, { 19, 1280, 720, 50 },
    { 31, 1920, 1080, 50 }, { 34, 1920, 1080, 30 },
};

static int mode_hz(const video_mode_t *m) {
    uint32_t ht = m->w + m->hfp + m->hs + m->hbp, vt = m->h + m->vfp + m->vs + m->vbp;
    return (int)(((uint64_t)m->khz * 1000 + ht * vt / 2) / ((uint64_t)ht * vt));
}

static const video_mode_t *known_mode(int w, int h, int hz) {
    for (int i = 0; i < NKNOWN; i++) {
        int k = mode_hz(&known[i]);
        if (known[i].w == w && known[i].h == h && (k == hz || k == hz - 1 || k == hz + 1)) return &known[i];
    }
    return 0;
}

static int mode_ok(const video_mode_t *m) {
    return m && m->w >= 320 && m->h >= 240 && m->w <= 1920 && m->h <= 1200 &&
           m->khz >= 27000 && m->khz <= 165000;
}

static int pll3_pick(uint32_t khz, int *m_out, int *n_out, int *div_out) {
    int best_m = 1, best_n = 12, best_div = 1;
    uint32_t best_diff = 0xFFFFFFFFu;
    int found = 0;
    for (int div = 1; div <= 16; div++) {
        for (int m = 1; m <= 2; m++) {
            int n = (int)(((uint64_t)khz * (uint64_t)m * (uint64_t)div + 3000) / 6000);
            if (n < 12 || n > 255) continue;
            uint32_t vco = 24000u * (uint32_t)n / (uint32_t)m;
            if (vco < 288000 || vco > 2400000) continue;
            uint32_t pixel = vco / (4u * (uint32_t)div);
            uint32_t diff = pixel > khz ? pixel - khz : khz - pixel;
            if (diff < best_diff) { best_diff = diff; best_m = m; best_n = n; best_div = div; found = 1; }
        }
    }
    if (!found) return 0;
    *m_out = best_m; *n_out = best_n; *div_out = best_div;
    return best_div;
}

static void clocks_on(void) {
    clr32(SYSCON + 0x04, 1u << 24);
    w32(CCU + 0x600, (1u << 31) | (1u << 24) | 1u);
    set32(CCU + 0x60C, 1u | (1u << 16));
    set32(DE_CLK + 0x08, 1u);
    set32(DE_CLK + 0x04, 1u);
    set32(DE_CLK + 0x00, 1u);
    clr32(DE_CLK + 0x0C, 0xFu);
    w32(DE_CLK + 0x24, 0);
    w32(DE_CLK + 0x28, 0x0000A980);

    w32(CCU + 0xB04, 1u << 31);
    w32(CCU + 0xB10, (1u << 31) | (1u << 30));
    w32(CCU + 0xC40, (1u << 31) | 1u);
    set32(CCU + 0xC4C, 1u | (1u << 16));
    set32(CCU + 0xB1C, 1u | (1u << 16) | (1u << 17));
    set32(CCU + 0xB5C, 1u | (1u << 16));
    set32(CCU + 0xB9C, 1u | (1u << 16));
}

static uint32_t pll_khz;

static void pixel_clock(uint32_t khz) {
    int m, n, div;
    div = pll3_pick(khz, &m, &n, &div);
    if (div == 0) { kprintf("[hdmi] no PLL config for %u kHz\n", khz); return; }
    uint32_t v = r32(CCU + 0x040) & ~((0xFFu << 8) | (1u << 1) | 1u);
    w32(CCU + 0x040, v | (1u << 31) | (1u << 29) | (1u << 27)
        | ((uint32_t)(n - 1) << 8) | ((uint32_t)(m - 1) << 1));
    for (uint64_t end = now_us() + 20000; !(r32(CCU + 0x040) & (1u << 28)) && now_us() < end; ) { }
    if (!(r32(CCU + 0x040) & (1u << 28))) kprintf("[hdmi] PLL_VIDEO0 didn't lock\n");
    w32(CCU + 0xB80, (1u << 31) | (uint32_t)(div - 1));
    w32(CCU + 0xB00, (1u << 31) | (uint32_t)(div - 1));
    pll_khz = (uint32_t)((uint64_t)24000 * (uint32_t)n / (uint32_t)m / 4 / (uint32_t)div);
}

static inline void hw(uint32_t r, uint8_t v) { w8(HDMI + r, v); }
static inline uint8_t hr(uint32_t r)         { return r8(HDMI + r); }
static void hmod(uint32_t r, uint8_t mask, uint8_t v) { hw(r, (uint8_t)((hr(r) & ~mask) | (v & mask))); }

#define PHY_CONF0    0x3000
#define PHY_TST0     0x3001
#define PHY_STAT0    0x3004
#define C0_SVSRET    0x20
#define C0_PDDQ      0x10
#define C0_TXPWRON   0x08
#define C0_ENHPDRX   0x04
#define C0_DATAENPOL 0x02
#define C0_SELDIPIF  0x01
#define ST0_HPD      0x02
#define ST0_LOCK     0x01

static const struct { uint32_t khz; uint16_t cpce, gmp; } h616_mpll[] = {
    {  27000, 0x00b3, 0x0003 }, {  74250, 0x0072, 0x0003 }, { 148500, 0x0051, 0x0003 },
    { 297000, 0x0040, 0x0003 }, { 594000, 0x1a40, 0x0003 },
};
static const struct { uint32_t khz; uint16_t curr; } h616_curr[] = {
    { 27000, 0x0012 }, { 74250, 0x0013 }, { 148500, 0x0019 }, { 297000, 0x0019 }, { 594000, 0x0010 },
};
static const struct { uint32_t khz; uint16_t sym, term, vlev; } h616_cfg[] = {
    {  27000, 0x8009, 0x0007, 0x02b0 }, {  74250, 0x8019, 0x0004, 0x0290 },
    { 148500, 0x8019, 0x0004, 0x0290 }, { 297000, 0x8039, 0x0004, 0x022b },
    { 594000, 0x8029, 0x0000, 0x008a },
};
#define PICK(t, khz) ({ unsigned _i = 0; \
    while (_i + 1 < sizeof t / sizeof t[0] && (khz) > t[_i].khz) _i++; &t[_i]; })

static int phy_i2c_errors;

static void phy_i2c_write(uint8_t reg, uint16_t v) {
    hw(0x0108, 0xFF);
    hw(0x3021, reg);
    hw(0x3022, (uint8_t)(v >> 8));
    hw(0x3023, (uint8_t)v);
    hw(0x3026, 0x10);
    uint8_t st = 0;
    for (uint64_t end = now_us() + 2000; !(st = hr(0x0108) & 3) && now_us() < end; ) { }
    hw(0x0108, st);
    if (st != 2) phy_i2c_errors++;
}

static void phy_power_off(void) {
    hmod(PHY_CONF0, C0_TXPWRON, 0);
    for (uint64_t end = now_us() + 5000; (hr(PHY_STAT0) & ST0_LOCK) && now_us() < end; ) { }
    hmod(PHY_CONF0, C0_PDDQ, C0_PDDQ);
}

static int phy_configure(uint32_t khz) {
    hmod(PHY_CONF0, C0_DATAENPOL | C0_SELDIPIF, C0_DATAENPOL);
    phy_power_off();
    hmod(PHY_CONF0, C0_SVSRET, C0_SVSRET);
    hw(0x4005, 1); hw(0x4005, 0);
    hw(0x4007, 1);
    hmod(PHY_TST0, 0x20, 0x20);
    hw(0x3020, 0x69);
    hmod(PHY_TST0, 0x20, 0);
    phy_i2c_errors = 0;
    const __typeof__(h616_mpll[0]) *mp = PICK(h616_mpll, khz);
    const __typeof__(h616_curr[0]) *cu = PICK(h616_curr, khz);
    const __typeof__(h616_cfg[0])  *cf = PICK(h616_cfg, khz);
    phy_i2c_write(0x06, mp->cpce);
    phy_i2c_write(0x15, mp->gmp);
    phy_i2c_write(0x10, cu->curr);
    phy_i2c_write(0x13, 0);
    phy_i2c_write(0x17, 3u << 1);
    phy_i2c_write(0x19, cf->term);
    phy_i2c_write(0x09, cf->sym);
    phy_i2c_write(0x0E, cf->vlev);
    phy_i2c_write(0x05, 0x8000);
    hmod(PHY_CONF0, C0_TXPWRON, C0_TXPWRON);
    hmod(PHY_CONF0, C0_PDDQ, 0);
    for (uint64_t end = now_us() + 10000; now_us() < end; )
        if (hr(PHY_STAT0) & ST0_LOCK) return 0;
    return -1;
}

static uint8_t edid[256];
static int edid_len;
static char monitor[16];
static video_mode_t modes[24];
static int nmodes;
static int hw_up, showing, plugged;
static int slept;
static video_mode_t shown;
static int sink_hdmi = 1, edid_dvi, aud_rate;
static int fixed;
// On the 4 Pro the SPI screen wins over U-Boot's HDMI, which has never lit there
static int lcd_main(void) { return fixed && lcd_on(); }

// HDMI mode (not DVI) is what carries sound. EDID never reads on the Zero3, so it's on unless switched off.
static int hdmi_mode(void) { return sink_hdmi && !edid_dvi; }

static int hpd_less;

static void ddc_setup(void) {
    hw(0x7E09, 0);
    hw(0x7E07, 0);
    hw(0x7E0C, 0xd8); hw(0x7E0E, 0xfe);
    hw(0x7E00, 0x50);
}

static int ddc_probe(void) {
    ddc_setup();
    hw(0x0105, 0x03);
    hw(0x7E01, 0);
    hw(0x7E04, 0x01);
    uint8_t st = 0;
    for (uint64_t end = now_us() + 5000; !(st & 3) && now_us() < end; ) st = hr(0x0105);
    hw(0x0105, 0x03);
    return (st & 3) == 2 && hr(0x7E03) == 0x00;
}

int hdmi_connected(void) {
    if (!hw_up) return 0;
    if (fixed) return 1;
    if (hr(PHY_STAT0) & ST0_HPD) { hpd_less = 0; return 1; }
    hpd_less = ddc_probe();
    return hpd_less;
}

static int ddc_read(int block, uint8_t *out) {
    ddc_setup();
    hw(0x7E08, 0x30);
    hw(0x7E0A, (uint8_t)(block >> 1));
    for (int i = 0; i < 128; i++) {
        hw(0x0105, 0x03);
        hw(0x7E01, (uint8_t)((block & 1) * 128 + i));
        hw(0x7E04, block < 2 ? 0x01 : 0x02);
        uint8_t st = 0;
        for (uint64_t end = now_us() + 10000; !(st & 3) && now_us() < end; ) st = hr(0x0105);
        if ((st & 3) != 2) return -1;
        out[i] = hr(0x7E03);
    }
    uint8_t sum = 0;
    for (int i = 0; i < 128; i++) sum += out[i];
    return sum == 0 ? 0 : -1;
}

static int add_mode(const video_mode_t *m) {
    if (!mode_ok(m) || nmodes >= (int)(sizeof modes / sizeof modes[0])) return -1;
    video_mode_t c = *m;
    c.hz = (uint16_t)mode_hz(&c);
    for (int i = 0; i < nmodes; i++)
        if (modes[i].w == c.w && modes[i].h == c.h && modes[i].hz == c.hz) return i;
    modes[nmodes] = c;
    return nmodes++;
}

static int dtd(const uint8_t *d) {
    uint32_t clk = (uint32_t)(d[0] | d[1] << 8) * 10;
    if (!clk) {
        if (d[3] == 0xFC) {
            int n = 0;
            for (int i = 5; i < 18 && d[i] != 0x0A && n < 15; i++) monitor[n++] = (char)d[i];
            while (n && monitor[n - 1] == ' ') n--;
            monitor[n] = 0;
        }
        return -1;
    }
    if (d[17] & 0x80) return -1;
    video_mode_t m = { 0 };
    m.khz = clk;
    m.w = (uint16_t)(d[2] | (d[4] & 0xF0) << 4);
    int hbl = d[3] | (d[4] & 0x0F) << 8;
    m.h = (uint16_t)(d[5] | (d[7] & 0xF0) << 4);
    int vbl = d[6] | (d[7] & 0x0F) << 8;
    m.hfp = (uint16_t)(d[8] | (d[11] & 0xC0) << 2);
    m.hs  = (uint16_t)(d[9] | (d[11] & 0x30) << 4);
    m.vfp = (uint16_t)((d[10] >> 4) | (d[11] & 0x0C) << 2);
    m.vs  = (uint16_t)((d[10] & 0x0F) | (d[11] & 0x03) << 4);
    if (hbl <= m.hfp + m.hs || vbl <= m.vfp + m.vs) return -1;
    m.hbp = (uint16_t)(hbl - m.hfp - m.hs);
    m.vbp = (uint16_t)(vbl - m.vfp - m.vs);
    if ((d[17] & 0x18) == 0x18) { m.vpos = (d[17] >> 2) & 1; m.hpos = (d[17] >> 1) & 1; }
    return add_mode(&m);
}

static int cmp_mode(const video_mode_t *a, const video_mode_t *b) {
    long pa = (long)a->w * a->h, pb = (long)b->w * b->h;
    if (pa != pb) return pa > pb ? -1 : 1;
    int da = a->hz > 60 ? a->hz - 60 : 60 - a->hz, db = b->hz > 60 ? b->hz - 60 : 60 - b->hz;
    return da < db ? -1 : da > db ? 1 : 0;
}

static void read_monitor(void) {
    nmodes = 0; monitor[0] = 0; edid_len = 0; edid_dvi = 0;
    int ok = -1;
    for (int t = 0; t < 3 && ok; t++) ok = ddc_read(0, edid);
    static const uint8_t hdr[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    if (ok == 0 && !memcmp(edid, hdr, 8)) {
        edid_len = 128;
        if (edid[126] && ddc_read(1, edid + 128) == 0) edid_len = 256;
        int pref = -1;
        for (int i = 0; i < 4; i++) {
            int k = dtd(edid + 54 + i * 18);
            if (pref < 0 && k >= 0) pref = k;
        }
        if (edid[35] & 0x20) add_mode(known_mode(640, 480, 60));
        if (edid[35] & 0x01) add_mode(known_mode(800, 600, 60));
        if (edid[36] & 0x08) add_mode(known_mode(1024, 768, 60));
        for (int i = 0; i < 8; i++) {
            const uint8_t *s = edid + 38 + i * 2;
            if (s[0] <= 1) continue;
            int w = (s[0] + 31) * 8, hz = (s[1] & 0x3F) + 60, a = s[1] >> 6;
            int h = a == 0 ? w * 10 / 16 : a == 1 ? w * 3 / 4 : a == 2 ? w * 4 / 5 : w * 9 / 16;
            const video_mode_t *m = known_mode(w, h, hz);
            if (m) add_mode(m);
        }
        edid_dvi = 1;
        if (edid_len == 256 && edid[128] == 0x02) {
            const uint8_t *c = edid + 128;
            int end = c[2] >= 4 && c[2] <= 127 ? c[2] : 4;
            for (int p = 4; p < end; p += 1 + (c[p] & 31)) {
                if ((c[p] >> 5) == 3 && (c[p] & 31) >= 3 && c[p + 1] == 0x03 && c[p + 2] == 0x0C && c[p + 3] == 0) edid_dvi = 0;
                if ((c[p] >> 5) != 2) continue;
                for (int i = 1; i <= (c[p] & 31) && p + i < end; i++) {
                    int vic = c[p + i] & 0x7F;
                    for (unsigned j = 0; j < sizeof vics / sizeof vics[0]; j++)
                        if (vics[j].vic == vic) add_mode(known_mode(vics[j].w, vics[j].h, vics[j].hz));
                }
            }
            for (int p = end; p + 18 <= 127; p += 18) dtd(c + p);
        }
        video_mode_t first = pref >= 0 ? modes[pref] : (video_mode_t){ 0 };
        for (int i = 1; i < nmodes; i++)
            for (int j = i; j > 0 && cmp_mode(&modes[j], &modes[j - 1]) < 0; j--) {
                video_mode_t t = modes[j]; modes[j] = modes[j - 1]; modes[j - 1] = t;
            }
        if (pref >= 0) {
            int k = 0;
            while (k < nmodes && !(modes[k].w == first.w && modes[k].h == first.h && modes[k].hz == first.hz)) k++;
            for (; k > 0; k--) modes[k] = modes[k - 1];
            modes[0] = first;
        }
    }
    if (!nmodes) {
        add_mode(known_mode(1280, 720, 60));
        add_mode(known_mode(480, 320, 60));
        add_mode(known_mode(800, 480, 59));
        add_mode(known_mode(640, 480, 60));
        add_mode(known_mode(1024, 600, 60));
        add_mode(known_mode(1024, 768, 60));
        add_mode(known_mode(1920, 1080, 60));
        kprintf("[hdmi] no EDID from the monitor: offering the usual sizes and the LCD ones\n");
    }
    kprintf("[hdmi] monitor \"%s\": %d modes, prefers %dx%d at %d Hz%s\n", monitor[0] ? monitor : "?",
            nmodes, modes[0].w, modes[0].h, modes[0].hz, hpd_less ? " (no hot-plug signal: found over DDC)" : "");
}

#define R_PIO_BASE  0x07022000u

static void pmic_sda_high(void) { w32(R_PIO_BASE + 0x00, r32(R_PIO_BASE + 0x00) & ~(0xFu << 0)); }
static void pmic_sda_low(void)  { uint32_t v = r32(R_PIO_BASE + 0x00) & ~(0xFu << 0); w32(R_PIO_BASE + 0x00, v | (1u << 0)); w32(R_PIO_BASE + 0x10, r32(R_PIO_BASE + 0x10) & ~(1u << 0)); }
static void pmic_scl_high(void) { w32(R_PIO_BASE + 0x00, r32(R_PIO_BASE + 0x00) & ~(0xFu << 4)); }
static void pmic_scl_low(void)  { uint32_t v = r32(R_PIO_BASE + 0x00) & ~(0xFu << 4); w32(R_PIO_BASE + 0x00, v | (1u << 4)); w32(R_PIO_BASE + 0x10, r32(R_PIO_BASE + 0x10) & ~(1u << 1)); }
static int  pmic_sda_read(void) { return (r32(R_PIO_BASE + 0x10) >> 0) & 1; }
static int  pmic_scl_read(void) { return (r32(R_PIO_BASE + 0x10) >> 1) & 1; }

static void pmic_i2c_delay(void) { delay_us(5); }

static void pmic_i2c_start(void) {
    pmic_sda_high(); pmic_scl_high(); pmic_i2c_delay();
    pmic_sda_low(); pmic_i2c_delay();
    pmic_scl_low(); pmic_i2c_delay();
}
static void pmic_i2c_stop(void) {
    pmic_sda_low(); pmic_i2c_delay();
    pmic_scl_high(); pmic_i2c_delay();
    pmic_sda_high(); pmic_i2c_delay();
}
static int pmic_i2c_write_byte(uint8_t b) {
    for (int i = 7; i >= 0; i--) {
        if (b & (1u << i)) pmic_sda_high(); else pmic_sda_low();
        pmic_i2c_delay();
        pmic_scl_high(); pmic_i2c_delay();
        pmic_scl_low(); pmic_i2c_delay();
    }
    pmic_sda_high(); pmic_i2c_delay();
    pmic_scl_high(); pmic_i2c_delay();
    int ack = !pmic_sda_read();
    pmic_scl_low(); pmic_i2c_delay();
    return ack;
}

static void pmic_enable_dldo1(void) {
    set32(0x07010028u, (1u << 0) | (1u << 6));
    set32(0x070100B0u, (1u << 0) | (1u << 6));
    delay_ms(1);
    pmic_i2c_start();
    pmic_i2c_write_byte(0x36 << 1);
    pmic_i2c_write_byte(0x17);
    pmic_i2c_write_byte(0x1C);
    pmic_i2c_stop();
    pmic_i2c_start();
    pmic_i2c_write_byte(0x36 << 1);
    pmic_i2c_write_byte(0x10);
    pmic_i2c_write_byte(0x1F);
    pmic_i2c_stop();
    kprintf("[hdmi] pmic: DLDO1 on at 3.3 V (HDMI PHY rail)\n");
}

// The A733: U-Boot put a picture up and left us its framebuffer. No mode changes, no hot plug.
// The A733's pixel clock is hdmi-tv: PLL_VIDEO0 (24 MHz x N) / 4x div / M / P.
// Over the TCON's frame size that's the refresh U-Boot ended up with.
#define A7_PLL_VIDEO0 0x02002120u
#define A7_HDMI_TV    0x02003684u
#define A7_TCON_TV0   0x05730000u
static void fixed_timing(void) {
    if (g_plat != PLAT_A733) return;
    uint32_t pll = r32(A7_PLL_VIDEO0), tv = r32(A7_HDMI_TV);
    uint32_t ht = ((r32(A7_TCON_TV0 + 0xA0) >> 16) & 0x1FFF) + 1;
    uint32_t vt = ((r32(A7_TCON_TV0 + 0xA4) >> 16) & 0x1FFF) / 2;
    if (!(pll & (1u << 31)) || (pll & 3) || !(tv & (1u << 31)) || ((tv >> 24) & 7) || ht < 2 || !vt) return;
    uint64_t f = 24000000ull * (((pll >> 8) & 0xFF) + 1) / (((pll >> 20) & 7) + 1)
                 / ((tv & 0x1F) + 1) / (((tv >> 8) & 0x1F) + 1);
    shown.khz = (uint32_t)(f / 1000);
    shown.hz = (uint16_t)((f + (uint64_t)ht * vt / 2) / ((uint64_t)ht * vt));
}

static int fixed_init(void) {
    if (!g_bootfb.base) {
        kprintf("[hdmi] U-Boot left no framebuffer, so HDMI stays dark (Screen Sharing still works)\n");
        return -1;
    }
    fixed = hw_up = plugged = showing = 1;
    memset(&shown, 0, sizeof shown);
    shown.w = (uint16_t)g_bootfb.w; shown.h = (uint16_t)g_bootfb.h;
    fixed_timing();
    modes[0] = shown; nmodes = 1;
    screen_fixed((uint32_t *)(uintptr_t)g_bootfb.base, g_bootfb.w, g_bootfb.h);
    if (shown.hz)
        kprintf("[hdmi] U-Boot's %dx%d framebuffer at %lx, %u.%02u MHz, %d Hz\n", g_bootfb.w, g_bootfb.h,
                (unsigned long)g_bootfb.base, shown.khz / 1000, shown.khz % 1000 / 10, shown.hz);
    else kprintf("[hdmi] U-Boot's %dx%d framebuffer at %lx\n", g_bootfb.w, g_bootfb.h, (unsigned long)g_bootfb.base);
    return 0;
}

int hdmi_init(void) {
    if (g_plat == PLAT_A733 || (g_plat == PLAT_QEMU && g_bootfb.base)) return fixed_init();
    if (g_plat != PLAT_H618) return -1;
    pmic_enable_dldo1();
    clocks_on();
    pixel_clock(148500);
    set32(HDMI_PHY + 0x04, 1u << 31);
    w32(HDMI_PHY + 0x04, (r32(HDMI_PHY + 0x04) & 0xFFFF) | 0x80C00000u);
    if (hr(0x0000) == 0 && hr(0x0002) == 0) { kprintf("[hdmi] the controller doesn't answer\n"); return -1; }
    hw(0x01FF, 0x03);
    hw(0x7E05, 0x08); hw(0x7E06, 0x88);
    hw(0x3027, 0x08); hw(0x3028, 0x88);
    hw(0x3006, (uint8_t)~0x02);
    hw(0x3007, 0x12);
    hw(0x0104, 0x01);
    hmod(PHY_CONF0, C0_ENHPDRX, C0_ENHPDRX);
    hw_up = 1;
    kprintf("[hdmi] DesignWare HDMI %02x%02x, PHY type %02x\n", hr(0x0001), hr(0x0000), hr(0x0006));
    delay_ms(20);
    kprintf("[hdmi] PHY_CONF0 %02x PHY_STAT0 %02x REXT %08x\n",
            hr(PHY_CONF0), hr(PHY_STAT0), r32(HDMI_PHY + 0x04));
    plugged = hdmi_connected();
    if (plugged) read_monitor();
    else kprintf("[hdmi] nothing on the HDMI port\n");
    return 0;
}

int hdmi_modes(const video_mode_t **m) { *m = modes; return plugged ? nmodes : 0; }
const char *hdmi_monitor(void) { return plugged ? (monitor[0] ? monitor : "A monitor") : 0; }
const video_mode_t *hdmi_shown(void) { return showing ? &shown : 0; }

void hdmi_off(void) {
    if (!hw_up || fixed) return;
    w32(TCON_TV + 0x90, 0);
    w32(TCON_TV + 0x00, 0);
    if (showing) phy_power_off();
    showing = 0;
    screen_scanout(0);
}

int hdmi_show(const video_mode_t *m, const uint32_t *fb) {
    if (!hw_up || !m) return -1;
    if (fixed) return m->w == shown.w && m->h == shown.h ? 0 : -1;
    hdmi_off();
    pixel_clock(m->khz);

    uint32_t ht = m->w + m->hfp + m->hs + m->hbp, vt = m->h + m->vfp + m->vs + m->vbp;
    uint32_t size = ((uint32_t)(m->h - 1) << 16) | (uint32_t)(m->w - 1);

    w32(TCON_TOP + 0x1C, (3u << 4) | 2u);
    w32(TCON_TOP + 0x20, (1u << 28) | (1u << 20));

    w32(DE_TOP + 0x00, 1);
    w32(DE_TOP + 0x0C, 1);
    w32(DE_TOP + 0x08, size);
    w32(DE_UI + 0x00, (0xFFu << 24) | (4u << 8) | (1u << 1) | 1u);
    w32(DE_UI + 0x04, size);
    w32(DE_UI + 0x08, 0);
    w32(DE_UI + 0x0C, (uint32_t)m->w * 4);
    w32(DE_UI + 0x10, (uint32_t)(uintptr_t)fb);
    w32(DE_UI + 0x80, 0);
    w32(DE_UI + 0x88, size);
    w32(DE_BLD + 0x00, (1u << 8) | 1u);
    w32(DE_BLD + 0x04, 0xFF000000u);
    w32(DE_BLD + 0x08, size);
    w32(DE_BLD + 0x0C, 0);
    w32(DE_BLD + 0x80, 1);
    w32(DE_BLD + 0x84, 0);
    w32(DE_BLD + 0x88, 0xFF000000u);
    w32(DE_BLD + 0x8C, size);
    for (int i = 0; i < 4; i++) w32(DE_BLD + 0x90 + 4 * i, 0x03010301u);
    w32(DE_BLD + 0xFC, 0);
    w32(DE_TOP + 0x10, 1);

    int delay = (int)(vt - m->h) - 2;
    if (delay > 30) delay = 30;
    w32(TCON_TV + 0x90, (uint32_t)delay << 4);
    w32(TCON_TV + 0x94, ((uint32_t)(m->w - 1) << 16) | (uint32_t)(m->h - 1));
    w32(TCON_TV + 0x98, ((uint32_t)(m->w - 1) << 16) | (uint32_t)(m->h - 1));
    w32(TCON_TV + 0x9C, ((uint32_t)(m->w - 1) << 16) | (uint32_t)(m->h - 1));
    w32(TCON_TV + 0xA0, ((ht - 1) << 16) | (uint32_t)(m->hs + m->hbp - 1));
    w32(TCON_TV + 0xA4, ((vt * 2) << 16) | (uint32_t)(m->vs + m->vbp - 1));
    w32(TCON_TV + 0xA8, ((uint32_t)(m->hs - 1) << 16) | (uint32_t)(m->vs - 1));
    w32(TCON_TV + 0xF0, (1u << 26) | (m->hpos ? 1u << 25 : 0) | (m->vpos ? 1u << 24 : 0));
    w32(TCON_TV + 0x00, (1u << 31) | 1u);
    set32(TCON_TV + 0x90, 1u << 31);

    hw(0x1000, (uint8_t)((m->vpos ? 0x40 : 0) | (m->hpos ? 0x20 : 0) | 0x10 | (hdmi_mode() ? 0x08 : 0)));
    hw(0x1001, (uint8_t)m->w); hw(0x1002, (uint8_t)(m->w >> 8));
    hw(0x1003, (uint8_t)(ht - m->w)); hw(0x1004, (uint8_t)((ht - m->w) >> 8));
    hw(0x1005, (uint8_t)m->h); hw(0x1006, (uint8_t)(m->h >> 8));
    hw(0x1007, (uint8_t)(vt - m->h));
    hw(0x1008, (uint8_t)m->hfp); hw(0x1009, (uint8_t)(m->hfp >> 8));
    hw(0x100A, (uint8_t)m->hs); hw(0x100B, (uint8_t)(m->hs >> 8));
    hw(0x100C, (uint8_t)m->vfp);
    hw(0x100D, (uint8_t)m->vs);
    uint32_t pk = pll_khz ? pll_khz : m->khz;
    int locked = -1;
    for (int i = 0; i < 2; i++) locked = phy_configure(pk);
    kprintf("[hdmi] PHY at %u kHz: %s, %d I2C errors, PHY_STAT0 %02x CONF0 %02x\n", pk,
            locked == 0 ? "locked" : "PLL NOT LOCKED", phy_i2c_errors, hr(PHY_STAT0), hr(PHY_CONF0));
    hw(0x4001, 0x7E);
    hw(0x4001, 0x7C);
    hw(0x1011, 12); hw(0x1012, 32); hw(0x1013, 1);
    hw(0x1014, 0x0b); hw(0x1015, 0x16); hw(0x1016, 0x21);
    hw(0x4004, 0);
    hw(0x0801, 4 << 4);
    hw(0x0802, 0x27);
    hw(0x0803, 0);
    hw(0x0804, 0x47);
    hw(0x0200, 0x01);
    hw(0x0201, 0x07);
    for (uint32_t r = 0x0202; r <= 0x0207; r++) hw(r, 0);
    hmod(0x5000, 0x04, 0x00);
    hmod(0x5000, 0x01, hdmi_mode() ? 0x01 : 0x00);
    if (hdmi_mode()) {
        // AVI infoframe: full-range RGB, or a TV shows our blacks grey.
        int vic = 0, hz = mode_hz(m), pa = m->w * 3 == m->h * 4 ? 1 : m->w * 9 == m->h * 16 ? 2 : 0;
        for (unsigned j = 0; j < sizeof vics / sizeof vics[0]; j++)
            if (vics[j].w == m->w && vics[j].h == m->h && vics[j].hz == hz) { vic = vics[j].vic; break; }
        hw(0x1019, 0x40);
        hw(0x101A, (uint8_t)(pa << 4 | 8));
        hw(0x101B, 0x08);
        hw(0x101C, (uint8_t)vic);
        hw(0x1017, 0x00);
    }
    hmod(0x5009, 0x10, 0x10);
    hmod(0x5001, 0x02, 0x02);
    hw(0x4002, (uint8_t)~0x02);
    uint8_t v = hr(0x1000);
    for (int i = 0; i < 4; i++) hw(0x1000, v);

    shown = *m;
    shown.hz = (uint16_t)mode_hz(m);
    showing = 1;
    if (aud_rate) hdmi_audio(aud_rate);
    screen_scanout(1);
    kprintf("[hdmi] showing %dx%d at %d Hz (%u.%02u MHz)\n", m->w, m->h, shown.hz,
            (unsigned)(m->khz / 1000), (unsigned)(m->khz % 1000 / 10));
    return 0;
}

int hdmi_sink_hdmi(void) { return hdmi_mode(); }

void hdmi_set_sink_hdmi(int on) {
    if (sink_hdmi == !!on) return;
    sink_hdmi = !!on;
    if (!showing || fixed) return;
    video_mode_t m = shown;
    hdmi_show(&m, g_front);
}

// Sound from the audio hub's I2S1: 2 channels, 16 bits in 32-bit slots, CTS counted by the controller.
int hdmi_audio(int rate) {
    aud_rate = rate;
    if (!hw_up || !showing || fixed) return -1;
    if (!rate || !hdmi_mode()) {
        hmod(0x4001, 0x08, 0x08);
        hw(0x3100, 0x00);
        return rate ? -1 : 0;
    }
    uint32_t n = rate == 48000 ? 6144 : rate == 44100 ? 6272 : 4096;
    if (shown.khz == 25175) n = rate == 48000 ? 6864 : rate == 44100 ? 7007 : 4576;
    hw(0x3100, 0x80);
    hw(0x4002, (uint8_t)~0x08);
    hw(0x3205, 0x00);
    hw(0x3204, 0x00);
    hw(0x3203, 0x00);
    hw(0x3202, (uint8_t)((n >> 16) & 0x0F));
    hw(0x3201, (uint8_t)(n >> 8));
    hw(0x3200, (uint8_t)n);
    hw(0x106E, rate == 48000 ? 0x02 : rate == 44100 ? 0x00 : 0x03);
    hw(0x106F, 0x02);
    hmod(0x1063, 0x01, 0x00);
    hmod(0x1025, 0x70, 0x10);
    hw(0x1027, 0x00);
    hw(0x3206, 0x04);
    hw(0x3100, 0x21);
    hw(0x3101, 0x10);
    hmod(0x4001, 0x08, 0x00);
    kprintf("[hdmi] sound on: %d Hz, N %u\n", rate, n);
    return 0;
}

int hdmi_beam_near(int y0, int y1) {
    if (!showing || fixed) return 0;
    int vt = shown.h + shown.vfp + shown.vs + shown.vbp;
    int line = (int)(r32(TCON_TV + 0xFC) & 0xFFF);
    int a = y0 - 48, b = y1 + (vt - shown.h) + 48;
    for (int k = -1; k <= 1; k++) {
        int l = line + k * vt;
        if (l >= a && l <= b) return 1;
    }
    return 0;
}

void hdmi_retarget(const uint32_t *fb) {
    if (!showing || fixed) return;
    w32(DE_UI + 0x10, (uint32_t)(uintptr_t)fb);
    w32(DE_TOP + 0x10, 1);
    screen_scanout(1);
}

typedef struct { uint16_t w, h, hz; } disp_pick_t;
static disp_pick_t pick;
static const disp_pick_t vnc_sizes[] = { { 1024, 600, 0 }, { 1280, 720, 0 }, { 1280, 800, 0 }, { 1600, 900, 0 }, { 1920, 1080, 0 } };
#define NVNC ((int)(sizeof vnc_sizes / sizeof vnc_sizes[0]))
static uint64_t last_poll;
static int hpd_seen;

int display_count(void) { return 1 + (plugged ? nmodes : NVNC); }

static disp_pick_t option(int i) {
    if (i <= 0) return (disp_pick_t){ 0, 0, 0 };
    if (plugged) return (disp_pick_t){ modes[i - 1].w, modes[i - 1].h, modes[i - 1].hz };
    return vnc_sizes[i - 1];
}

void display_label(int i, char *out, int cap) {
    if (i <= 0) {
        if (plugged && !lcd_main()) snprintf(out, (size_t)cap, "Automatic  " "\xB7" "  %d x %d", modes[0].w, modes[0].h);
        else if (lcd_on()) snprintf(out, (size_t)cap, "Automatic  " "\xB7" "  %d x %d", LCD_W, LCD_H);
        else snprintf(out, (size_t)cap, "Automatic");
        return;
    }
    disp_pick_t p = option(i);
    if (p.hz) snprintf(out, (size_t)cap, "%d x %d  " "\xB7" "  %d Hz", p.w, p.h, p.hz);
    else snprintf(out, (size_t)cap, "%d x %d", p.w, p.h);
}

int display_current(void) {
    if (!pick.w) return 0;
    for (int i = 1; i < display_count(); i++) {
        disp_pick_t p = option(i);
        if (p.w == pick.w && p.h == pick.h && (!plugged || p.hz == pick.hz)) return i;
    }
    return 0;
}

static int same_timing(const video_mode_t *a, const video_mode_t *b) {
    return a->w == b->w && a->h == b->h && a->khz == b->khz && a->hfp == b->hfp && a->hs == b->hs &&
           a->hbp == b->hbp && a->vfp == b->vfp && a->vs == b->vs && a->vbp == b->vbp;
}

static void display_apply(void) {
    const video_mode_t *m = 0;
    int w = scr_w, h = scr_h;
    if (fixed) {
        w = lcd_main() ? LCD_W : shown.w; h = lcd_main() ? LCD_H : shown.h;
        if ((scr_w != w || scr_h != h) && screen_resize(w, h) != 0) return;
        screen_scanout(!lcd_main());
        shell_request_frame();
        return;
    }
    if (plugged && nmodes) {
        m = &modes[0];
        for (int i = 0; pick.w && i < nmodes; i++)
            if (modes[i].w == pick.w && modes[i].h == pick.h && modes[i].hz == pick.hz) m = &modes[i];
        w = m->w; h = m->h;
    } else if (pick.w) {
        for (int i = 0; i < NKNOWN; i++)
            if (known[i].w == pick.w && known[i].h == pick.h) { m = &known[i]; break; }
        if (m) { w = m->w; h = m->h; }
        else { w = pick.w; h = pick.h; }
    } else if (lcd_on()) {
        w = LCD_W; h = LCD_H;
        for (int i = 0; i < NKNOWN; i++)
            if (known[i].w == LCD_W && known[i].h == LCD_H) { m = &known[i]; break; }
    } else {
        w = 1280; h = 720;
        m = 0;
        for (int i = 0; i < NKNOWN; i++)
            if (known[i].w == 1280 && known[i].h == 720) { m = &known[i]; break; }
    }
    if (showing && (!m || w != scr_w || h != scr_h)) hdmi_off();
    if ((w != scr_w || h != scr_h) && screen_resize(w, h) != 0) {
        kprintf("[display] no memory for %dx%d: staying at %dx%d\n", w, h, scr_w, scr_h);
        if (m && (m->w != scr_w || m->h != scr_h)) m = 0;
    }
    if (m && showing && same_timing(&shown, m)) hdmi_retarget(g_front);
    else if (m) hdmi_show(m, g_front);
    shell_request_frame();
}

void display_choose(int i) {
    pick = option(i);
    keep_put("disp", &pick, (int)sizeof pick);
    display_apply();
}

void display_restore(void) {
    int lcd = lcd_restore();
    disp_pick_t p;
    if (keep_get("disp", &p, (int)sizeof p) != (int)sizeof p || p.w > 1920 || p.h > 1200) {
        if (lcd) display_apply();
        return;
    }
    if (p.w == pick.w && p.h == pick.h && p.hz == pick.hz && !lcd) return;
    pick = p;
    display_apply();
}

void display_lcd_changed(void) { display_apply(); }

void display_start(int *w, int *h) {
    disp_pick_t p;
    if (keep_get("disp", &p, (int)sizeof p) == (int)sizeof p && p.w <= 1920 && p.h <= 1200) pick = p;
    hdmi_init();
    int lcd = 0;
    // a boot that hung bringing the panel up goes without it next time, like main.c's steps
    if (klog_step(7)) kprintf("[boot] an earlier boot hung while starting the SPI screen, so this one skips it\n");
    else lcd = lcd_start();
    klog_step(0);
    hpd_seen = plugged;
    if (lcd_main()) { *w = LCD_W; *h = LCD_H; }
    else if (plugged && nmodes) {
        const video_mode_t *m = &modes[0];
        for (int i = 0; pick.w && i < nmodes; i++)
            if (modes[i].w == pick.w && modes[i].h == pick.h && modes[i].hz == pick.hz) m = &modes[i];
        *w = m->w; *h = m->h;
    } else if (pick.w) { *w = pick.w; *h = pick.h; }
    else if (lcd) { *w = LCD_W; *h = LCD_H; }
}

void display_show(void) {
    if (hw_up) display_apply();
}

void display_poll(void) {
    if (!hw_up || fixed || now_ms() - last_poll < 500) return;
    last_poll = now_ms();
    int now = hdmi_connected();
    if (now != hpd_seen) { hpd_seen = now; return; }
    if (now == plugged) return;
    plugged = now;
    slept = 0;
    if (plugged) {
        kprintf("[hdmi] a monitor was plugged in\n");
        delay_ms(50);
        read_monitor();
        display_apply();
    } else {
        kprintf("[hdmi] the monitor was unplugged\n");
        hdmi_off();
        shell_request_frame();
    }
}

int  display_lit(void) { return !hw_up || showing || lcd_lit(); }
int  display_plugged(void) { return plugged || lcd_on(); }
int display_sleep(void) {
    int did = lcd_sleep();
    if (!hw_up || !showing || fixed) return did;
    hdmi_off();
    slept = 1;
    return 1;
}
void display_wake(void) {
    slept = 0;
    lcd_wake();
    if (hw_up && !showing) display_apply();
}

void display_status(char *out, int cap) {
    if (lcd_main() && lcd_lit()) snprintf(out, (size_t)cap, "The 3.5\" SPI screen on the header, %d x %d.", LCD_W, LCD_H);
    else if (lcd_main()) snprintf(out, (size_t)cap, "The screen is asleep. Any key, click or touch wakes it.");
    else if (fixed && shown.hz) snprintf(out, (size_t)cap, "HDMI at %d x %d and %d Hz, the screen's mode as U-Boot found it.", shown.w, shown.h, shown.hz);
    else if (fixed) snprintf(out, (size_t)cap, "HDMI at %d x %d, the mode U-Boot picked at power-on.", shown.w, shown.h);
    else if (g_plat == PLAT_QEMU) snprintf(out, (size_t)cap, "%d x %d in QEMU's window and over Screen Sharing.", scr_w, scr_h);
    else if (showing && plugged && lcd_lit()) snprintf(out, (size_t)cap, "%s on the HDMI port at %d x %d, and the SPI screen.", hdmi_monitor(), shown.w, shown.h);
    else if (showing && plugged) snprintf(out, (size_t)cap, "%s on the HDMI port, at %d x %d and %d Hz.", hdmi_monitor(), shown.w, shown.h, shown.hz);
    else if (lcd_lit()) snprintf(out, (size_t)cap, "The 3.5\" SPI screen on the header, %d x %d%s.", LCD_W, LCD_H,
                                 lcd_scaled() ? " (the screen scaled to fit)" : "");
    else if (showing) snprintf(out, (size_t)cap, "%s on the HDMI port, at %d x %d and %d Hz.", hdmi_monitor(), shown.w, shown.h, shown.hz);
    else if (slept || lcd_on()) snprintf(out, (size_t)cap, "The screen is asleep. Any key, click or touch wakes it.");
    else if (plugged) snprintf(out, (size_t)cap, "%s is plugged in, but isn't showing anything.", hdmi_monitor());
    else snprintf(out, (size_t)cap, "Nothing on the HDMI port. The screen is %d x %d, for Screen Sharing.", scr_w, scr_h);
}

static const char *hexarg(const char *s, const char *key, uint32_t *v) {
    const char *p = strstr(s, key);
    if (!p) return 0;
    p += strlen(key);
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    uint32_t x = 0; int n = 0;
    for (;; p++, n++) {
        char c = *p;
        if (c >= '0' && c <= '9') x = x * 16 + (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') x = x * 16 + (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') x = x * 16 + (uint32_t)(c - 'A' + 10);
        else break;
    }
    if (!n) return 0;
    *v = x;
    return p;
}

static int mmio_ok(uint32_t a) {
    return !(a & 3) && ((a >= 0x01000000u && a < 0x01400000u) || (a >= 0x03000000u && a < 0x03002000u) ||
                        (a >= 0x06000000u && a < 0x06520000u) || (a >= 0x07010000u && a < 0x07030000u));
}

int hdmi_debug(const char *path, char *out, int cap) {
    const char *q = strchr(path, '?');
    q = q ? q + 1 : "";
    uint32_t a, v;
    const char *p;
    if (!hw_up) return snprintf(out, (size_t)cap, "HDMI isn't up (platform %d)\n", g_plat);
    if (fixed && g_plat == PLAT_A733)
        return snprintf(out, (size_t)cap, "U-Boot's framebuffer: %dx%d, stride %d, at %lx (%lu KiB)\n"
                        "pixel clock %u kHz, %d Hz\nPLL_VIDEO0 %08x  HDMI_TV %08x\n"
                        "TCON_TV0 ctl %08x  size %08x  ht %08x  vt %08x  sync %08x\n",
                        g_bootfb.w, g_bootfb.h, g_bootfb.stride, (unsigned long)g_bootfb.base,
                        (unsigned long)(g_bootfb.size >> 10), shown.khz, shown.hz,
                        r32(A7_PLL_VIDEO0), r32(A7_HDMI_TV), r32(A7_TCON_TV0 + 0x90), r32(A7_TCON_TV0 + 0x9C),
                        r32(A7_TCON_TV0 + 0xA0), r32(A7_TCON_TV0 + 0xA4), r32(A7_TCON_TV0 + 0xA8));
    if (fixed) return snprintf(out, (size_t)cap, "U-Boot's framebuffer: %dx%d, stride %d, at %lx (%lu KiB)\n",
                               g_bootfb.w, g_bootfb.h, g_bootfb.stride, (unsigned long)g_bootfb.base,
                               (unsigned long)(g_bootfb.size >> 10));
    if ((p = hexarg(q, "wb=", &a)) && *p == ',' && hexarg(p, ",", &v) && a < 0x10000) {
        hw(a, (uint8_t)v);
        return snprintf(out, (size_t)cap, "HDMI+%04x <- %02x, now %02x\n", a, v & 0xFF, hr(a));
    }
    if (hexarg(q, "rb=", &a) && a < 0x10000) return snprintf(out, (size_t)cap, "HDMI+%04x = %02x\n", a, hr(a));
    if ((p = hexarg(q, "w=", &a)) && *p == ',' && hexarg(p, ",", &v)) {
        if (!mmio_ok(a)) return snprintf(out, (size_t)cap, "%08x: not a display register\n", a);
        w32(a, v);
        return snprintf(out, (size_t)cap, "%08x <- %08x, now %08x\n", a, v, r32(a));
    }
    if (hexarg(q, "r=", &a)) {
        if (!mmio_ok(a)) return snprintf(out, (size_t)cap, "%08x: not a display register\n", a);
        return snprintf(out, (size_t)cap, "%08x = %08x\n", a, r32(a));
    }
    int n = 0;
    if (!strcmp(q, "ddc")) {
        plugged = hdmi_connected();
        n += snprintf(out + n, (size_t)(cap - n), "connected: %d (HPD %d, by DDC %d)\n", plugged,
                      !!(hr(PHY_STAT0) & ST0_HPD), hpd_less);
        if (plugged) { read_monitor(); hpd_seen = plugged; }
        display_apply();
    } else if (!strcmp(q, "show")) {
        if (showing) { video_mode_t m = shown; hdmi_off(); hdmi_show(&m, g_front); }
        else display_apply();
    } else if (!strcmp(q, "off")) hdmi_off();
    n += snprintf(out + n, (size_t)(cap - n),
        "controller %02x%02x  PHY type %02x  plugged %d (by DDC %d)  showing %d",
        hr(0x0001), hr(0x0000), hr(0x0006), plugged, hpd_less, showing);
    if (showing) n += snprintf(out + n, (size_t)(cap - n), " %dx%d@%d (%u kHz, PLL gives %u kHz)",
                               shown.w, shown.h, shown.hz, shown.khz, pll_khz);
    n += snprintf(out + n, (size_t)(cap - n),
        "\nmonitor \"%s\", %d modes, EDID %d bytes\n"
        "PHY_CONF0 %02x  PHY_STAT0 %02x  PHY_POL0 %02x  IH_PHY_STAT0 %02x  IH_I2CM_STAT0 %02x  IH_I2CMPHY_STAT0 %02x\n"
        "MC_CLKDIS %02x  MC_PHYRSTZ %02x  FC_INVIDCONF %02x  FC_INHACTV %d  FC_INVACTV %d  VP_CONF %02x  TX_INVID0 %02x\n"
        "glue: DBG %08x  REXT %08x\n"
        "CCU: VIDEO0 %08x  HDMI %08x  SLOW %08x  HDMI_BGR %08x  TCON_TV0 %08x  TCON_TV_BGR %08x  TCON_TOP_BGR %08x\n"
        "TCON_TOP: PORT_SEL %08x  GATE %08x\n"
        "TCON_TV0: GCTL %08x  CTL %08x  B0 %08x  B3 %08x  B4 %08x  B5 %08x  POL %08x\n"
        "DE: TOP %08x  SIZE %08x  UI ATTR %08x  UI ADDR %08x\n",
        monitor, nmodes, edid_len,
        hr(PHY_CONF0), hr(PHY_STAT0), hr(0x3007), hr(0x0104), hr(0x0105), hr(0x0108),
        hr(0x4001), hr(0x4005), hr(0x1000), hr(0x1001) | hr(0x1002) << 8, hr(0x1005) | hr(0x1006) << 8,
        hr(0x0804), hr(0x0200),
        r32(HDMI_PHY + 0x00), r32(HDMI_PHY + 0x04),
        r32(CCU + 0x040), r32(CCU + 0xB00), r32(CCU + 0xB04), r32(CCU + 0xB1C), r32(CCU + 0xB80),
        r32(CCU + 0xB9C), r32(CCU + 0xB5C),
        r32(TCON_TOP + 0x1C), r32(TCON_TOP + 0x20),
        r32(TCON_TV + 0x00), r32(TCON_TV + 0x90), r32(TCON_TV + 0x94), r32(TCON_TV + 0xA0),
        r32(TCON_TV + 0xA4), r32(TCON_TV + 0xA8), r32(TCON_TV + 0xF0),
        r32(DE_TOP + 0x00), r32(DE_TOP + 0x08), r32(DE_UI + 0x00), r32(DE_UI + 0x10));
    return n;
}
