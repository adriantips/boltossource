#pragma once
#include <stdint.h>

// Every keyboard and mouse explains what its reports look like. This reads the explanation, then the reports.
enum { HID_KEY = 1, HID_MEDIA, HID_BTN, HID_X, HID_Y, HID_WHEEL };

struct hid_field {
    uint8_t  id;            // which of hidmap.ids it belongs to
    uint8_t  kind, size;    // size in bits
    uint8_t  rel, array;
    uint16_t at, n, use;    // first bit, how many in a row, usage of the first one
    int32_t  lo, hi;
};

struct hidmap {
    struct hid_field f[32];
    int      nf, keys, ptr, absolute;
    int      bytes;         // the longest report, ID byte included
    uint8_t  ids[16], nid, named;
    uint8_t  buttons;
    uint32_t down[16][8];   // keys held, one set per report ID
};

// What a report did to the pointer. Absolute positions run from 0 to 32767.
struct hid_move { uint8_t any, absolute, buttons; int x, y, wheel; };

typedef void (*hid_key_fn)(uint8_t usage, int down);

int  hid_learn(const uint8_t *desc, int len, struct hidmap *m);   // is there anything to type on or point with?
void hid_feed(struct hidmap *m, const uint8_t *report, int len, hid_key_fn key, struct hid_move *mv);
void hid_let_go(struct hidmap *m, hid_key_fn key, struct hid_move *mv);   // unplugged with a key held
