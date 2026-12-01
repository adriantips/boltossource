// USB sticks: bulk transfers live in usbhost.c, Bulk-Only Transport and a pinch of SCSI in usbstor.c.
#pragma once
#include <stdint.h>

#define USBH_STALL (-2)
int  usbh_bulk(int slot, int ep, int dir, void *buf, int len);   // dir 1 is IN; returns bytes moved
int  usbh_clear_halt(int slot, int ep, int dir);
int  usbh_ctrl(int slot, uint8_t type, uint8_t rq, uint16_t val, uint16_t idx, void *data, int len);

int  usbstor_probe(int slot, const char *name, const uint8_t *cfg, int len);
void usbstor_gone(int slot);
void usbstor_poll(void);
int  usbstor_slot(void);
int  usbstor_debug(char *out, int cap);
