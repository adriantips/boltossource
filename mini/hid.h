#pragma once
#include <stdint.h>

#define HID_MAXEL 96

typedef struct {
    uint8_t  rid, flags, size, count;
    uint16_t page, usage, umax;
    uint16_t bit;
    int32_t  lmin, lmax;
} hid_el_t;

typedef struct {
    hid_el_t el[HID_MAXEL];
    int      nel, has_ids;
    int      keyboard, mouse, gamepad;
} hid_map_t;

typedef struct {
    uint8_t  keys[16], nkeys, mods;
    int      dirs;
    uint32_t buttons;
    int      rep_key, rep_ch, rep_mods;
    uint64_t rep_at;
} hid_state_t;

int  hid_parse(hid_map_t *m, const uint8_t *desc, int len);
void hid_report(const hid_map_t *m, hid_state_t *st, int rid, const uint8_t *r, int len, int source);
void hid_repeat(hid_state_t *st, int source);
