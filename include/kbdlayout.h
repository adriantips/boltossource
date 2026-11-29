#pragma once
#include <stdint.h>

/* Keyboard layouts: three levels per scancode (plain, shift, AltGr) plus dead keys.
 * Each layout is written as its differences from US. */

#define KBD_MAX_LAYOUTS 8
#define KBD_TABLE_SZ    128        /* scancode set 1, make codes only */

/* A dead key: the accent the key produced, and what it composes with. */
typedef struct {
    uint8_t  accent;      /* the spacing character it types on its own    */
    const char *bases;    /* letters it can modify, in order              */
    const char *results;  /* the composed byte for each, same order       */
} kbd_dead_t;

typedef struct {
    const char *name;        /* "de": the on-disk spelling              */
    const char *label;       /* "German (QWERTZ)"                          */
    const uint8_t *plain;    /* scancode -> byte, 128 entries              */
    const uint8_t *shift;
    const uint8_t *altgr;    /* NULL if the layout has no third level      */
    const kbd_dead_t *dead;  /* NULL-terminated by a zero accent, or NULL  */
} kbd_layout_t;

void kbd_layout_init(void);            /* defaults, then /etc/keyboard.conf */
int  kbd_layout_load(void);            /* re-read the file; 1 if it existed */
int  kbd_layout_save(void);            /* write it; 0 on success            */

int         kbd_layout_count(void);
const char *kbd_layout_name(int i);    /* "de"                              */
const char *kbd_layout_label(int i);   /* "German (QWERTZ)"                 */
int         kbd_layout_current(void);
int         kbd_layout_by_name(const char *name);   /* -1 if unknown        */
int         kbd_layout_set(int i);                  /* 0, or -1 for a bad index */

/* The lookup the driver does. `level` is 0 plain, 1 shift, 2 AltGr. Returns
 * the byte to deliver, or 0 for a key this layout does not produce. */
uint8_t kbd_layout_char(uint8_t scancode, int level);

/* Dead-key composition. Called with the byte a lookup produced:
 *   returns 1 and sets *pending if this byte is a dead key on this layout.
 * Then, for the NEXT character, kbd_dead_compose(pending, c) returns the
 * combined byte, or 0 if the pair does not combine (the caller then emits the
 * accent and the character separately, which is what everyone else does). */
int     kbd_is_dead(uint8_t c);
uint8_t kbd_dead_compose(uint8_t accent, uint8_t c);
