#include <stdint.h>
#include <stdio.h>
#include "commands.h"
#include "usb.h"
#include "xhci.h"
#include "blk.h"
#include "fat32.h"
#include "ext2.h"
#include "kprintf.h"
#include "string.h"
#include "stdlib.h"
#include "timeout.h"

static void usage(void) {
    kprintf("usage: usb                       list USB input, storage and mounts\n"
            "       usb mount [NAME]          mount a USB disk's FAT32 volume\n"
            "       usb umount                flush and release the volume\n"
            "       usb format NAME --yes [L] make a fresh FAT32 volume on it\n"
            "       usb serial                list USB serial ports\n"
            "       usb serial write [PORT] TEXT    send TEXT and a newline\n"
            "       usb serial read [PORT] [MS]     print what has arrived\n"
            "       usb serial baud [PORT] RATE     change the line speed (8N1)\n"
            "       usb serial echo [PORT] [SECS]   send back whatever arrives\n"
            "       usb net                   list USB network adapters\n"
            "       usb net ethN ecm|rndis    move a CDC adapter to that configuration\n"
            "  NAME is usb0, usb1, ... as listed; with none, the first one.\n"
            "  PORT is ttyUSB0, ttyUSB1, ...; with none, the first one.\n"
            "  `format` needs --yes spelled out, because there is no undo and\n"
            "  the disk it is pointed at is somebody's.\n");
}

static blkdev_t *by_name(const char *name) {
    for (int i = 0; i < blk_count(); i++) {
        blkdev_t *d = blk_get(i);
        if (strcmp(d->name, name) == 0) return d;
    }
    return 0;
}

static int is_usb(const blkdev_t *d) {
    return d->name[0] == 'u' && d->name[1] == 's' && d->name[2] == 'b';
}

static void list_input(void) {
    int kb = 0, ms = 0;
    xhci_hid_counts(&kb, &ms);
    if (!kb && !ms) {
        kprintf("input: no USB keyboard or mouse\n");
        return;
    }
    kprintf("input: %d USB keyboard%s, %d USB mouse%s (%s)\n",
            kb, kb == 1 ? "" : "s", ms, ms == 1 ? "" : "s",
            xhci_irq_driven() ? "interrupt-driven" : "polled");
    struct xhci_hid h;
    for (int i = 0; xhci_hid_get(i, &h); i++) {
        const char *kind = h.keys && h.points ? "combo" : h.keys ? "keyboard" : h.absolute ? "tablet" : "mouse";
        kprintf("  slot %-2u %-8s DCI %-2u %u-byte reports, %lu delivered", h.slot, kind, h.dci,
                h.rptlen, (unsigned long)h.reports);
        if (h.absolute && h.reports) kprintf(", last at %d,%d", h.x, h.y);
        kprintf("\n");
    }
}

static void list_more(void) {
    char line[160];
    for (int i = 0; i < usbserial_count(); i++)
        if (usbserial_describe(i, line, sizeof line) > 0) kprintf("serial: %s\n", line);
    for (int i = 0; i < usbnet_count(); i++)
        if (usbnet_describe(i, line, sizeof line) > 0) kprintf("net:    %s\n", line);
}

