#pragma once
#include <stdint.h>
#define KEY_UP    0x11
#define KEY_DOWN  0x12
#define KEY_LEFT  0x13
#define KEY_RIGHT 0x14
#define KEY_HOME  0x02
#define KEY_END   0x05
#define KEY_PGUP  0x10
#define KEY_PGDN  0x0E
#define KEY_DEL   0x7F
#define KEY_SHOT  0x17
#define KEY_ALTTAB  0x0B
#define KEY_ALTTABR 0x0C
#define KEY_ALTF4   0x04
#define KEY_WINTAP  0x07

#define KEY_SELALL 0x01
#define KEY_COPY   0x03
#define KEY_PASTE  0x16
#define KEY_CUT    0x18
#define KEY_SAVE   0x19
#define KEY_LOCK   0x1A
#define KEY_CUTLINE 0x0F

#define KEY_SLEFT  0x1C
#define KEY_SRIGHT 0x1D
#define KEY_SUP    0x1E
#define KEY_SDOWN  0x1F
#define KEY_SHOME  0x06
#define KEY_SEND   0x15

int keyboard_init(void);
int kbd_ps2_present(void);
int kbd_ps2_keyboard(void);
int  kbd_ctrl_down(void);
int  kbd_alt_down(void);
int  kbd_shift_down(void);
int  kbd_win_down(void);
void kbd_inject(char c);
int  kbd_trygetc(void);
char kbd_getc(void);

void kbd_raw_enable(int on);
int  kbd_raw_get(void);

int  kbd_key_down(int code);
void kbd_keys_clear(void);

void kbd_raw_inject(int sc, int pressed, int ext);
void kbd_feed_set1(uint8_t sc, int ext);

static inline int kbd_is_text(unsigned char c) {
    return (c >= 32 && c < 127) || c == 0x80 || c >= 0xA0;
}

int  kbd_action_get(void);
