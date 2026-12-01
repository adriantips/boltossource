#pragma once
#include <stdint.h>

// Just enough of a HID report-descriptor parser to find a pointer: X, Y, wheel and buttons.
struct hid_field {
    uint16_t off, size;     // bits, counted from the start of the report (after any report-ID byte)
    uint8_t  valid, sign;
    int32_t  lmin, lmax;
};

struct hid_pointer {
    uint8_t  report_id;     // 0 when the device doesn't number its reports
    uint8_t  absolute;
    uint8_t  nbuttons;
    struct hid_field x, y, wheel, buttons;
};

int     hid_parse_pointer(const uint8_t *desc, int len, struct hid_pointer *out);
int32_t hid_get(const uint8_t *report, int len, const struct hid_field *f, int id_byte);
