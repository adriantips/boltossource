#pragma once
#include <stdint.h>

// Names from pci.ids / usb.ids (mkids.py). Every lookup returns 0 when the id is unknown.
const char *devid_pci_vendor(uint16_t vendor);
const char *devid_pci_device(uint16_t vendor, uint16_t device);
const char *devid_pci_class(uint8_t cls, uint8_t sub, uint8_t prog_if);
const char *devid_usb_vendor(uint16_t vendor);
const char *devid_usb_product(uint16_t vendor, uint16_t product);
const char *devid_usb_class(uint8_t cls, uint8_t sub, uint8_t proto);

// "Intel Corporation" -> "Intel", "Advanced Micro Devices, Inc. [AMD/ATI]" -> "AMD/ATI".
const char *devid_short(const char *vendor, char *buf, int cap);

// "Intel 82540EM Gigabit Ethernet Controller", falling back to the raw ids.
void devid_pci_name(uint16_t vendor, uint16_t device, char *out, int cap);
void devid_usb_name(uint16_t vendor, uint16_t product, char *out, int cap);

int devid_counts(int *pci_vendors, int *pci_devices, int *usb_vendors, int *usb_products);
