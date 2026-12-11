#include <stdint.h>
#include "mini.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

int g_plat;
const char *g_board_name = "unknown board";
uint64_t g_ram_base = 0x40000000ull, g_ram_size = 0x40000000ull;
static int psci_hvc_conduit;
static int gic_v3;
const void *g_fdt;
bootfb_t g_bootfb;
static uint64_t cpu_mpidr[4] = { 0, 1, 2, 3 };
static char cpu_name[48] = "4 x Cortex-A53";

uint64_t psci_smc(uint64_t fn, uint64_t a, uint64_t b, uint64_t c);
uint64_t psci_hvc(uint64_t fn, uint64_t a, uint64_t b, uint64_t c);
static uint64_t psci(uint64_t fn, uint64_t a, uint64_t b, uint64_t c) {
    return psci_hvc_conduit ? psci_hvc(fn, a, b, c) : psci_smc(fn, a, b, c);
}

#define H6_UART0      0x05000000u
#define H6_PIO        0x0300B000u
#define H6_CCU        0x03001000u
#define H6_WDT        0x030090A0u
#define PIO_BANK(n)   (H6_PIO + (n) * 0x24u)
#define PIO_CFG(n, p) (PIO_BANK(n) + ((p) / 8) * 4)
#define PIO_DAT(n)    (PIO_BANK(n) + 0x10)
#define BANK_C        2

void h6_gpio_out(int bank, int pin, int val) {
    uintptr_t cfg = PIO_CFG(bank, pin);
    int sh = (pin % 8) * 4;
    w32(cfg, (r32(cfg) & ~(0xFu << sh)) | (1u << sh));
    if (val) set32(PIO_DAT(bank), 1u << pin);
    else     clr32(PIO_DAT(bank), 1u << pin);
}

static void h6_wdt_feed(void) { w32(H6_WDT + 0x10, (0x0A57u << 1) | 1u); }

// The A733: new addresses for everything, and a pin controller with 0x80 per bank.
#define A7_UART0      0x02500000u
#define A7_PIO        0x02000000u
#define A7_WDT        0x02050000u   // Allwinner's "v103": ctrl 0x0C, cfg 0x10, mode 0x14
#define A7_GICD       0x03400000u
#define A7_GICR       0x03460000u
#define A7_BANK(n)    (A7_PIO + 0x80u + (uint32_t)(n) * 0x80u)
#define A7_WDT_KEY    0x16AA0000u

static void a7_field(uintptr_t base, int pin, int bits, uint32_t v) {
    int per = 32 / bits;
    uintptr_t r = base + (uintptr_t)(pin / per) * 4;
    int sh = (pin % per) * bits;
    uint32_t m = ((1u << bits) - 1) << sh;
    w32(r, (r32(r) & ~m) | ((v << sh) & m));
}
void a733_pin_func(int bank, int pin, int func)   { a7_field(A7_BANK(bank) + 0x00, pin, 4, (uint32_t)func); }
void a733_pin_drive(int bank, int pin, int level) { a7_field(A7_BANK(bank) + 0x20, pin, 4, (uint32_t)level); }
void a733_pin_pull(int bank, int pin, int pull)   { a7_field(A7_BANK(bank) + 0x30, pin, 2, (uint32_t)pull); }
int  a733_pin_get(int bank, int pin) { return (int)(r32(A7_BANK(bank) + 0x10) >> pin) & 1; }

// Some of the A733's bus gates drop any write that doesn't carry their key, and the key
// bits always read back as 0: so it's read, key, gate, one write (Allwinner's ccu_gate.c)
#define A7_CCU        0x02002000u
void a733_gate_on(uint32_t reg, uint32_t key, uint32_t bits) {
    w32(A7_CCU + reg, r32(A7_CCU + reg) | key | bits);
}

static void a7_gpio_out(int bank, int pin, int val) {
    if (val) set32(A7_BANK(bank) + 0x10, 1u << pin);
    else     clr32(A7_BANK(bank) + 0x10, 1u << pin);
    a733_pin_func(bank, pin, 1);
}

