#pragma once
#include <stdint.h>
#include "hw.h"

enum bus_type { BUS_PCI = 0, BUS_USB = 1 };

#define DRV_ANY16 0xFFFF
#define DRV_ANY8  0xFF

struct dev_id {
    uint16_t vendor, device;
    uint8_t  class, subclass;
    uint8_t  match_class;
};

struct device {
    enum bus_type  bus;
    struct pci_dev pci;
};

struct driver {
    const char          *name;
    enum bus_type        bus;
    const struct dev_id *ids;
    int                  nids;
    int                (*probe)(struct device *dev);
};

#define DRIVER_REGISTER(drv) \
    static const struct driver *const __drvptr_##drv \
        __attribute__((used, section(".drivers"))) = &drv

int driver_match(const struct driver *d, const struct device *dev);

int driver_probe_all(void);

// Who drives this function: a registered driver that claimed it, or a built-in one by class.
void        driver_claim(const struct pci_dev *p, const char *name);
const char *driver_for_pci(const struct pci_dev *p);
