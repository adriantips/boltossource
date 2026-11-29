#include <stdint.h>
#include "mouse.h"
#include "interrupts.h"
#include "io.h"
#include "timeout.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

static volatile int     mx, my;
static volatile int     sw, sh;
static volatile uint8_t btns;
static volatile uint8_t btn_latch;
static volatile int     evt;
static volatile int     gdx, gdy;

static volatile uint8_t pkt[4];
static volatile uint8_t phase;
static volatile uint8_t pktsz = 3;
static volatile int     wheelacc;

#define PS2_WAIT_US 20000ull

static int wait_write(void) { return wait_until(!(inb(PS2_STATUS) & 2), PS2_WAIT_US) ? 0 : -1; }
static int wait_read(void)  { return wait_until(inb(PS2_STATUS) & 1,   PS2_WAIT_US) ? 0 : -1; }

static int  ctl_read(void)        { return wait_read() == 0 ? inb(PS2_DATA) : -1; }
static void ctl_cmd(uint8_t c)    { if (wait_write() == 0) outb(PS2_CMD, c); }
static void ctl_write(uint8_t v)  { if (wait_write() == 0) outb(PS2_DATA, v); }

static int mouse_cmd(uint8_t v) {
    ctl_cmd(0xD4);
    ctl_write(v);
    for (int i = 0; i < 3; i++) {
        int r = ctl_read();
        if (r == 0xFA) return 0;
        if (r < 0 || r == 0xFE) return -1;
    }
    return -1;
}

static int present;
int mouse_ps2_present(void) { return present; }

static void decode_packet(void) {
    uint8_t f = pkt[0];
    if (f & 0xC0) return;
    int dx = (int)pkt[1] - (int)((f << 4) & 0x100);
    int dy = (int)pkt[2] - (int)((f << 3) & 0x100);
    gdx += dx; gdy -= dy;
    mx += dx;
    my -= dy;
    if (mx < 0)      mx = 0;
    if (my < 0)      my = 0;
    if (mx > sw - 1) mx = sw - 1;
    if (my > sh - 1) my = sh - 1;
    uint8_t nb = f & 0x07;
    btn_latch |= (uint8_t)(nb & ~btns);
    btns = nb;
    if (pktsz == 4) {
        int z = pkt[3] & 0x0F;
        if (z & 0x08) z -= 16;
        wheelacc += z;
    }
    evt = 1;
}

void mouse_inject(int dx, int dy, uint8_t buttons, int wheel) {
    gdx += dx; gdy += dy;
    mx += dx; my += dy;
    if (mx < 0)      mx = 0;
    if (my < 0)      my = 0;
    if (mx > sw - 1) mx = sw - 1;
    if (my > sh - 1) my = sh - 1;
    uint8_t nb = buttons & 0x07;
    btn_latch |= (uint8_t)(nb & ~btns);
    btns = nb;
    wheelacc += wheel;
    evt = 1;
}

static void on_irq(struct registers *r) {
    (void)r;
    uint8_t st = inb(PS2_STATUS);
    if (!(st & 1) || !(st & 0x20)) return;
    uint8_t data = inb(PS2_DATA);

    switch (phase) {
    case 0:
        if (!(data & 0x08)) return;
        pkt[0] = data; phase = 1; break;
    case 1:
        pkt[1] = data; phase = 2; break;
    case 2:
        pkt[2] = data;
        if (pktsz == 4) { phase = 3; break; }
        phase = 0; decode_packet(); break;
    case 3:
        pkt[3] = data; phase = 0; decode_packet(); break;
    }
}

void mouse_warp(int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > sw - 1) x = sw - 1;
    if (y > sh - 1) y = sh - 1;
    mx = x; my = y;
}

void mouse_take_delta(int *dx, int *dy) {
    if (dx) *dx = gdx;
    if (dy) *dy = gdy;
    gdx = gdy = 0;
}

void mouse_set_bounds(int screen_w, int screen_h) {
    sw = screen_w; sh = screen_h;
    if (mx > sw - 1) mx = sw - 1;
    if (my > sh - 1) my = sh - 1;
}

int mouse_init(int screen_w, int screen_h) {
    sw = screen_w; sh = screen_h;
    mx = screen_w / 2; my = screen_h / 2;
    btns = 0; phase = 0; evt = 0; present = 0;

    ctl_cmd(0xA8);

    for (int i = 0; i < 64 && (inb(PS2_STATUS) & 1); i++) inb(PS2_DATA);

    ctl_cmd(0x20);
    int cfg = ctl_read();
    if (cfg < 0) return 0;
    cfg |=  0x02;
    cfg &= ~0x20;
    ctl_cmd(0x60);
    ctl_write((uint8_t)cfg);

    if (mouse_cmd(0xF6) != 0) return 0;

    mouse_cmd(0xF3); mouse_cmd(200);
    mouse_cmd(0xF3); mouse_cmd(100);
    mouse_cmd(0xF3); mouse_cmd(80);
    if (mouse_cmd(0xF2) == 0 && ctl_read() == 0x03) pktsz = 4;
    mouse_cmd(0xF3); mouse_cmd(100);

    mouse_cmd(0xF4);

    irq_install(12, on_irq);
    present = 1;
    return 1;
}

int     mouse_x(void)        { return mx; }
int     mouse_y(void)        { return my; }
uint8_t mouse_buttons(void)  { return btns; }
uint8_t mouse_take_pressed(void) { uint8_t l = btn_latch; btn_latch = 0; return l; }
int     mouse_poll_event(void) { int e = evt; evt = 0; return e; }
int     mouse_wheel(void)      { int w = wheelacc; wheelacc = 0; return w; }