void board_gpio_out(int bank, int pin, int val) {
    if (g_plat == PLAT_A733) a7_gpio_out(bank, pin, val);
    else if (g_plat == PLAT_H618) h6_gpio_out(bank, pin, val);
}

// The always-on pins (PL, PM) have a little pin controller of their own, 0x30 per bank.
#define A7_RPIO       0x07025000u
#define A7_RBANK(n)   (A7_RPIO + (uint32_t)(n) * 0x30u)
void a733_rpin_func(int bank, int pin, int func) { a7_field(A7_RBANK(bank) + 0x00, pin, 4, (uint32_t)func); }
static void rpin_pull(int bank, int pin, int pull) { a7_field(A7_RBANK(bank) + 0x24, pin, 2, (uint32_t)pull); }
int  a733_rpin_get(int bank, int pin) { return (int)(r32(A7_RBANK(bank) + 0x10) >> pin) & 1; }
void a733_rpin_out(int bank, int pin, int val) {
    if (val) set32(A7_RBANK(bank) + 0x10, 1u << pin);
    else     clr32(A7_RBANK(bank) + 0x10, 1u << pin);
    a733_rpin_func(bank, pin, 1);
}

// The AXP8191 PMIC sits on PL0 (clock) and PL1 (data). Mini wiggles them by hand, slowly,
// and puts the pins back as it found them when it's done.
#define PMIC_SCL 0
#define PMIC_SDA 1
static void i2c_line(int pin, int high) {
    if (high) a733_rpin_func(0, pin, 0);
    else { clr32(A7_RBANK(0) + 0x10, 1u << pin); a733_rpin_func(0, pin, 1); }
    delay_us(5);
}
static void i2c_clock_up(void) {
    i2c_line(PMIC_SCL, 1);
    for (int i = 0; i < 100 && !a733_rpin_get(0, PMIC_SCL); i++) delay_us(5);   // it may stretch
}
static void i2c_start(void) { i2c_line(PMIC_SDA, 1); i2c_clock_up(); i2c_line(PMIC_SDA, 0); i2c_line(PMIC_SCL, 0); }
static void i2c_stop(void)  { i2c_line(PMIC_SDA, 0); i2c_clock_up(); i2c_line(PMIC_SDA, 1); }
static int i2c_put(uint8_t b) {
    for (int i = 7; i >= 0; i--) { i2c_line(PMIC_SDA, (b >> i) & 1); i2c_clock_up(); i2c_line(PMIC_SCL, 0); }
    i2c_line(PMIC_SDA, 1);
    i2c_clock_up();
    int ack = !a733_rpin_get(0, PMIC_SDA);
    i2c_line(PMIC_SCL, 0);
    return ack;
}
static uint8_t i2c_get(void) {
    uint8_t v = 0;
    i2c_line(PMIC_SDA, 1);
    for (int i = 0; i < 8; i++) { i2c_clock_up(); v = (uint8_t)(v << 1 | a733_rpin_get(0, PMIC_SDA)); i2c_line(PMIC_SCL, 0); }
    i2c_clock_up(); i2c_line(PMIC_SCL, 0);   // no ack: one byte is all we want
    return v;
}
static int pmic_rd(int addr, uint8_t reg, uint8_t *v) {
    i2c_start();
    int ok = i2c_put((uint8_t)(addr << 1)) && i2c_put(reg);
    if (ok) { i2c_start(); ok = i2c_put((uint8_t)(addr << 1 | 1)); if (ok) *v = i2c_get(); }
    i2c_stop();
    return ok ? 0 : -1;
}
static int pmic_wr(int addr, uint8_t reg, uint8_t v) {
    i2c_start();
    int ok = i2c_put((uint8_t)(addr << 1)) && i2c_put(reg) && i2c_put(v);
    i2c_stop();
    return ok ? 0 : -1;
}