static int serial_cmd(int argc, char **argv) {
    if (argc < 3) {
        if (!usbserial_count()) { kprintf("usb: no USB serial ports\n"); return 1; }
        list_more();
        return 0;
    }
    const char *op = argv[2];
    int a = 3, port = 0;
    if (argc > a && !strncmp(argv[a], "tty", 3)) {
        port = usbserial_find(argv[a]);
        if (port < 0) { kprintf("usb: no port '%s'\n", argv[a]); return 1; }
        a++;
    }
    if (port >= usbserial_count()) { kprintf("usb: no USB serial ports\n"); return 1; }
    const char *name = usbserial_name(port);

    if (!strcmp(op, "write")) {
        static char out[512];
        int n = 0;
        for (int i = a; i < argc; i++) {   // the shell split on spaces; put them back
            for (const char *c = argv[i]; *c && n < (int)sizeof out - 2; c++) out[n++] = *c;
            if (i + 1 < argc && n < (int)sizeof out - 2) out[n++] = ' ';
        }
        out[n++] = '\n';
        int w = usbserial_write(port, out, n);
        if (w != n) { kprintf("usb: %s took %d of %d bytes\n", name, w, n); return 1; }
        kprintf("%s: sent %d bytes\n", name, n);
        return 0;
    }
    if (!strcmp(op, "read")) {
        uint32_t ms = argc > a ? (uint32_t)atoi(argv[a]) : 500;
        static uint8_t in[4096];
        int n = 0;
        uint64_t end = now_us() + (uint64_t)ms * 1000;
        do {
            int got = usbserial_read(port, in + n, (int)sizeof in - n);
            if (got > 0) { n += got; end = now_us() + 100000; }   // keep going while it's still talking
        } while (n < (int)sizeof in && now_us() < end);
        kprintf("%s: %d bytes: ", name, n);
        for (int i = 0; i < n; i++) {
            uint8_t c = in[i];
            if (c >= 32 && c < 127 && c != '\\') kprintf("%c", c);
            else kprintf("\\x%02x", c);
        }
        kprintf("\n");
        return 0;
    }
    if (!strcmp(op, "baud")) {
        if (argc <= a) { usage(); return 1; }
        uint32_t rate = (uint32_t)strtoul(argv[a], 0, 10);
        if (usbserial_baud(port, rate) != 0) { kprintf("usb: %s refused %u baud\n", name, rate); return 1; }
        kprintf("%s: %u 8N1\n", name, rate);
        return 0;
    }
    if (!strcmp(op, "echo")) {
        uint32_t secs = argc > a ? (uint32_t)atoi(argv[a]) : 10;
        static uint8_t buf[512];
        uint64_t total = 0, end = now_us() + (uint64_t)secs * 1000000;
        kprintf("%s: echoing for %u s\n", name, secs);
        while (now_us() < end) {
            int got = usbserial_read(port, buf, sizeof buf);
            if (got > 0 && usbserial_write(port, buf, got) == got) total += (uint64_t)got;
        }
        kprintf("%s: echoed %lu bytes\n", name, (unsigned long)total);
        return 0;
    }
    usage();
    return 1;
}

static int net_cmd(int argc, char **argv) {
    if (argc < 4) {
        if (!usbnet_count()) { kprintf("usb: no USB network adapters\n"); return 1; }
        list_more();
        return 0;
    }
    int rc = usbnet_switch(argv[2], argv[3]);
    if (rc == -1) kprintf("usb: no USB adapter called '%s'\n", argv[2]);
    else if (rc == -2) kprintf("usb: only CDC adapters switch, and only to ecm or rndis\n");
    else if (rc == -4) kprintf("usb: %s has no %s configuration\n", argv[2], argv[3]);
    else if (rc) kprintf("usb: %s would not come up as %s\n", argv[2], argv[3]);
    return rc ? 1 : 0;
}

static void list(void) {
    list_input();
    list_more();
    int n = usbstor_count();
    if (!n) {
        kprintf("usb: no USB storage attached\n");
        kprintf("     (the controller enumerates at boot; a stick plugged in\n"
                "      afterwards is not noticed -- there is no hot-plug yet)\n");
        return;
    }
    for (int i = 0; i < blk_count(); i++) {
        blkdev_t *d = blk_get(i);
        if (!is_usb(d)) continue;
        char sz[12]; sh_human(d->sectors * d->sector_size, sz);
        kprintf("  %-6s %-8s %s\n", d->name, sz, d->model[0] ? d->model : "(disk)");
    }
    if (fat32_mounted())
        kprintf("mounted: FAT32 '%s', %s\n", fat32_label(),
                "one volume at a time -- `usb mount` to switch");
    else
        kprintf("mounted: no FAT32 volume\n");
    if (ext2_mounted())
        kprintf("         ext2 '%s' is also mounted\n", ext2_volume_name());
}

