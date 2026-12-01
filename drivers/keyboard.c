#include <stdint.h>
#include "interrupts.h"
#include "io.h"
#include "keyboard.h"
#include "keymap.h"
#include "kbdlayout.h"
#include "timeout.h"

static char ext_map(uint8_t sc) {
    switch (sc) {
        case 0x48: return KEY_UP;
        case 0x50: return KEY_DOWN;
        case 0x4B: return KEY_LEFT;
        case 0x4D: return KEY_RIGHT;
        case 0x47: return KEY_HOME;
        case 0x4F: return KEY_END;
        case 0x49: return KEY_PGUP;
        case 0x51: return KEY_PGDN;
        case 0x53: return KEY_DEL;
        default:   return 0;
    }
}

static char layout_char(uint8_t sc, int level) {
    return (char)kbd_layout_char(sc, level);
}

#define RBSZ 256
static volatile char    rb[RBSZ];
static volatile uint8_t rhead, rtail;
static volatile int     shift;
static volatile int     ctrl;
static volatile int     alt;
static volatile int     altgr;
static volatile int     win;
static volatile int     win_used;
static volatile int     extended;
static volatile uint8_t dead_pending;

static char shift_nav(char e) {
    switch ((unsigned char)e) {
        case KEY_LEFT:  return KEY_SLEFT;
        case KEY_RIGHT: return KEY_SRIGHT;
        case KEY_UP:    return KEY_SUP;
        case KEY_DOWN:  return KEY_SDOWN;
        case KEY_HOME:  return KEY_SHOME;
        case KEY_END:   return KEY_SEND;
        default:        return e;
    }
}
static char ctrl_shortcut(char c) {
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    switch (c) {
        case 'a': return KEY_SELALL;
        case 'c': return KEY_COPY;
        case 'v': return KEY_PASTE;
        case 'x': return KEY_CUT;
        case 's': return KEY_SAVE;
        case 'k': return KEY_CUTLINE;
        default:  return 0;
    }
}

#define PS2_WAIT_US 20000ull

static int ctl_wait_write(void) {
    return wait_until(!(inb(0x64) & 0x02), PS2_WAIT_US) ? 0 : -1;
}
static int ctl_wait_read(void) {
    return wait_until(inb(0x64) & 0x01, PS2_WAIT_US) ? 0 : -1;
}
static void ctl_cmd(uint8_t c)   { if (ctl_wait_write() == 0) outb(0x64, c); }
static void ctl_write(uint8_t v) { if (ctl_wait_write() == 0) outb(0x60, v); }
static int  ctl_read(void)       { return ctl_wait_read() == 0 ? inb(0x60) : -1; }

static void push(char c) {
    if (win) win_used = 1;
    uint8_t n = (uint8_t)(rtail + 1);
    if (n != rhead) { rb[rtail] = c; rtail = n; }
}

static volatile uint16_t kraw[RBSZ];
static volatile uint8_t  krhead, krtail;
static volatile int      raw_on;

static void raw_push(uint16_t v) {
    uint8_t n = (uint8_t)(krtail + 1);
    if (n != krhead) { kraw[krtail] = v; krtail = n; }
}
void kbd_raw_enable(int on) { raw_on = on ? 1 : 0; krhead = krtail = 0; }

static volatile uint8_t kdown[256];

static void key_state(uint8_t sc, int ext, int pressed) {
    kdown[(ext ? 0x80u : 0u) | (sc & 0x7Fu)] = pressed ? 1 : 0;
}
int kbd_key_down(int code) {
    return kdown[((code & 0x200) ? 0x80u : 0u) | ((unsigned)code & 0x7Fu)] != 0;
}
void kbd_keys_clear(void) {
    for (int i = 0; i < 256; i++) kdown[i] = 0;
}

void kbd_raw_inject(int sc, int pressed, int ext) {
    key_state((uint8_t)sc, ext, pressed);
    if (raw_on)
        raw_push((uint16_t)(sc & 0x7F) | (pressed ? 0 : 0x100) | (ext ? 0x200 : 0));
}

#define ARSZ 16
static volatile uint8_t aring[ARSZ];
static volatile uint8_t arhead, artail;

static void action_push(int a) {
    uint8_t n = (uint8_t)((artail + 1) % ARSZ);
    if (n != arhead) { aring[artail] = (uint8_t)a; artail = n; }
}
int kbd_action_get(void) {
    if (arhead == artail) return -1;
    int a = aring[arhead];
    arhead = (uint8_t)((arhead + 1) % ARSZ);
    return a;
}
int kbd_raw_get(void) {
    if (krhead == krtail) return -1;
    uint16_t v = kraw[krhead];
    krhead = (uint8_t)(krhead + 1);
    return (int)v;
}

static uint8_t cur_mods(void) {
    return (uint8_t)((ctrl ? KMOD_CTRL : 0) | (shift ? KMOD_SHIFT : 0) |
                     (alt ? KMOD_ALT : 0) | (win ? KMOD_WIN : 0));
}