static uint32_t pmic_cfg, pmic_pull;
static void pmic_open(void) {
    pmic_cfg = r32(A7_RBANK(0)); pmic_pull = r32(A7_RBANK(0) + 0x24);
    rpin_pull(0, PMIC_SCL, 1); rpin_pull(0, PMIC_SDA, 1);
    i2c_line(PMIC_SDA, 1);
    for (int i = 0; i < 9; i++) { i2c_line(PMIC_SCL, 0); i2c_clock_up(); }   // free a stuck bus
    i2c_stop();
}
static void pmic_close(void) { w32(A7_RBANK(0), pmic_cfg); w32(A7_RBANK(0) + 0x24, pmic_pull); }

// The audio jack's codec bus (TWI7, PJ22/PJ23) runs off bldo2. Orange Pi's kernel switches it on
// at whatever voltage it already holds, and so does Mini, and only between 1.8 and 3.3 V.
int a733_audio_rail(void) {
    if (g_plat != PLAT_A733) return -1;
    pmic_open();
    const int addr = 0x36;
    uint8_t en = 0, b2 = 0;
    int bad = pmic_rd(addr, 0x20, &en) | pmic_rd(addr, 0x2B, &b2);
    int mv = 500 + (b2 & 0x1F) * 100;
    if (bad) kprintf("[pmic] the AXP8191 didn't answer: leaving bldo2 as it is\n");
    else if (en & 0x80) kprintf("[pmic] bldo2 on at %d mV\n", mv);
    else if (mv < 1800 || mv > 3300) kprintf("[pmic] bldo2 off at %d mV: an odd voltage, so it stays off\n", mv);
    else {
        pmic_wr(addr, 0x20, (uint8_t)(en | 0x80));
        delay_ms(5);
        pmic_rd(addr, 0x20, &en);
        kprintf("[pmic] bldo2 was off, now %s at %d mV\n", (en & 0x80) ? "on" : "still off", mv);
    }
    pmic_close();
    return bad || !(en & 0x80) ? -1 : 0;
}

// Wi-Fi and Bluetooth hang off two 1.8 V rails: bldo5 feeds the PG pins, cldo1 the PM ones.
// Only ever bldo5 and cldo1, and only to switch on one that's off at 1.8 V; bldo1 also feeds
// the PCIe side and stays alone.
int a733_wifi_rails(void) {
    if (g_plat != PLAT_A733) return -1;
    pmic_open();
    const int addr = 0x36;
    uint8_t type = 0, en = 0, b5 = 0, c1 = 0;
    int bad = pmic_rd(addr, 0x03, &type) | pmic_rd(addr, 0x21, &en) | pmic_rd(addr, 0x2E, &b5) | pmic_rd(addr, 0x2F, &c1);
    if (bad) kprintf("[pmic] the AXP8191 didn't answer at %02x: leaving the Wi-Fi rails as they are\n", addr);
    else {
        kprintf("[pmic] AXP8191 (type %02x): bldo5 %s at %d mV, cldo1 %s at %d mV\n", type,
                (en & 4) ? "on" : "off", 500 + (b5 & 0x1F) * 100, (en & 8) ? "on" : "off", 500 + (c1 & 0x1F) * 100);
        uint8_t want = en;
        if (!(en & 4)) { pmic_wr(addr, 0x2E, (uint8_t)((b5 & ~0x1F) | 13)); want |= 4; }
        if (!(en & 8) && (c1 & 0x1F) == 13) want |= 8;
        if (want != en) {
            pmic_wr(addr, 0x21, want);
            delay_ms(5);
            pmic_rd(addr, 0x21, &en); pmic_rd(addr, 0x2E, &b5);
            kprintf("[pmic] now bldo5 %s at %d mV, cldo1 %s\n", (en & 4) ? "on" : "off",
                    500 + (b5 & 0x1F) * 100, (en & 8) ? "on" : "off");
        }
    }
    pmic_close();
    return bad ? -1 : 0;
}

static void a7_wdt_feed(void) { w32(A7_WDT + 0x0C, (0x0A57u << 1) | 1u); }

static uintptr_t uart16550(void) { return g_plat == PLAT_A733 ? A7_UART0 : H6_UART0; }

