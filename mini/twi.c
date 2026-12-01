#include <stdint.h>
#include "mini.h"
#include "twi.h"
#include "sunxi_svd.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// I2C on the H618's TWI controllers, register layout from cmsis-svd (mini/include/sunxi_svd.h).
// Default bus is TWI3 on header pins 3 (PH5, SDA) and 5 (PH4, SCK). r_i2c is the PMIC's: hands off.

#define TWI_BASE(n)  (0x05002000u + (uint32_t)(n) * 0x400u)
#define CCU_TWI_BGR  (0x03001000u + 0x91Cu)
#define PIO          0x0300B000u
#define BANK(b)      (PIO + (uint32_t)(b) * 0x24u)

#define ST_START     0x08
#define ST_RESTART   0x10
#define ST_AW_ACK    0x18
#define ST_DW_ACK    0x28
#define ST_AR_ACK    0x40
#define ST_DR_ACK    0x50
#define ST_DR_NACK   0x58

static int bus = -1;
static uintptr_t base;

static void pin(int bank, int p, int func) {
    uintptr_t cfg = BANK(bank) + (uint32_t)(p / 8) * 4u;
    int sh = (p % 8) * 4;
    w32(cfg, (r32(cfg) & ~(0xFu << sh)) | ((uint32_t)func << sh));
    uintptr_t pull = BANK(bank) + 0x1C + (uint32_t)(p / 16) * 4u;
    sh = (p % 16) * 2;
    w32(pull, (r32(pull) & ~(3u << sh)) | (1u << sh));  // pull-up, in case the board forgot
}

static int wait_flag(void) {
    for (uint32_t g = 0; g < 2000000u; g++)
        if (r32(base + TWI_CNTR) & TWI_CNTR_INT_FLAG) return (int)(r32(base + TWI_STAT) & 0xFF);
    return -1;
}

// Allwinner clears the interrupt flag by writing it as 1 (Marvell writes 0: not this one).
static int step(uint32_t extra) {
    w32(base + TWI_CNTR, TWI_CNTR_BUS_EN | TWI_CNTR_INT_FLAG | extra);
    return wait_flag();
}

static void stop(void) {
    w32(base + TWI_CNTR, TWI_CNTR_BUS_EN | TWI_CNTR_M_STP | TWI_CNTR_INT_FLAG);
    for (uint32_t g = 0; g < 200000u && (r32(base + TWI_CNTR) & TWI_CNTR_M_STP); g++) { }
}

int twi_init(int n) {
    if (g_plat != PLAT_H618 || n < 0 || n > 4) return -1;
    base = TWI_BASE(n);
    set32(CCU_TWI_BGR, (1u << n) | (1u << (16 + n)));
    if (n == 3) { pin(7, 4, 5); pin(7, 5, 5); }
    else if (n == 0) { pin(8, 5, 4); pin(8, 6, 4); }  // PI5/PI6
    w32(base + TWI_SRST, TWI_SRST_SOFT_RST);
    for (int g = 0; g < 100000 && (r32(base + TWI_SRST) & TWI_SRST_SOFT_RST); g++) { }
    // 24 MHz APB2 / (10 * (11 + 1) * 2^1) = 100 kHz.
    w32(base + TWI_CCR, (11u << TWI_CCR_CLK_M_SHIFT) | (1u << TWI_CCR_CLK_N_SHIFT));
    w32(base + TWI_EFR, 0);
    w32(base + TWI_CNTR, TWI_CNTR_BUS_EN);
    bus = n;
    return 0;
}

int twi_bus(void) { return bus; }

