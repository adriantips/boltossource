// /sys/kernel/thunder/report: everything the drivers know about this PC, for whoever has to fix it from far away.
// No serial numbers, no addresses, nothing anybody typed. Root only, all the same.
#include "k.h"
#include <stdio.h>
#include "again.h"
#include "acpi.h"
#include "netif.h"
#include "hw.h"
#include "block.h"
#include "report.h"
#include "loader.h"
#include "cpuspeed.h"
#include "guard.h"
#include <stdarg.h>
extern char g_cpuname[], g_cmdline[]; extern u64 g_tschz; int pci_list(struct pci_dev *o, int n);

static char *rb; static u32 rn; static int busy; enum { CAP = 1 << 19 };
void say(const char *fmt, ...) { if (!rb || rn >= CAP - 1) return; va_list a; va_start(a, fmt); int k = vsnprintf(rb + rn, CAP - rn, fmt, a); va_end(a); if (k > 0) rn = MIN(rn + (u32)k, (u32)CAP - 1); }
void say_hex(const char *what, const void *p, int n) { const u8 *b = p; say("%s", what); for (int i = 0; i < n; i++) say("%s%02x", i && i % 32 == 0 ? "\n    " : i % 4 ? "" : " ", b[i]); say("\n"); }

static void cpu_part(void) {
    u32 a, b, c, d; say("## CPU\n%s, %d cores, %lu MHz clock\n", g_cpuname, g_ncpu, g_tschz / 1000000);
    static const u32 lf[][2] = { { 0, 0 }, { 1, 0 }, { 4, 0 }, { 4, 1 }, { 4, 2 }, { 4, 3 }, { 5, 0 }, { 6, 0 }, { 7, 0 }, { 7, 1 }, { 10, 0 }, { 11, 0 }, { 11, 1 }, { 13, 0 }, { 13, 1 }, { 21, 0 }, { 22, 0 }, { 0x80000001, 0 }, { 0x80000007, 0 }, { 0x80000008, 0 } };
    cpuidx(0, 0, &a, &b, &c, &d); u32 top = a; cpuidx(0x80000000, 0, &a, &b, &c, &d); u32 xt = a;
    for (u32 i = 0; i < ARRLEN(lf); i++) { if (lf[i][0] > (lf[i][0] >> 31 ? xt : top)) continue; cpuidx(lf[i][0], lf[i][1], &a, &b, &c, &d); say("cpuid %x.%x  %08x %08x %08x %08x\n", lf[i][0], lf[i][1], a, b, c, d); }
    static const struct { u32 n; const char *what; } m[] = { { 0x1B, "apic base" }, { 0x3A, "features" }, { 0x8B, "microcode" }, { 0xCE, "platform" }, { 0xE2, "c-state limits" }, { 0xE7, "mperf" }, { 0xE8, "aperf" }, { 0x10A, "arch" }, { 0x198, "speed now" }, { 0x199, "speed asked" }, { 0x19A, "duty" }, { 0x19C, "heat, core" }, { 0x1A0, "misc" }, { 0x1A2, "heat limit" },
        { 0x1AD, "turbo steps" }, { 0x1B0, "energy bias" }, { 0x1B1, "heat, chip" }, { 0x1FC, "power control" }, { 0x277, "memory types" }, { 0x2FF, "mtrr default" }, { 0x606, "power units" }, { 0x610, "power limits" }, { 0x611, "energy used" }, { 0x614, "power design" }, { 0x64F, "why it's slower" }, { 0x770, "hwp on" }, { 0x771, "hwp range" }, { 0x774, "hwp asked" }, { 0xC0010015, "amd hwcr" }, { 0xC0010061, "amd p-limits" }, { 0xC0010063, "amd p-state" }, { 0xC0010064, "amd p0" } };
    u64 v; for (u32 i = 0; i < ARRLEN(m); i++) if (!raw_rdmsr(m[i].n, &v)) say("msr %x  %016lx  %s\n", m[i].n, v, m[i].what);
    if (!raw_rdmsr(0xFE, &v)) for (u32 i = 0, n = (u32)v & 0xFF; i < n && i < 16; i++) { u64 p = 0, q = 0; raw_rdmsr(0x200 + i * 2, &p); raw_rdmsr(0x201 + i * 2, &q); if (q >> 11 & 1) say("mtrr %u  %016lx %016lx\n", i, p, q); }
    for (int i = 0; i < g_ncpu; i++) say("core %d: apic %u, %lu interrupts, idle %lu s\n", i, g_cpu[i].apic, g_cpu[i].irqs, idle_time(i) / 1000000000);
}
static void acpi_part(void) {
    const struct acpi_info *ai = acpi_get(); say("\n## Firmware\nacpi %d, %d cores, %d io-apics, hpet %lx, profile %d\n", ai->revision, ai->cpu_count, ai->ioapic_count, ai->hpet_addr, acpi_pm_profile());
    static const char *const t[] = { "FACP", "APIC", "MCFG", "HPET", "LPIT", "WSMT", "DMAR", "BGRT", "TPM2", "NHLT", "SSDT", "DBG2", "SPCR", "SRAT", "UEFI", "BOOT", "WAET" };
    for (u32 i = 0; i < ARRLEN(t); i++) { const struct acpi_sdt_header *h = acpi_find(t[i]); if (!h) continue; say("%s rev %u, %u bytes\n", t[i], h->revision, h->length); if (i < 5) say_hex("   ", (const u8 *)h + 36, (int)MIN(h->length - 36, 320u)); }
    for (int i = 0; i < ai->iso_count; i++) say("irq %u comes in at %u, flags %x\n", ai->iso[i].source, ai->iso[i].gsi, ai->iso[i].flags);
}
static void pci_part(void) {
    static struct pci_dev p[128]; int n = pci_list(p, 128); say("\n## PCI\n");
    for (int i = 0; i < n; i++) {
        struct pci_dev *d = &p[i]; int br = pci_read16(d, 0x0E) & 0x7F, bars = br == 1 ? 2 : br == 0 ? 6 : 0; u16 cmd = pci_read16(d, 4), st = pci_read16(d, 6);
        say("%02x:%02x.%u %04x:%04x rev %02x class %02x%02x%02x of %04x:%04x cmd %04x st %04x irq %u", d->bus, d->slot, d->func, d->vendor, d->device, d->revision, d->class, d->subclass, d->prog_if, br ? 0 : pci_read16(d, 0x2C), br ? 0 : pci_read16(d, 0x2E), cmd, st, pci_read16(d, 0x3C) & 0xFF);
        if (br == 1) say(" bus %x", pci_read32(d, 0x18) & 0xFFFFFF);
        for (int k = 0; k < bars; k++) { u32 v = pci_read32(d, (u8)(16 + k * 4)); if (v) say(" %d=%x", k, v); }
        if (st & 16) for (u8 at = pci_read16(d, 0x34) & 0xFC, k = 0; at && k < 32; at = (pci_read16(d, at) >> 8) & 0xFC, k++) {
            u8 id = (u8)pci_read16(d, at);
            if (id == 1) say(" [power D%u]", pci_read16(d, (u8)(at + 4)) & 3);
            else if (id == 5) say(" [msi%s]", pci_read16(d, (u8)(at + 2)) & 1 ? " on" : "");
            else if (id == 17) say(" [msix %u%s]", (pci_read16(d, (u8)(at + 2)) & 0x7FF) + 1, pci_read16(d, (u8)(at + 2)) >> 15 ? " on" : "");
            else if (id == 16) { u32 cap = pci_read32(d, (u8)(at + 12)); u16 now = pci_read16(d, (u8)(at + 18)), ctl = pci_read16(d, (u8)(at + 16)), dc = pci_read16(d, (u8)(at + 8)); say(" [pcie gen%u x%u of gen%u x%u, aspm %u/%u, payload %u/%u]", now & 15, now >> 4 & 63, cap & 15, cap >> 4 & 63, ctl & 3, cap >> 10 & 3, dc >> 5 & 7, dc >> 12 & 7); }
            else say(" [%x]", id);
        }
        say("\n");
    }
}
static void start_part(void) { if (!g_more.t0) return; u64 k = g_tschz / 1000; say("\n## Starting\nthe PC took %lu ms to get to us, the loader %lu ms\n", g_more.t0 / k, (g_more.t1 - g_more.t0) / k); for (u32 i = 0; i < g_more.n; i++) say("%ux%u ", g_more.wh[i][0], g_more.wh[i][1]); say("\n"); }
static void screen_part(void) { extern char g_gpuname[]; extern u8 *g_fb; extern u64 g_fbpa; extern u32 g_fbw, g_fbh, g_fbp; say("\n## Screen\n%ux%u, %u bytes a line, at %lx\n", g_fbw, g_fbh, g_fbp, g_fbpa);
    say("%s\n%u pictures from the firmware, %u in use, %u monitors introduced themselves\n", g_gpuname, g_more.gops, g_more.scrs, g_more.said);
    for (u32 i = 0; i < g_more.scrs && i < 4; i++) { struct bootscr *c = &g_more.scr[i]; say("  picture %u: %ux%u at %lx, its monitor wants %ux%u\n", i + 1, c->w, c->h, c->fb, c->mw, c->mh); }
    for (u32 i = 0; i < g_more.gops && i < 8; i++) { struct bootgop *o = &g_more.all[i]; say("  offered %u: %ux%u now, %ux%u at most, %u sizes, kind %u, at %lx, monitor %x\n", i + 1, o->w, o->h, o->topw, o->toph, o->modes, o->fmt, o->fb, o->edid); }
    if (g_more.csm) say("  the board runs in compatibility mode (CSM). Off is better: it often keeps the picture small\n");
    say("  sizes:"); for (u32 i = 0; i < g_more.n && i < 64; i++) say(" %ux%u", g_more.wh[i][0], g_more.wh[i][1]); say("\n");
    for (u32 i = 0; i < g_more.said && i < 2; i++) { static u8 e[128]; memcpy(e, g_more.edid[i], 128); memset(e + 12, 0, 6); for (int k = 54; k < 126; k += 18) if (!(e[k] | e[k + 1]) && e[k + 3] == 0xFF) memset(e + k + 4, 0, 14); say_hex("  monitor", e, 128); }      // without its serial number
}
static void disk_part(void) {
    say("\n## Disks\n"); for (int i = 0; i < g_nbdev; i++) { struct bdev *b = g_bdev[i]; if (!b || b->gone) continue; if (b->whole == b) say("%s: %s, %lu MB, read %lu MB, wrote %lu MB\n", b->name, b->d ? b->d->model : "in memory", b->nsec >> 11, b->nrd >> 11, b->nwr >> 11); else say("  %s: from %lu, %lu MB%s%s\n", b->name, b->start, b->nsec >> 11, b->start & 7 ? ", crooked" : "", b->users ? ", in use" : ""); }
    nvme_tell(); sata_tell();
}
static void net_part(void) {
    say("\n## Network\n"); for (struct netif *n = netif_list(); n; n = n->next) say("%s: made by %02x:%02x:%02x, %s, in %lu (%lu MB, %lu lost), out %lu (%lu MB, %lu failed)\n", n->name, n->mac[0], n->mac[1], n->mac[2], n->link_up ? "cable in" : "no cable", n->rx_packets, n->rx_bytes >> 20, n->rx_dropped, n->tx_packets, n->tx_bytes >> 20, n->tx_errors);
    void nic_tell(void (*say)(const char *, ...)); nic_tell(say);
}
static void usb_part(void) { say("\n## USB\n"); usb_turn(); static void (*const u[])(void) = { c0_usb_tell, c1_usb_tell, c2_usb_tell, c3_usb_tell }; for (int i = 0; i < 4; i++) u[i](); usb_done(); usbdisk_tell(); }
static void mem_part(void) { say("\n## Memory\n"); again_map(); }

static long rp_rd(struct file *f, struct uio *u, u64 *pos) {
    if (cur->p->euid) return -EPERM;
    if (!f->priv) {
        if (busy) return -EBUSY;
        busy = 1; rn = 0; rb = kzalloc(CAP); if (!rb) { busy = 0; return -ENOMEM; }
        extern const char *const g_stamp; say("ThunderOS kernel %s\nstarted with: %s\nup %lu s\n\n", g_stamp, g_cmdline, now_ns() / 1000000000);
        cpu_part(); mem_part(); say("\n## Speed\n"); power_tell(say); say("\n## Locks\n"); guard_tell(say); acpi_part(); pci_part(); start_part(); screen_part(); disk_part(); net_part(); usb_part(); say("\n## Sound\n"); hda_tell(say);
        f->priv = rb; f->ra.next = rn; rb = 0; busy = 0;
    }
    if (*pos >= f->ra.next) return 0;
    long r = uio_put(u, (char *)f->priv + *pos, MIN(f->ra.next - *pos, u->left)); if (r > 0) *pos += (u64)r; return r;
}
static void rp_close(struct file *f) { kfree(f->priv); f->priv = 0; }
const struct fops report_fops = { .read = rp_rd, .close = rp_close };