#define PL011         0x09000000u

void uart_putc(char c) {
    if (g_plat == PLAT_H618 || g_plat == PLAT_A733) {
        uintptr_t u = uart16550();
        for (int i = 0; i < 100000 && !(r32(u + 0x14) & 0x20); i++) { }
        w32(u, (uint8_t)c);
    } else if (g_plat == PLAT_QEMU) {
        for (int i = 0; i < 100000 && (r32(PL011 + 0x18) & 0x20); i++) { }
        w32(PL011, (uint8_t)c);
    }
}

int uart_getc(void) {
    if (g_plat == PLAT_H618 || g_plat == PLAT_A733) {
        uintptr_t u = uart16550();
        return (r32(u + 0x14) & 1) ? (int)(r32(u) & 0xFF) : -1;
    }
    if (g_plat == PLAT_QEMU) return (r32(PL011 + 0x18) & 0x10) ? -1 : (int)(r32(PL011) & 0xFF);
    return -1;
}

static int big_core(const void *fdt, int node) {
    const char *c = fdt_node_str(fdt, node, "compatible");
    if (c && (strstr(c, "cortex-a7") || strstr(c, "cortex-x"))) return 1;
    uint32_t dmips = 0;
    return fdt_node_u32(fdt, node, "capacity-dmips-mhz", &dmips) && dmips >= 1024;
}

static const char *core_kind(const void *fdt, int node) {
    const char *c = fdt_node_str(fdt, node, "compatible");
    const char *k = c ? strstr(c, "cortex-") : 0;
    return k ? k + 7 : 0;
}

// Which cores the pool gets: the big ones first, then whatever else is there.
static void read_cpus(const void *fdt) {
    uint64_t me;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(me));
    me &= 0xFF00FFFFFFull;
    struct { uint64_t mpidr; int node; int big; } c[16];
    int n = 0;
    for (int node = -1, parent = -1; n < 16 && (node = fdt_find_node(fdt, node, "device_type", "cpu", &parent)) >= 0; ) {
        uint64_t reg;
        if (!fdt_node_okay(fdt, node) || !fdt_node_reg(fdt, node, parent, 0, &reg, 0)) continue;
        c[n].mpidr = reg; c[n].node = node; c[n].big = big_core(fdt, node);
        // U-Boot's A733 tree calls 400 and 500 A76s too; the chip's two are 600 and 700
        if (g_plat == PLAT_A733) c[n].big = (reg & 0xFF00) >= 0x600;
        n++;
    }
    if (n < 2) return;
    int used = 1, boot = -1;
    for (int i = 0; i < n; i++) if (c[i].mpidr == me) boot = i;
    if (boot < 0) return;
    cpu_mpidr[0] = me;
    for (int pass = 1; pass >= 0; pass--)
        for (int i = 0; i < n && used < 4; i++)
            if (i != boot && c[i].big == pass) cpu_mpidr[used++] = c[i].mpidr;
    for (int i = used; i < 4; i++) cpu_mpidr[i] = ~0ull;
    if (g_plat != PLAT_A733) return;
    int nbig = 0, nlittle = 0;
    const char *kbig = 0, *klittle = 0;
    for (int u = 0; u < used; u++)
        for (int i = 0; i < n; i++) {
            if (c[i].mpidr != cpu_mpidr[u]) continue;
            if (c[i].big) { nbig++; kbig = core_kind(fdt, c[i].node); }
            else { nlittle++; klittle = core_kind(fdt, c[i].node); }
        }
    if (nbig && nlittle && kbig && klittle)
        snprintf(cpu_name, sizeof cpu_name, "%d x Cortex-%.3s + %d x Cortex-%.3s", nbig, kbig, nlittle, klittle);
    else
        snprintf(cpu_name, sizeof cpu_name, "%d cores", used);
}

