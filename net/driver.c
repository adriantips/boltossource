#include <stdint.h>
#include "driver.h"
#include "hw.h"
#include "kprintf.h"

extern const struct driver *const __drivers_start[];
extern const struct driver *const __drivers_end[];

int driver_match(const struct driver *d, const struct device *dev) {
    if (d->bus != dev->bus) return 0;
    if (dev->bus != BUS_PCI) return 0;
    for (int i = 0; i < d->nids; i++) {
        const struct dev_id *id = &d->ids[i];
        if (id->match_class) {
            if ((id->class == DRV_ANY8 || id->class == dev->pci.class) &&
                (id->subclass == DRV_ANY8 || id->subclass == dev->pci.subclass))
                return 1;
        } else if ((id->vendor == DRV_ANY16 || id->vendor == dev->pci.vendor) &&
                   (id->device == DRV_ANY16 || id->device == dev->pci.device)) {
            return 1;
        }
    }
    return 0;
}

#define MAX_CLAIM 64
static struct { uint8_t bus, slot, func; const char *name; } claims[MAX_CLAIM];
static int nclaims;

void driver_claim(const struct pci_dev *p, const char *name) {
    for (int i = 0; i < nclaims; i++)
        if (claims[i].bus == p->bus && claims[i].slot == p->slot && claims[i].func == p->func) {
            claims[i].name = name;
            return;
        }
    if (nclaims < MAX_CLAIM) {
        claims[nclaims].bus = p->bus; claims[nclaims].slot = p->slot; claims[nclaims].func = p->func;
        claims[nclaims++].name = name;
    }
}

const char *driver_for_pci(const struct pci_dev *p) {
    for (int i = 0; i < nclaims; i++)
        if (claims[i].bus == p->bus && claims[i].slot == p->slot && claims[i].func == p->func)
            return claims[i].name;
    uint8_t c = p->class, s = p->subclass, pi = p->prog_if;
    if (c == 0x01 && s == 0x01) return "ata";
    if (c == 0x01 && s == 0x06 && pi == 0x01) return "ahci";
    if (c == 0x01 && s == 0x08) return "nvme";
    if (c == 0x0C && s == 0x03 && pi == 0x30) return "xhci";
    if (c == 0x04 && s == 0x03) return "hda";
    if (c == 0x04 && s == 0x01) return "ac97";
    if (c == 0x03 && s == 0x00) return "vga";
    if (c == 0x06) return "pci";
    return 0;
}

static int probe_pci(void) {
    struct pci_dev pds[128];
    int n = pci_scan(pds, 128);
    int claimed = 0;
    for (int i = 0; i < n; i++) {
        struct device dev = { .bus = BUS_PCI, .pci = pds[i] };
        for (const struct driver *const *pp = __drivers_start; pp < __drivers_end; pp++) {
            const struct driver *d = *pp;
            if (!driver_match(d, &dev)) continue;
            if (d->probe(&dev) == 0) { driver_claim(&pds[i], d->name); claimed++; break; }
        }
    }
    return claimed;
}

int driver_probe_all(void) {
    int ndrv = (int)(__drivers_end - __drivers_start);
    kprintf("[drv] %d driver(s) registered; probing PCI\n", ndrv);
    int claimed = probe_pci();
    return claimed;
}
