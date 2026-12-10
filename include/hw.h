#pragma once
#include <stdint.h>

static inline void cpuidx(uint32_t leaf, uint32_t sub,
                          uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
#ifndef __wasm__
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(sub));
#else
    (void)leaf; (void)sub; *a = *b = *c = *d = 0;      // a browser has no CPUID
#endif
}
void hw_cpu_vendor(char out[13]);
void hw_cpu_brand(char out[49]);
uint32_t hw_cpu_max_leaf(void);

struct rtc_time { uint16_t year; uint8_t mon, day, hour, min, sec; };
void rtc_now(struct rtc_time *t);

struct pci_dev {
    uint8_t  bus, slot, func;
    uint16_t vendor, device;
    uint8_t  class, subclass, prog_if, revision;
};

struct pci_bar {
    int      is_mmio;
    int      is_64bit;
    int      prefetch;
    uint64_t phys;
    uint64_t size;
    uint16_t port;
    volatile void *virt;
};

int         pci_scan(struct pci_dev *buf, int max);
const char *pci_class_name(uint8_t cls);
const char *pci_vendor_name(uint16_t vendor);

void        pci_save_state(void);
int         pci_restore_state(void);

uint32_t    pci_cfg_read32 (uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint16_t    pci_cfg_read16 (uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint8_t     pci_cfg_read8  (uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void        pci_cfg_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v);
void        pci_cfg_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t v);
void        pci_cfg_write8 (uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint8_t  v);

uint32_t    pci_read32 (const struct pci_dev *d, uint8_t off);
uint16_t    pci_read16 (const struct pci_dev *d, uint8_t off);
void        pci_write32(const struct pci_dev *d, uint8_t off, uint32_t v);
void        pci_write16(const struct pci_dev *d, uint8_t off, uint16_t v);

int  pci_find_by_id   (uint16_t vendor, uint16_t device, struct pci_dev *out);
int  pci_find_by_class(uint8_t cls, uint8_t subclass, struct pci_dev *out);

int  pci_bar(const struct pci_dev *d, int idx, struct pci_bar *out);

volatile void *pci_map_bar(struct pci_bar *bar);

void pci_enable_bus_master(const struct pci_dev *d);
uint8_t pci_interrupt_line(const struct pci_dev *d);

int pci_msi_enable(const struct pci_dev *d, uint8_t vector);