// U-Boot's HDMI picture, handed over as a simple-framebuffer node in /chosen.
static void read_bootfb(const void *fdt) {
    for (int node = -1, parent = -1; (node = fdt_find_node(fdt, node, "compatible", "simple-framebuffer", &parent)) >= 0; ) {
        uint64_t base, size;
        uint32_t w = 0, h = 0, stride = 0;
        const char *fmt = fdt_node_str(fdt, node, "format");
        if (!fdt_node_okay(fdt, node) || !fdt_node_reg(fdt, node, parent, 0, &base, &size)) continue;
        if (!fdt_node_u32(fdt, node, "width", &w) || !fdt_node_u32(fdt, node, "height", &h) ||
            !fdt_node_u32(fdt, node, "stride", &stride)) continue;
        if (!fmt || (strcmp(fmt, "x8r8g8b8") && strcmp(fmt, "a8r8g8b8"))) {
            kprintf("[board] U-Boot's framebuffer is %s, and Mini only draws x8r8g8b8\n", fmt ? fmt : "?");
            continue;
        }
        if (w < 320 || h < 200 || w > 4096 || h > 2160 || stride != w * 4 || (base & 0xFFF) ||
            size < (uint64_t)stride * h || base < 0x80000000ull || base + size > 0x100000000ull) {
            kprintf("[board] U-Boot's framebuffer (%ux%u, stride %u at %lx) doesn't fit Mini\n",
                    w, h, stride, (unsigned long)base);
            continue;
        }
        if (mmu_map_fb(base, size) != 0) continue;
        g_bootfb = (bootfb_t){ base, size, (int)w, (int)h, (int)stride };
        return;
    }
}

static uint64_t boot_ms;

void board_early(uint64_t dtb) {
    const void *fdt = (const void *)(uintptr_t)dtb;
    if (fdt_valid(fdt)) {
        g_fdt = fdt;
        if (fdt_compat_has(fdt, "allwinner,sun50i-h618") ||
            fdt_compat_has(fdt, "allwinner,sun50i-h616")) g_plat = PLAT_H618;
        else if (fdt_compat_has(fdt, "allwinner,sun60i-a733") ||
                 fdt_compat_has(fdt, "arm,sun60iw2p1")) g_plat = PLAT_A733;
        else if (fdt_compat_has(fdt, "linux,dummy-virt")) g_plat = PLAT_QEMU;
        const char *model = fdt_model(fdt);
        uint64_t b, s;
        if (fdt_memory(fdt, &b, &s) && b == 0x40000000ull && s >= 0x10000000ull) {
            g_ram_base = b;
            g_ram_size = s > 0x40000000ull ? 0x40000000ull : s;
        }
        const char *ic = fdt_prop_str(fdt, "/intc", "compatible");
        gic_v3 = g_plat == PLAT_QEMU && ic && strstr(ic, "gic-v3");
        const char *m = fdt_prop_str(fdt, "/psci", "method");
        psci_hvc_conduit = m && strcmp(m, "hvc") == 0;
        static char model_copy[64];
        if (model) { strncpy(model_copy, model, sizeof model_copy - 1); model = model_copy; }
        if (g_plat == PLAT_H618) g_board_name = model ? model : "Allwinner H618";
        else if (g_plat == PLAT_A733) g_board_name = model ? model : "Allwinner A733";
        else if (g_plat == PLAT_QEMU) g_board_name = "QEMU virt (on your Mac)";
        read_cpus(fdt);
        if (g_plat == PLAT_A733 || g_plat == PLAT_QEMU) read_bootfb(fdt);
    } else {
        g_plat = PLAT_QEMU;
        g_board_name = "QEMU virt";
        psci_hvc_conduit = 1;
    }
    if (g_plat == PLAT_H618) {
        h6_wdt_feed();
        h6_gpio_out(BANK_C, 12, 1);
        h6_gpio_out(BANK_C, 13, 0);
    }
    if (g_plat == PLAT_A733) {
        // U-Boot leaves this one off, so arm it like the Zero3's: 16 s and then a reset.
        // A hang comes back as a warm boot, and U-Boot saves the old log as MINI.LOG.
        // (Its registers sit 4 bytes lower than the H618's: get that wrong and it's 0.5 s, unfed.)
        w32(A7_WDT + 0x14, A7_WDT_KEY | (0xBu << 4));
        a7_wdt_feed();
        w32(A7_WDT + 0x10, A7_WDT_KEY | 1);
        w32(A7_WDT + 0x14, A7_WDT_KEY | (0xBu << 4) | 1);
        a7_gpio_out(1, 6, 0);
    }
    boot_ms = now_ms();
}

