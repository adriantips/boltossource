#pragma once
#include <stdint.h>

#define KMOD_CTRL   0x01
#define KMOD_SHIFT  0x02
#define KMOD_ALT     0x04
#define KMOD_WIN    0x08

#define KEYK_F1     0x90
#define KEYK_F12    0x9B
#define KEYK_TAB    0x09
#define KEYK_ESC    0x1B
#define KEYK_SPACE  0x20

enum {
    ACT_NONE = -1,
    ACT_START_MENU = 0,
    ACT_CYCLE_WINDOW,
    ACT_CYCLE_WINDOW_BACK,
    ACT_CLOSE_WINDOW,
    ACT_SHOW_DESKTOP,
    ACT_LOCK,
    ACT_SCREENSHOT,
    ACT_SNAP_LEFT,
    ACT_SNAP_RIGHT,
    ACT_SNAP_MAX,
    ACT_SNAP_RESTORE,
    ACT_DESK_1, ACT_DESK_2, ACT_DESK_3, ACT_DESK_4,
    ACT_DESK_NEXT, ACT_DESK_PREV,
    ACT_DESK_MOVE_NEXT, ACT_DESK_MOVE_PREV,
    ACT_RECORD,
    ACT_CLIPBOARD,
    ACT_COUNT
};

typedef struct { uint8_t mods, key; } keybind_t;

void keymap_init(void);
int  keymap_load(void);
int  keymap_save(void);
void keymap_reset(void);

int  keymap_lookup(uint8_t mods, uint8_t key);

int  keymap_tap(uint8_t mods);

int         keymap_count(void);
const char *keymap_name(int action);
const char *keymap_describe(int action);
int         keymap_action_by_name(const char *name);
keybind_t   keymap_binding(int action);
keybind_t   keymap_default(int action);

int  keymap_bind(int action, keybind_t b, int *clash);

void keymap_format(keybind_t b, char *out, uint32_t cap);
int  keymap_parse(const char *text, keybind_t *out);
