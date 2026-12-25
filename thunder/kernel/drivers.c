// The BoltOS drivers, called in the order they like.
#include "k.h"
#include "ata.h"
#include "xhci.h"
#include "keyboard.h"
#include "mouse.h"
#include "netif.h"
#include "blk.h"
#include "hw.h"
#include "driver.h"
void virtio_blk_init(void), ahci_init(void), nvme_init(void);
// Legacy interrupt lines are shared, and one nobody answers fires forever. So they start masked, and a driver
// that claims a line gets it back. Disks never do: they're polled.
static struct pci_dev pd[128]; static int npd;
void pci_intx(int line) {
    for (int i = 0; i < npd; i++) {
        u16 c = pci_read16(&pd[i], 4); int ln = pci_read16(&pd[i], 0x3C) & 0xFF;
        if (line < 0) { if (pd[i].class != 6) pci_write16(&pd[i], 4, c | 0x400); }
        else if (ln == line && pd[i].class != 1 && pd[i].class != 6) pci_write16(&pd[i], 4, c & ~0x400);
    }
}
void pci_hush(void) { for (int i = 0; i < npd; i++) if (pd[i].class != 6 && pd[i].class != 3) pci_write16(&pd[i], 4, (pci_read16(&pd[i], 4) & ~4) | 0x400); }      // no device writes to memory after this
int pci_list(struct pci_dev *o, int n) { int k = 0; for (; k < npd && k < n; k++) o[k] = pd[k]; return k; }
int pci_nth(int cls, int sub, int nth, struct pci_dev *o) { for (int i = 0; i < npd; i++) if (pd[i].class == cls && pd[i].subclass == sub && !nth--) { *o = pd[i]; return 1; } return 0; }
void drivers_init(void) {
    npd = pci_scan(pd, 128); if (npd > 128) npd = 128;
    pci_intx(-1);
    int k = keyboard_init(), m = mouse_init(1 << 15, 1 << 15); kprintf("[input] PS/2 keyboard %s, mouse %s\n", k ? "yes" : "no", m ? "yes" : "no");
    ata_init(); ahci_init(); nvme_init(); virtio_blk_init();
    xhci_init();
    void ktrace_init(void); ktrace_init(); input_init(); drm_init(); snd_init(); inet_init();
}

// /sys/kernel/thunder/hardware: what's in this PC, by number, and who drives the network cards. The names are the "thunder" command's job
int c0_usb_who(char *, int), c1_usb_who(char *, int), c2_usb_who(char *, int), c3_usb_who(char *, int);
static long hw_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; if (*pos) return 0;
    int cap = 24576, n = 0; char *b = kzalloc((u64)cap); if (!b) return -ENOMEM;
    for (int i = 0; i < npd && n < cap - 100; i++) { struct pci_dev *p = &pd[i]; const char *by = p->class == 2 ? driver_for_pci(p) : 0; n += snprintf(b + n, 100, "pci %02x:%02x.%u %04x:%04x %02x%02x%02x %04x:%04x%s%.20s\n", p->bus, p->slot, p->func, p->vendor, p->device, p->class, p->subclass, p->prog_if, pci_read16(p, 0x2C), pci_read16(p, 0x2E), p->class == 2 ? " " : "", p->class != 2 ? "" : by ? by : "-"); }
    int (*const who[])(char *, int) = { c0_usb_who, c1_usb_who, c2_usb_who, c3_usb_who }; for (int i = 0; i < 4; i++) n += who[i](b + n, cap - n);
    long r = uio_put(u, b, MIN((u64)n, u->left)); if (r > 0) *pos += (u64)r; kfree(b); return r;
}
const struct fops hw_fops = { .read = hw_rd };