#define H6_THS        0x05070400u
#define H6_SID_DATA   0x03006200u
#define H6_SYSCON     0x03000000u

static int ths_raw_mc(uint32_t r) { return 263655 - (int)r * 81; }

static void ths_init(void) {
    w32(H6_CCU + 0x9FC, r32(H6_CCU + 0x9FC) | 1u | (1u << 16));
    w32(H6_SYSCON, r32(H6_SYSCON) & ~(1u << 16));
    uint32_t a = r32(H6_SID_DATA + 0x14), b = r32(H6_SID_DATA + 0x18);
    uint16_t cal[4] = { (uint16_t)a, (uint16_t)(a >> 16), (uint16_t)b, (uint16_t)(b >> 16) };
    int calibrated = 0;
    if (cal[0]) {
        int ft = (cal[0] & 0xFFF) * 100;
        for (int i = 0; i < 4; i++) {
            int r = i == 3 ? (cal[1] >> 12) | ((cal[2] >> 12) << 4) | ((cal[3] >> 12) << 8) : cal[i + 1] & 0xFFF;
            int c = 0x800 - (ths_raw_mc((uint32_t)r) - ft) * 10 / 810;
            if (c & ~0xFFF) continue;
            uint32_t at = H6_THS + 0xA0 + (uint32_t)(i / 2) * 4, sh = (uint32_t)(i % 2) * 16;
            w32(at, (r32(at) & ~(0xFFFu << sh)) | ((uint32_t)c << sh));
            calibrated++;
        }
    }
    w32(H6_THS + 0x00, (48u - 1) | ((480u - 1) << 16));
    w32(H6_THS + 0x30, (1u << 2) | 1u);
    w32(H6_THS + 0x08, 365u << 12);
    w32(H6_THS + 0x04, 0xFu);
    kprintf("[ths] temperature sensors on, %d of 4 calibrated (factory test at %d.%d C)\n", calibrated,
            (cal[0] & 0xFFF) / 10, (cal[0] & 0xFFF) % 10);
}

int board_sensor_mc(int i) {
    if (g_plat != PLAT_H618 || i < 0 || i > 3) return -1000000;
    uint32_t r = r32(H6_THS + 0xC0 + (uint32_t)i * 4) & 0xFFF;
    if (!r) return -1000000;
    int t = ths_raw_mc(r) + 8000;
    return t < -40000 || t > 150000 ? -1000000 : t;
}

void board_init(void) {
    if (g_plat == PLAT_H618)      gic_init(0x03021000u, 0x03022000u, 0);
    else if (g_plat == PLAT_A733) gic_init(A7_GICD, A7_GICR, 1);
    else                          gic_init(0x08000000u, gic_v3 ? 0x080A0000u : 0x08010000u, gic_v3);
    timer_init();
    if (g_plat == PLAT_H618) ths_init();
}

void board_poll(void) {
    extern volatile uint64_t g_loop_ms;
    // the counter may run on through a warm reset, so the boot's two minutes count from here
    uint64_t t = now_ms();
    // in its first 5 minutes the 4 Pro gives a stuck loop 10 s, not 30: the sooner the reset,
    // the sooner U-Boot saves the log as MINI.LOG
    uint64_t stuck = g_plat == PLAT_A733 && t - boot_ms < 300000 ? 10000 : 30000;
    if (g_loop_ms ? t - g_loop_ms >= stuck : t - boot_ms >= 120000) return;
    if (g_plat == PLAT_H618) h6_wdt_feed();
    else if (g_plat == PLAT_A733) a7_wdt_feed();
}