// Write wlen bytes, then (repeated start) read rlen. Either may be 0. Returns 0 or a status code.
int twi_xfer(uint8_t addr, const uint8_t *w, int wlen, uint8_t *r, int rlen) {
    if (bus < 0) return -1;
    int st = step(TWI_CNTR_M_STA);
    if (st != ST_START) { stop(); return st < 0 ? -1 : st; }
    if (wlen || !rlen) {
        w32(base + TWI_DATA, (uint32_t)addr << 1);
        if ((st = step(0)) != ST_AW_ACK) { stop(); return st; }
        for (int i = 0; i < wlen; i++) {
            w32(base + TWI_DATA, w[i]);
            if ((st = step(0)) != ST_DW_ACK) { stop(); return st; }
        }
        if (rlen && (st = step(TWI_CNTR_M_STA)) != ST_RESTART) { stop(); return st; }
    }
    if (rlen) {
        w32(base + TWI_DATA, ((uint32_t)addr << 1) | 1u);
        if ((st = step(0)) != ST_AR_ACK) { stop(); return st; }
        for (int i = 0; i < rlen; i++) {
            st = step(i + 1 < rlen ? TWI_CNTR_A_ACK : 0);
            if (st != ST_DR_ACK && st != ST_DR_NACK) { stop(); return st; }
            r[i] = (uint8_t)r32(base + TWI_DATA);
        }
    }
    stop();
    return 0;
}

int twi_probe(uint8_t addr) { return twi_xfer(addr, 0, 0, 0, 0) == 0; }

static int rd(uint8_t a, uint8_t reg, uint8_t *buf, int n) { return twi_xfer(a, &reg, 1, buf, n); }
static int wr2(uint8_t a, uint8_t reg, uint8_t v) { uint8_t b[2] = { reg, v }; return twi_xfer(a, b, 2, 0, 0); }

static void spin_ms(int ms) { uint64_t t = now_ms(); while (now_ms() - t < (uint64_t)ms) { } }

// ---- the chips ----

static int bme280(uint8_t a, char *o, int cap) {
    uint8_t id = 0, c[26], h[7], d[8];
    if (rd(a, 0xD0, &id, 1) || (id != 0x60 && id != 0x58)) return 0;
    if (rd(a, 0x88, c, 26)) return 0;
    wr2(a, 0xF2, 0x01);  // humidity x1
    wr2(a, 0xF4, 0x25);  // temp x1, pressure x1, forced mode
    spin_ms(12);
    if (rd(a, 0xF7, d, 8)) return 0;
    int32_t T1 = c[0] | c[1] << 8, T2 = (int16_t)(c[2] | c[3] << 8), T3 = (int16_t)(c[4] | c[5] << 8);
    int32_t adc_T = d[3] << 12 | d[4] << 4 | d[5] >> 4, adc_P = d[0] << 12 | d[1] << 4 | d[2] >> 4;
    int32_t v1 = ((((adc_T >> 3) - (T1 << 1))) * T2) >> 11;
    int32_t v2 = (((((adc_T >> 4) - T1) * ((adc_T >> 4) - T1)) >> 12) * T3) >> 14;
    int32_t tfine = v1 + v2, t = (tfine * 5 + 128) >> 8;
    int64_t P[10];
    P[1] = (uint16_t)(c[6] | c[7] << 8);
    for (int i = 2; i <= 9; i++) P[i] = (int16_t)(c[6 + (i - 1) * 2] | c[7 + (i - 1) * 2] << 8);
    int64_t p1 = (int64_t)tfine - 128000, p2 = p1 * p1 * P[6];
    p2 += (p1 * P[5]) << 17;
    p2 += P[4] << 35;
    p1 = ((p1 * p1 * P[3]) >> 8) + ((p1 * P[2]) << 12);
    p1 = (((int64_t)1 << 47) + p1) * P[1] >> 33;
    int64_t pa = 0;
    if (p1) {
        int64_t p = 1048576 - adc_P;
        p = (((p << 31) - p2) * 3125) / p1;
        p1 = (P[9] * (p >> 13) * (p >> 13)) >> 25;
        p2 = (P[8] * p) >> 19;
        pa = ((p + p1 + p2) >> 8) + (P[7] << 4);
    }
    int n = snprintf(o, (size_t)cap, "%s @%02x: %d.%02d C, %d.%02d hPa", id == 0x60 ? "BME280" : "BMP280", a,
                     t / 100, (t < 0 ? -t : t) % 100, (int)(pa / 25600), (int)(pa % 25600 * 100 / 25600));
    if (id == 0x60 && !rd(a, 0xA1, h, 1) && !rd(a, 0xE1, h + 1, 6)) {
        int32_t H1 = h[0], H2 = (int16_t)(h[1] | h[2] << 8), H3 = h[3];
        int32_t H4 = (int8_t)h[4] * 16 | (h[5] & 0xF), H5 = (int8_t)h[6] * 16 | h[5] >> 4;
        uint8_t h6 = 0, hd[2];
        rd(a, 0xE7, &h6, 1);
        if (!rd(a, 0xFD, hd, 2)) {
            int32_t adc_H = hd[0] << 8 | hd[1], x = tfine - 76800;
            x = (((((adc_H << 14) - (H4 << 20) - (H5 * x)) + 16384) >> 15) *
                 (((((((x * (int8_t)h6) >> 10) * (((x * H3) >> 11) + 32768)) >> 10) + 2097152) * H2 + 8192) >> 14));
            x -= (((((x >> 15) * (x >> 15)) >> 7) * H1) >> 4);
            x = x < 0 ? 0 : x > 419430400 ? 419430400 : x;
            n += snprintf(o + n, (size_t)(cap - n), ", %d%% RH", (int)((x >> 12) / 1024));
        }
    }
    return n;
}

