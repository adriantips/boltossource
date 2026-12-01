#include <stdint.h>
#include "commands.h"
#include "hw.h"
#include "driver.h"
#include "devids.h"
#include "xhci.h"
#include "blk.h"
#include "kheap.h"
#include "stdlib.h"
#include "kprintf.h"
#include "string.h"

// lspci and lsusb, with names straight out of pci.ids / usb.ids.

int cmd_lspci(int argc, char **argv) {
    int verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    static struct pci_dev pds[128];
    int n = pci_scan(pds, 128);
    for (int i = 0; i < n; i++) {
        struct pci_dev *p = &pds[i];
        char name[96];
        devid_pci_name(p->vendor, p->device, name, sizeof name);
        const char *cls = devid_pci_class(p->class, p->subclass, p->prog_if);
        const char *drv = driver_for_pci(p);
        kprintf("%02x:%02x.%x %s [%02x%02x]: %s [%04x:%04x]", p->bus, p->slot, p->func,
                cls ? cls : "Device", p->class, p->subclass, name, p->vendor, p->device);
        if (p->revision) kprintf(" (rev %02x)", p->revision);
        kprintf("\n");
        if (!verbose) continue;
        const char *vn = devid_pci_vendor(p->vendor);
        kprintf("        Vendor: %s\n", vn ? vn : "unknown");
        kprintf("        Driver: %s\n", drv ? drv : "none");
        uint8_t irq = pci_interrupt_line(p);
        if (irq && irq != 0xFF) kprintf("        IRQ %u\n", irq);
        for (int b = 0; b < 6; b++) {
            struct pci_bar bar;
            if (pci_bar(p, b, &bar) != 0 || (!bar.phys && !bar.port)) continue;
            if (bar.is_mmio) kprintf("        BAR%d: memory at %lx, %lu KB%s%s\n", b, bar.phys,
                                     (unsigned long)(bar.size >> 10), bar.is_64bit ? ", 64-bit" : "",
                                     bar.prefetch ? ", prefetchable" : "");
            else             kprintf("        BAR%d: I/O ports at %x\n", b, bar.port);
            if (bar.is_64bit) b++;
        }
    }
    int pv = 0, pd = 0;
    if (verbose && devid_counts(&pv, &pd, 0, 0))
        kprintf("(%d devices; names from pci.ids: %d vendors, %d devices)\n", n, pv, pd);
    return 0;
}

static const char *speed_name(uint8_t s) {
    switch (s) {
    case 1: return "12 Mbps";
    case 2: return "1.5 Mbps";
    case 3: return "480 Mbps";
    case 4: return "5 Gbps";
    case 5: return "10 Gbps";
    default: return "?";
    }
}

int cmd_lsusb(int argc, char **argv) {
    (void)argc; (void)argv;
    struct xhci_devinfo d;
    int n = 0;
    for (int i = 0; xhci_dev_get(i, &d); i++, n++) {
        char name[96];
        devid_usb_name(d.vendor, d.product, name, sizeof name);
        const char *cls = devid_usb_class(d.cls, d.sub, d.proto);
        kprintf("Port %u Device %03u: ID %04x:%04x %s\n", d.port, d.slot, d.vendor, d.product, name);
        kprintf("        %s, %s\n", cls ? cls : "Vendor specific", speed_name(d.speed));
    }
    if (!n) kprintf("no USB devices (or no xHCI controller)\n");
    return 0;
}

// diskhash NAME [LBA [COUNT]] [-w]: fnv1a64 of raw sectors; -w also round-trips a pattern through LBA.
int cmd_diskhash(int argc, char **argv) {
    if (argc < 2) { kprintf("usage: diskhash NAME [LBA [COUNT]] [-w]\n"); return 1; }
    blkdev_t *d = 0;
    for (int i = 0; i < blk_count(); i++)
        if (strcmp(blk_get(i)->name, argv[1]) == 0) d = blk_get(i);
    if (!d) { kprintf("diskhash: no disk '%s' (see diskinfo)\n", argv[1]); return 1; }
    uint64_t lba = 0, count = 1;
    int wtest = 0, pos = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-w") == 0) { wtest = 1; continue; }
        uint64_t v = strtoull(argv[i], 0, 0);
        if (pos++ == 0) lba = v; else count = v;
    }
    if (lba + count > d->sectors || count > 4096) { kprintf("diskhash: out of range\n"); return 1; }
    uint8_t *buf = kmalloc(d->sector_size);
    if (!buf) return 1;
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t s = 0; s < count; s++) {
        if (blk_read(d, lba + s, 1, buf)) { kprintf("diskhash: read error at %lu\n", (unsigned long)(lba + s)); kfree(buf); return 1; }
        for (uint32_t i = 0; i < d->sector_size; i++) { h ^= buf[i]; h *= 1099511628211ull; }
    }
    kprintf("fnv1a64  %lx  %s  lba %lu  (%lu sectors)\n", (unsigned long)h, d->name,
            (unsigned long)lba, (unsigned long)count);
    if (wtest) {
        uint8_t *orig = kmalloc(d->sector_size), *pat = kmalloc(d->sector_size);
        int ok = orig && pat && blk_read(d, lba, 1, orig) == 0;
        for (uint32_t i = 0; ok && i < d->sector_size; i++) pat[i] = (uint8_t)(i * 7 + 0x5A);
        ok = ok && blk_write(d, lba, 1, pat) == 0 && blk_read(d, lba, 1, buf) == 0 &&
             memcmp(buf, pat, d->sector_size) == 0;
        if (orig) { blk_write(d, lba, 1, orig); blk_flush(d); }
        kprintf("write test: %s\n", ok ? "ok" : "FAILED");
        kfree(orig); kfree(pat);
    }
    kfree(buf);
    return 0;
}