void board_led(int green, int on) {
    if (g_plat == PLAT_A733 && green) a7_gpio_out(1, 6, on);   // one LED on the 4 Pro, PB6
    if (g_plat != PLAT_H618) return;
    h6_gpio_out(BANK_C, green ? 13 : 12, on);
}

int board_cpu_on(int cpu, uint64_t entry, uint64_t ctx) {
    if (cpu < 0 || cpu > 3 || cpu_mpidr[cpu] == ~0ull) return -1;
    return (int)(int64_t)psci(0xC4000003u, cpu_mpidr[cpu], entry, ctx);
}

const char *board_cpu_name(void) { return cpu_name; }
uint64_t board_cpu_mpidr(int cpu) { return cpu >= 0 && cpu < 4 ? cpu_mpidr[cpu] : ~0ull; }
int board_gic_v3(void) { return g_plat == PLAT_A733 || gic_v3; }

void board_reboot(void) {
    kprintf("[mini] restarting\n");
    irq_off();
    psci(0x84000009u, 0, 0, 0);
    if (g_plat == PLAT_H618) {
        w32(H6_WDT + 0x14, 1);
        w32(H6_WDT + 0x18, 1);
    } else if (g_plat == PLAT_A733) {
        w32(A7_WDT + 0x10, A7_WDT_KEY | 1);
        w32(A7_WDT + 0x14, A7_WDT_KEY | 1);
    }
    for (;;) wfi();
}

void board_poweroff(void) {
    kprintf("[mini] powering off\n");
    irq_off();
    board_led(1, 0);
    psci(0x84000008u, 0, 0, 0);
    if (g_plat == PLAT_H618) w32(H6_WDT + 0x18, 0);
    if (g_plat == PLAT_A733) w32(A7_WDT + 0x14, A7_WDT_KEY);
    for (;;) wfi();
}

// Nothing set the A733's CPU clock, so count it: a dependent add a cycle, eight a turn
// U-Boot leaves the A733's A55s and their L3 (the DSU) at 494 MHz and its A76s on the 26 MHz
// crystal. Orange Pi's tables for this chip (efuse bin vf0400, 26 MHz crystal) top out at A76
// 2002 MHz on dcdc3 at 1050 mV, A55 1794 and L3 1274 MHz on dcdc5 at 1000 mV. Like their kernel:
// rails up first, then each cluster borrows the crystal while its PLL moves.
#define A7_CPUPLL  0x08870000u
#define A7_PLL_L   (A7_CPUPLL + 0x1000)
#define A7_PLL_B   (A7_CPUPLL + 0x2000)
#define A7_PLL_DSU (A7_CPUPLL + 0x3000)

static int rail_mv(uint8_t v) { v &= 0x7F; return v <= 0x46 ? 500 + v * 10 : 1220 + (v - 0x47) * 20; }

static int rail_up(uint8_t reg, int mv, int *was) {   // only ever up, and checked
    uint8_t v;
    if (pmic_rd(0x36, reg, &v)) return -1;
    *was = rail_mv(v);
    if (*was >= mv) return 0;
    uint8_t want = (uint8_t)((v & 0x80) | ((mv - 500) / 10));
    if (pmic_wr(0x36, reg, want) || pmic_rd(0x36, reg, &v) || v != want) return -1;
    return 0;
}

static int pll_wait(uint32_t pll, uint32_t bit, int set) {
    for (int i = 0; i < 7000; i++) { if (!!(r32(pll) & bit) == set) return 0; delay_us(10); }
    return -1;
}

static int pll_go(uint32_t pll, uint32_t n) {
    uint32_t v = (r32(pll) & ~(0xFFu << 8)) | (n << 8) | (1u << 31) | (1u << 30) | (1u << 29) | (1u << 27);
    w32(pll, v);
    w32(pll, v | (1u << 26));                                  // latch the new N
    return pll_wait(pll, 1u << 26, 0) || pll_wait(pll, 1u << 28, 1) ? -1 : 0;
}

