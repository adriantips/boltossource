#pragma once
#include <stdint.h>

void xhci_init(void);
void xhci_poll(void);
void xhci_hid_counts(int *keyboards, int *mice);
int  xhci_irq_driven(void);
void xhci_report(void);

struct xhci_hid {
    uint8_t  slot, dci;
    uint8_t  keys, points;       // a receiver can do both
    uint8_t  absolute;
    uint16_t rptlen;
    uint32_t reports;
    int      x, y;               // last absolute position, for tablets
};
int xhci_hid_get(int i, struct xhci_hid *out);

struct xhci_devinfo {
    uint8_t  slot, port, speed;
    uint16_t vendor, product;
    uint8_t  cls, sub, proto;
};
int xhci_dev_get(int i, struct xhci_devinfo *out);