static int sht3x(uint8_t a, char *o, int cap) {
    uint8_t cmd[2] = { 0x24, 0x00 }, d[6];
    if (twi_xfer(a, cmd, 2, 0, 0)) return 0;
    spin_ms(16);
    if (twi_xfer(a, 0, 0, d, 6)) return 0;
    int t = -4500 + 17500 * (d[0] << 8 | d[1]) / 65535, rh = 100 * (d[3] << 8 | d[4]) / 65535;
    return snprintf(o, (size_t)cap, "SHT3x @%02x: %d.%02d C, %d%% RH", a, t / 100, (t < 0 ? -t : t) % 100, rh);
}

static int aht20(uint8_t a, char *o, int cap) {
    uint8_t st = 0, trig[3] = { 0xAC, 0x33, 0x00 }, d[7];
    if (twi_xfer(a, 0, 0, &st, 1)) return 0;
    if (!(st & 0x08)) { uint8_t init[3] = { 0xBE, 0x08, 0x00 }; twi_xfer(a, init, 3, 0, 0); spin_ms(10); }
    if (twi_xfer(a, trig, 3, 0, 0)) return 0;
    spin_ms(80);
    if (twi_xfer(a, 0, 0, d, 7) || (d[0] & 0x80)) return 0;
    uint32_t hr = (uint32_t)d[1] << 12 | (uint32_t)d[2] << 4 | d[3] >> 4;
    uint32_t tr = (uint32_t)(d[3] & 0xF) << 16 | (uint32_t)d[4] << 8 | d[5];
    int t = (int)((int64_t)tr * 20000 / 1048576) - 5000, rh = (int)((uint64_t)hr * 100 / 1048576);
    return snprintf(o, (size_t)cap, "AHT20 @%02x: %d.%02d C, %d%% RH", a, t / 100, (t < 0 ? -t : t) % 100, rh);
}

static int bcd(uint8_t v) { return (v >> 4) * 10 + (v & 0xF); }

static int at68(uint8_t a, char *o, int cap) {
    uint8_t who = 0, t[7], tc[2];
    if (!rd(a, 0x75, &who, 1) && (who == 0x68 || who == 0x70 || who == 0x71)) {
        uint8_t d[14];
        wr2(a, 0x6B, 0x00);  // wake up
        if (rd(a, 0x3B, d, 14)) return 0;
        int ax = (int16_t)(d[0] << 8 | d[1]), ay = (int16_t)(d[2] << 8 | d[3]), az = (int16_t)(d[4] << 8 | d[5]);
        return snprintf(o, (size_t)cap, "MPU-6050 @%02x: accel %d %d %d (16384 = 1 g)", a, ax, ay, az);
    }
    if (rd(a, 0x00, t, 7)) return 0;
    int n = snprintf(o, (size_t)cap, "DS3231/DS1307 @%02x: 20%02d-%02d-%02d %02d:%02d:%02d", a, bcd(t[6]),
                     bcd(t[5] & 0x1F), bcd(t[4]), bcd(t[2] & 0x3F), bcd(t[1]), bcd(t[0] & 0x7F));
    if (!rd(a, 0x11, tc, 2) && tc[0] != 0xFF)
        n += snprintf(o + n, (size_t)(cap - n), ", %d.%02d C", (int8_t)tc[0], (tc[1] >> 6) * 25);
    return n;
}