int cmd_usb(int argc, char **argv) {
    if (argc < 2) { list(); return 0; }
    if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) { usage(); return 0; }
    if (strcmp(argv[1], "list") == 0) { list(); return 0; }
    if (strcmp(argv[1], "serial") == 0) return serial_cmd(argc, argv);
    if (strcmp(argv[1], "net") == 0) return net_cmd(argc, argv);

    if (strcmp(argv[1], "umount") == 0) {
        if (!fat32_mounted()) { kprintf("usb: nothing mounted\n"); return 1; }
        fat32_flush();
        fat32_unmount();
        kprintf("usb: unmounted\n");
        return 0;
    }

    if (strcmp(argv[1], "mount") == 0) {
        blkdev_t *d = 0;
        if (argc > 2) {
            d = by_name(argv[2]);
            if (!d)      { kprintf("usb: no device '%s'\n", argv[2]); return 1; }
            if (!is_usb(d)) { kprintf("usb: %s is not USB storage\n", argv[2]); return 1; }
        } else {
            for (int i = 0; i < blk_count() && !d; i++)
                if (is_usb(blk_get(i))) d = blk_get(i);
            if (!d) { kprintf("usb: no USB storage attached\n"); return 1; }
        }

        if (fat32_mounted()) { fat32_flush(); fat32_unmount(); }

        if (fat32_mount(d) != 0) {
            kprintf("usb: %s carries no FAT32 volume this driver can read.\n"
                    "     It is NOT being formatted -- that is your disk. If you\n"
                    "     do want it erased: usb format %s --yes\n", d->name, d->name);
            return 1;
        }
        char sz[12]; sh_human(fat32_free_bytes(), sz);
        kprintf("usb: mounted %s as FAT32 '%s', %s free\n", d->name, fat32_label(), sz);
        return 0;
    }

    if (strcmp(argv[1], "format") == 0) {
        if (argc < 3) { usage(); return 1; }
        blkdev_t *d = by_name(argv[2]);
        if (!d)         { kprintf("usb: no device '%s'\n", argv[2]); return 1; }
        if (!is_usb(d)) { kprintf("usb: %s is not USB storage. This command only\n"
                                  "     formats removable disks; use the installer\n"
                                  "     for a fixed one.\n", argv[2]); return 1; }
        int yes = 0;
        for (int i = 3; i < argc; i++) if (strcmp(argv[i], "--yes") == 0) yes = 1;
        if (!yes) {
            char sz[12]; sh_human(d->sectors * d->sector_size, sz);
            kprintf("usb: this would erase %s (%s, %s).\n"
                    "     Everything on it goes. Add --yes if you mean it.\n",
                    d->name, sz, d->model[0] ? d->model : "(disk)");
            return 1;
        }
        const char *label = "BOLTUSB";
        for (int i = 3; i < argc; i++) if (strcmp(argv[i], "--yes") != 0) label = argv[i];

        if (d->sectors < 70000) {
            kprintf("usb: %s is too small for FAT32. A legal FAT32 volume needs\n"
                    "     more than 65525 clusters -- about 35 MB at the smallest\n"
                    "     cluster size -- and this disk has %lu sectors. Anything\n"
                    "     smaller is FAT16 whatever it is labelled, and a strict\n"
                    "     reader will refuse it.\n",
                    d->name, (unsigned long)d->sectors);
            return 1;
        }
        if (fat32_mounted()) { fat32_flush(); fat32_unmount(); }
        if (fat32_format(d, label) != 0) {
            kprintf("usb: could not write a FAT32 volume to %s\n", d->name);
            return 1;
        }
        if (fat32_mount(d) != 0) {
            kprintf("usb: formatted %s, but it will not mount back. That is a\n"
                    "     bug in the formatter, not in your disk.\n", d->name);
            return 1;
        }
        char sz[12]; sh_human(fat32_free_bytes(), sz);
        kprintf("usb: formatted %s as FAT32 '%s', %s free, and mounted it\n",
                d->name, fat32_label(), sz);
        return 0;
    }

    usage();
    return 1;
}