static uint8_t logical_key(uint8_t sc, int ext) {
    if (ext) return (uint8_t)ext_map(sc);
    if (sc >= 0x3B && sc <= 0x44) return (uint8_t)(KEYK_F1 + (sc - 0x3B));
    if (sc == 0x57) return (uint8_t)(KEYK_F1 + 10);
    if (sc == 0x58) return (uint8_t)(KEYK_F1 + 11);
    char c = layout_char(sc, 0);
    if (!c) return 0;
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return (uint8_t)c;
}

static void on_key(struct registers *r) {
    (void)r;
    uint8_t sc = inb(0x60);
    if (sc == 0xE0) { extended = 1; return; }
    int ext = extended; extended = 0;
    kbd_feed_set1(sc, ext);
}

// One set-1 scancode (bit 7 = release) from any keyboard, PS/2 or not.
void kbd_feed_set1(uint8_t sc, int ext) {
    key_state(sc, ext, !(sc & 0x80));
    if (raw_on)
        raw_push((uint16_t)(sc & 0x7F) | ((sc & 0x80) ? 0x100 : 0) | (ext ? 0x200 : 0));

    if (ext) {
        if (sc == 0x1D) { ctrl = 1; return; }
        if (sc == 0x9D) { ctrl = 0; return; }
        if (sc == 0x38) { altgr = 1; return; }
        if (sc == 0xB8) { altgr = 0; return; }
        if (sc == 0x5B || sc == 0x5C) { win = 1; win_used = 0; return; }
        if (sc == 0xDB || sc == 0xDC) {
            int wu = win_used; win = 0;
            if (!wu) {
                int a = keymap_tap(KMOD_WIN);
                if (a != ACT_NONE) action_push(a);
            }
            return;
        }
    } else {
        switch (sc) {
            case 0x2A: case 0x36: shift = 1; return;
            case 0xAA: case 0xB6: shift = 0; return;
            case 0x1D: ctrl = 1; return;
            case 0x9D: ctrl = 0; return;
            case 0x38: alt  = 1; return;
            case 0xB8: alt  = 0; return;
        }
    }
    if (sc & 0x80) return;

    uint8_t lk = logical_key(sc, ext);
    if (lk) {
        int a = keymap_lookup(cur_mods(), lk);
        if (a != ACT_NONE) { action_push(a); win_used = 1; return; }
    }

    if (ext) {
        char e = ext_map(sc);
        if (e) push(shift ? shift_nav(e) : e);
        return;
    }
    char c = 0;
    if (altgr) c = layout_char(sc, 2);
    if (!c)    c = layout_char(sc, shift ? 1 : 0);
    if (!c) return;

    if (ctrl) {
        char s = ctrl_shortcut(c);
        if (s) push(s);
        return;
    }

    uint8_t u = (uint8_t)c;
    if (dead_pending) {
        uint8_t acc = dead_pending;
        dead_pending = 0;
        if (u == ' ') { push((char)acc); return; }
        uint8_t combined = kbd_dead_compose(acc, u);
        if (combined) { push((char)combined); return; }
        push((char)acc);
        push(c);
        return;
    }
    if (kbd_is_dead(u)) { dead_pending = u; return; }

    push(c);
}

int kbd_ctrl_down(void)  { return ctrl;  }
int kbd_alt_down(void)   { return alt;   }
int kbd_shift_down(void) { return shift; }
int kbd_win_down(void)   { return win;   }

void kbd_inject(char c) { push(c); }

int kbd_trygetc(void) {
    if (rhead == rtail) return -1;
    char c = rb[rhead];
    rhead = (uint8_t)(rhead + 1);
    return (int)(unsigned char)c;
}

char kbd_getc(void) {
    int c;
    while ((c = kbd_trygetc()) < 0) __asm__ volatile("hlt");
    return (char)c;
}

static int ps2_present;
static int ps2_keyboard;
int kbd_ps2_present(void)  { return ps2_present; }
int kbd_ps2_keyboard(void) { return ps2_keyboard; }

static int kbd_echo(void) {
    for (int i = 0; i < 16 && (inb(0x64) & 1); i++) inb(0x60);
    if (ctl_wait_write() != 0) return 0;
    outb(0x60, 0xEE);
    int r = ctl_read();
    if (r == 0xFA) r = ctl_read();
    return r == 0xEE;
}

int keyboard_init(void) {
    keymap_reset();
    rhead = rtail = 0;
    arhead = artail = 0;
    shift = 0;
    ctrl = 0;
    alt = 0;
    altgr = 0;
    win = 0;
    win_used = 0;
    extended = 0;
    dead_pending = 0;
    kbd_layout_set(0);

    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);
    irq_install(1, on_key);
    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);

    ctl_cmd(0xAE);

    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);

    ctl_cmd(0x20);
    int cfg = ctl_read();
    if (cfg >= 0) {
        cfg |=  0x01;
        cfg |=  0x40;
        cfg &= ~0x10;
        ctl_cmd(0x60);
        ctl_write((uint8_t)cfg);
        ps2_present = 1;
        ps2_keyboard = kbd_echo();
    }

    for (int i = 0; i < 64 && (inb(0x64) & 1); i++) inb(0x60);
    rhead = rtail = 0;
    return ps2_keyboard;
}