static int lm75(uint8_t a, char *o, int cap) {
    uint8_t d[2];
    if (rd(a, 0x00, d, 2)) return 0;
    int t = (int16_t)(d[0] << 8 | d[1]) * 100 / 256;
    return snprintf(o, (size_t)cap, "LM75-style @%02x: %d.%02d C", a, t / 100, (t < 0 ? -t : t) % 100);
}

static int bh1750(uint8_t a, char *o, int cap) {
    uint8_t on = 0x01, once = 0x20, d[2];
    if (twi_xfer(a, &on, 1, 0, 0) || twi_xfer(a, &once, 1, 0, 0)) return 0;
    spin_ms(180);
    if (twi_xfer(a, 0, 0, d, 2)) return 0;
    return snprintf(o, (size_t)cap, "BH1750 @%02x: %d lux", a, (d[0] << 8 | d[1]) * 10 / 12);
}

// SSD1306 128x64: wake it and clear it, so you can see the driver found it (and so can twi_oled_*).
static uint8_t oled_addr;

static int oled_cmds(const uint8_t *c, int n) {
    uint8_t b[2] = { 0x00, 0 };
    for (int i = 0; i < n; i++) { b[1] = c[i]; if (twi_xfer(oled_addr, b, 2, 0, 0)) return -1; }
    return 0;
}

int twi_oled_page(int page, const uint8_t *cols128) {
    if (!oled_addr) return -1;
    uint8_t c[3] = { (uint8_t)(0xB0 | (page & 7)), 0x00, 0x10 };
    if (oled_cmds(c, 3)) return -1;
    uint8_t b[129];
    b[0] = 0x40;
    for (int i = 0; i < 128; i++) b[1 + i] = cols128 ? cols128[i] : 0;
    return twi_xfer(oled_addr, b, 129, 0, 0);
}

static int ssd1306(uint8_t a, char *o, int cap) {
    static const uint8_t init[] = { 0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x02,
                                    0xA1, 0xC8, 0xDA, 0x12, 0x81, 0x8F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF };
    oled_addr = a;
    if (oled_cmds(init, (int)sizeof init)) { oled_addr = 0; return 0; }
    static const uint8_t bar[128] = { [0 ... 127] = 0x18 };
    for (int p = 0; p < 8; p++) twi_oled_page(p, p == 3 ? bar : 0);
    return snprintf(o, (size_t)cap, "SSD1306 OLED @%02x: on, 128x64", a);
}

struct chip { uint8_t lo, hi; int (*fn)(uint8_t, char *, int); };
static const struct chip chips[] = {
    { 0x76, 0x77, bme280 }, { 0x44, 0x45, sht3x }, { 0x38, 0x38, aht20 }, { 0x68, 0x69, at68 },
    { 0x48, 0x4F, lm75 }, { 0x23, 0x23, bh1750 }, { 0x5C, 0x5C, bh1750 }, { 0x3C, 0x3D, ssd1306 },
};

int twi_report(char *out, int cap) {
    if (bus < 0 && twi_init(3)) return snprintf(out, (size_t)cap, "i2c: not on this board\n");
    int n = snprintf(out, (size_t)cap, "i2c bus %d (TWI%d, header pins 3/5):", bus, bus);
    int found = 0;
    uint8_t seen[128];
    for (int a = 0x08; a < 0x78; a++) {
        seen[a] = (uint8_t)twi_probe((uint8_t)a);
        if (seen[a] && n < cap - 8) { n += snprintf(out + n, (size_t)(cap - n), " %02x", a); found++; }
    }
    if (!found) n += snprintf(out + n, (size_t)(cap - n), " nothing answered");
    n += snprintf(out + n, (size_t)(cap - n), "\n");
    for (int a = 0x08; a < 0x78 && n < cap - 96; a++) {
        if (!seen[a]) continue;
        for (unsigned k = 0; k < sizeof chips / sizeof *chips; k++) {
            if (a < chips[k].lo || a > chips[k].hi) continue;
            int m = chips[k].fn((uint8_t)a, out + n, cap - n - 2);
            if (m > 0) { n += m; out[n++] = '\n'; out[n] = 0; }
            break;
        }
    }
    return n;
}
