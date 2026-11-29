#pragma once
#include <stdint.h>

typedef struct usb_bulk {
    void    *hc;
    uint16_t vendor, product;
    uint8_t  iface;
    char     port[8];
} usb_bulk_t;

int usb_bulk_xfer(usb_bulk_t *p, int dir_in, void *buf, uint32_t len);

int usb_control(usb_bulk_t *p, uint8_t bmReqType, uint8_t bReq,
                uint16_t wValue, uint16_t wIndex, void *buf, uint16_t len);

int usb_bulk_clear_halt(usb_bulk_t *p, int dir_in);

void usbstor_attach(const usb_bulk_t *p);

int         usbstor_count(void);
const char *usbstor_name(int i);