static int pll_move(uint32_t pll, uint32_t n) {
    uint32_t clk = pll + 0x1C, c = r32(clk), old = r32(pll);
    w32(clk, c & ~(7u << 24));                                 // the crystal for a moment
    delay_us(5);
    if (pll_go(pll, n)) {                                      // didn't lock: put it all back
        pll_go(pll, (old >> 8) & 0xFF);
        if (!(old & (1u << 31))) w32(pll, old);
        w32(clk, c);
        return -1;
    }
    w32(clk, (c & ~((7u << 24) | (3u << 16))) | (3u << 24));  // back on the PLL, undivided
    return 0;
}

static void spin8(void *out) {   // 8 dependent adds a turn, so the time says the clock
    uint64_t n = 1000000, x = 0, t0 = now_us();
    __asm__ volatile("1: add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
                     "   add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
                     "   subs %1, %1, #1\n b.ne 1b" : "+r"(x), "+r"(n) :: "cc");
    uint64_t dt = now_us() - t0;
    __atomic_store_n((volatile uint32_t *)out, dt ? (uint32_t)(8000000ull / dt) : 1u, __ATOMIC_RELEASE);
}

void board_cpus_up(void) {
    if (g_plat != PLAT_A733) return;
    int lw = 0, bw = 0;
    pmic_open();
    int lr = rail_up(0x16, 1000, &lw), br = rail_up(0x14, 1050, &bw);
    pmic_close();
    delay_us(3000);                                            // 250 uV/us, with room to settle
    int l = lr ? -2 : pll_move(A7_PLL_L, 69);                  // 26 MHz x 69 = 1794
    int d = lr ? -2 : pll_move(A7_PLL_DSU, 49);                // x 49 = 1274
    int b = br ? -2 : pll_move(A7_PLL_B, 77);                  // x 77 = 2002
    int ln = lr ? lw : lw > 1000 ? lw : 1000, bn = br ? bw : bw > 1050 ? bw : 1050;
    static const char *const say[] = { "won't lock, kept", "kept (its rail didn't answer)" };
    kprintf("[cpu] dcdc5 (A55, L3) %d -> %d mV, dcdc3 (A76) %d -> %d mV; A55 %s, L3 %s, A76 %s\n", lw, ln, bw, bn,
            l ? say[-1 - l] : "1794 MHz", d ? say[-1 - d] : "1274 MHz", b ? say[-1 - b] : "2002 MHz");
}

static uint32_t a7_mhz(void) {
    static uint32_t mhz;
    if (!mhz) { volatile uint32_t got = 0; spin8((void *)&got); mhz = got; }
    return mhz;
}

// Every core's clock, once they're all waiting for work.
void board_cores_log(void) {
    if (g_plat != PLAT_A733) return;
    volatile uint32_t got[4] = { 0 };
    spin8((void *)&got[0]);
    for (int c = 1; c < 4; c++)
        if (core_run(c, spin8, (void *)&got[c]) == 0)
            for (uint64_t end = now_ms() + 200; !__atomic_load_n(&got[c], __ATOMIC_ACQUIRE) && now_ms() < end; ) __asm__ volatile("yield");
    uint64_t isar;
    __asm__ volatile("mrs %0, ID_AA64ISAR0_EL1" : "=r"(isar));
    kprintf("[cpu] cores run at about %u, %u, %u, %u MHz (MPIDR 0, %lx, %lx, %lx); AES and PMULL %s\n", got[0], got[1], got[2], got[3],
            (unsigned long)board_cpu_mpidr(1), (unsigned long)board_cpu_mpidr(2), (unsigned long)board_cpu_mpidr(3),
            ((isar >> 4) & 0xF) >= 2 ? "yes" : "no");
}

uint32_t board_cpu_mhz(void) {
    if (g_plat == PLAT_A733) return a7_mhz();
    if (g_plat != PLAT_H618) return 0;
    uint32_t v = r32(H6_CCU + 0x000);
    uint32_t n = ((v >> 8) & 0xFF) + 1, p = (v >> 16) & 3;
    return (24 * n) >> p;
}

int board_temp_mc(void) { return board_sensor_mc(2); }
