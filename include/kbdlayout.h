#pragma once
#include <stdint.h>

#define KBD_MAX_LAYOUTS 8
#define KBD_TABLE_SZ    128

typedef struct {
    uint8_t  accent;
    const char *bases;
    const char *results;
} kbd_dead_t;

typedef struct {
    const char *name;
    const char *label;
    const uint8_t *plain;
    const uint8_t *shift;
    const uint8_t *altgr;
    const kbd_dead_t *dead;
} kbd_layout_t;

void kbd_layout_init(void);
int  kbd_layout_load(void);
int  kbd_layout_save(void);

int         kbd_layout_count(void);
const char *kbd_layout_name(int i);
const char *kbd_layout_label(int i);
int         kbd_layout_current(void);
int         kbd_layout_by_name(const char *name);
int         kbd_layout_set(int i);

uint8_t kbd_layout_char(uint8_t scancode, int level);

int     kbd_is_dead(uint8_t c);
uint8_t kbd_dead_compose(uint8_t accent, uint8_t c);
