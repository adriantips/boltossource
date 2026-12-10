#include <stdint.h>
#include "boot.h"
#include "io.h"
#include "kprintf.h"
#include "buildid.h"
#include "serial.h"
#include "console.h"
#include "framebuffer.h"
#include "gpu.h"
#include "gdt.h"
#include "interrupts.h"
#include "pic.h"
#include "pit.h"
#include "acpi.h"
#include "apic.h"
#include "hpet.h"
#include "timeout.h"
#include "smp.h"
#include "pmm.h"
#include "vmm.h"
#include "mm.h"
#include "syscall.h"
#include "kheap.h"
#include "notify.h"
#include "keyboard.h"
#include "mouse.h"
#include "fs.h"
#include "ata.h"
#include "ahci.h"
#include "blk.h"
#include "nvme.h"
void virtio_blk_init(void);
#include "xhci.h"
#include "sysreg.h"
#include "sched.h"
#include "shell.h"
#include "gui.h"
#include "netif.h"
#include "ns.h"
#include "vfs.h"
#include "proc.h"
#include "fat32.h"
#include "ext2.h"
#include "audio.h"
#include "dhcp.h"
#include "netcfg.h"
#include "wifi.h"
#include "net6.h"
#include "ntp.h"
#include "hw.h"
#include "users.h"
#include "keymap.h"
#include "kbdlayout.h"

_Static_assert(sizeof(struct bootinfo) == 40, "boot.asm copies BOOTINFO_SZ bytes");
_Static_assert(__builtin_offsetof(struct bootinfo, e820_count) == 24, "BI_E820_COUNT");
_Static_assert(__builtin_offsetof(struct bootinfo, e820_addr)  == 28, "BI_E820_ADDR");
#include "ttf.h"
#include "string.h"
#include "kprintf.h"

static void cpu_harden(void) {
    uint32_t a, b, c, d;
    cpuidx(7, 0, &a, &b, &c, &d);
    uint64_t cr4; __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    int smep = (b >> 7)  & 1;
    int umip = (c >> 2)  & 1;
    if (smep) cr4 |= (1ull << 20);
    if (umip) cr4 |= (1ull << 11);
    if (smep || umip) __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    kprintf("[ok] CPU hardening: SMEP=%s UMIP=%s\n", smep ? "on" : "n/a", umip ? "on" : "n/a");
}

static uint64_t demo_beats[2];

uint64_t demo_thread_beats(int which) {
    return (which >= 0 && which < 2) ? demo_beats[which] : 0;
}

static void demo_beat(int which) {
    uint64_t last = 0;
    for (;;) {
        if (pit_ticks() - last >= 1000) { last = pit_ticks(); demo_beats[which]++; }
        hlt();
    }
}
static void demo_thread_a(void) { demo_beat(0); }
static void demo_thread_b(void) { demo_beat(1); }

#define WATCHDOG_STARVE_TICKS  5000
#define WATCHDOG_FRAG_LARGEST  (1u << 20)
#define WATCHDOG_FRAG_FREE     (8u << 20)

static void watchdog_thread(void) {
    uint64_t last = 0;
    int warned_slot = -1, warned_heap = 0, warned_frag = 0;
    uint64_t warned_fails = 0;
    for (;;) {
        if (pit_ticks() - last >= 1000) {
            last = pit_ticks();

            int slot = sched_starved(WATCHDOG_STARVE_TICKS);
            if (slot >= 0 && slot != warned_slot) {
                warned_slot = slot;
                kprintf("[watchdog] thread %d (%s) has not run for %lu ticks; "
                        "it is probably wedged with interrupts off\n",
                        slot, sched_name(slot), (unsigned long)sched_idle_ticks(slot));
            } else if (slot < 0) {
                warned_slot = -1;
            }

            kheap_stats hs;
            kheap_get_stats(&hs);
            if (hs.total && hs.used * 100 / hs.total >= 90) {
                if (!warned_heap) {
                    warned_heap = 1;
                    kprintf("[watchdog] kernel heap %lu%% full (%lu of %lu KiB)\n",
                            (unsigned long)(hs.used * 100 / hs.total),
                            (unsigned long)(hs.used >> 10), (unsigned long)(hs.total >> 10));
                    notify_error("Memory", "the kernel heap is nearly full");
                }
            } else {
                warned_heap = 0;
            }
            if (hs.free_bytes >= WATCHDOG_FRAG_FREE &&
                hs.largest_free < WATCHDOG_FRAG_LARGEST) {
                if (!warned_frag) {
                    warned_frag = 1;
                    kprintf("[watchdog] kernel heap fragmented: %lu KiB free, "
                            "largest block %lu KiB, %lu free blocks\n",
                            (unsigned long)(hs.free_bytes >> 10),
                            (unsigned long)(hs.largest_free >> 10),
                            (unsigned long)hs.free_blocks);
                }
            } else {
                warned_frag = 0;
            }
            if (hs.failures > warned_fails) {
                kprintf("[watchdog] %lu kernel allocation%s have failed "
                        "(largest free block %lu KiB)\n",
                        (unsigned long)hs.failures, hs.failures == 1 ? "" : "s",
                        (unsigned long)(hs.largest_free >> 10));
                notify_error("Memory", "a kernel allocation could not be satisfied");
                warned_fails = hs.failures;
            }
        }
        hlt();
    }
}

extern const uint8_t _binary_hello_elf_start[];
extern const uint8_t _binary_hello_elf_end[];
extern const uint8_t _binary_js_elf_start[];
extern const uint8_t _binary_js_elf_end[];
extern const uint8_t _binary_browser_elf_start[];
extern const uint8_t _binary_browser_elf_end[];
extern const uint8_t _binary_crashme_elf_start[];
extern const uint8_t _binary_crashme_elf_end[];
extern const uint8_t _binary_chime_wav_start[];
extern const uint8_t _binary_chime_wav_end[];
extern const uint8_t _binary_blip_wav_start[];
extern const uint8_t _binary_blip_wav_end[];
extern const uint8_t _binary_netget_elf_start[];
extern const uint8_t _binary_netget_elf_end[];
extern const uint8_t _binary_boltcraft_elf_start[];
extern const uint8_t _binary_boltcraft_elf_end[];
extern const uint8_t _binary_mountain_1024x768_jpg_start[], _binary_mountain_1024x768_jpg_end[];
extern const uint8_t _binary_mountain_1280x720_jpg_start[], _binary_mountain_1280x720_jpg_end[];
extern const uint8_t _binary_mountain_1920x1080_jpg_start[], _binary_mountain_1920x1080_jpg_end[];
extern const uint8_t _binary_mountain_2560x1440_jpg_start[], _binary_mountain_2560x1440_jpg_end[];
extern const uint8_t _binary_mountain_3840x2160_jpg_start[], _binary_mountain_3840x2160_jpg_end[];
extern const uint8_t _binary_aurora_1024x768_jpg_start[], _binary_aurora_1024x768_jpg_end[];
extern const uint8_t _binary_aurora_1280x720_jpg_start[], _binary_aurora_1280x720_jpg_end[];
extern const uint8_t _binary_aurora_1920x1080_jpg_start[], _binary_aurora_1920x1080_jpg_end[];
extern const uint8_t _binary_aurora_2560x1440_jpg_start[], _binary_aurora_2560x1440_jpg_end[];
extern const uint8_t _binary_aurora_3840x2160_jpg_start[], _binary_aurora_3840x2160_jpg_end[];
extern const uint8_t _binary_aurora_light_1024x768_jpg_start[], _binary_aurora_light_1024x768_jpg_end[];
extern const uint8_t _binary_aurora_light_1280x720_jpg_start[], _binary_aurora_light_1280x720_jpg_end[];
extern const uint8_t _binary_aurora_light_1920x1080_jpg_start[], _binary_aurora_light_1920x1080_jpg_end[];
extern const uint8_t _binary_aurora_light_2560x1440_jpg_start[], _binary_aurora_light_2560x1440_jpg_end[];
extern const uint8_t _binary_aurora_light_3840x2160_jpg_start[], _binary_aurora_light_3840x2160_jpg_end[];

static void seed_mkparents(const char *path) {
    char dir[FS_PATH_MAX];
    for (int i = 1; path[i]; i++) {
        if (path[i] != '/' || i >= (int)sizeof dir) continue;
        memcpy(dir, path, (uint64_t)i);
        dir[i] = 0;
        if (!fs_lookup(dir)) fs_create(dir, 1);
    }
}

static int seed_blob(const char *path, const uint8_t *start, const uint8_t *end) {
    uint64_t len = (uint64_t)(end - start);
    fs_node *n = fs_lookup(path);
    if (!n) { seed_mkparents(path); n = fs_create(path, 0); }
    if (!n || fs_write(n, start, (uint32_t)len) != 0) {
        kprintf("[--] could not seed %s\n", path);
        return -1;
    }
    kprintf("[ok] seeded %s (%lu bytes)\n", path, len);
    return 0;
}

static void seed_system_sounds(void) {
    seed_blob("/usr/share/sounds/chime.wav",
              _binary_chime_wav_start, _binary_chime_wav_end);
    seed_blob("/usr/share/sounds/blip.wav",
              _binary_blip_wav_start, _binary_blip_wav_end);
}

static void seed_wallpapers(void) {
    seed_blob("/usr/share/wallpapers/mountain-1024x768.jpg",
              _binary_mountain_1024x768_jpg_start, _binary_mountain_1024x768_jpg_end);
    seed_blob("/usr/share/wallpapers/mountain-1280x720.jpg",
              _binary_mountain_1280x720_jpg_start, _binary_mountain_1280x720_jpg_end);
    seed_blob("/usr/share/wallpapers/mountain-1920x1080.jpg",
              _binary_mountain_1920x1080_jpg_start, _binary_mountain_1920x1080_jpg_end);
    seed_blob("/usr/share/wallpapers/mountain-2560x1440.jpg",
              _binary_mountain_2560x1440_jpg_start, _binary_mountain_2560x1440_jpg_end);
    seed_blob("/usr/share/wallpapers/mountain-3840x2160.jpg",
              _binary_mountain_3840x2160_jpg_start, _binary_mountain_3840x2160_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-1024x768.jpg",
              _binary_aurora_1024x768_jpg_start, _binary_aurora_1024x768_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-1280x720.jpg",
              _binary_aurora_1280x720_jpg_start, _binary_aurora_1280x720_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-1920x1080.jpg",
              _binary_aurora_1920x1080_jpg_start, _binary_aurora_1920x1080_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-2560x1440.jpg",
              _binary_aurora_2560x1440_jpg_start, _binary_aurora_2560x1440_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-3840x2160.jpg",
              _binary_aurora_3840x2160_jpg_start, _binary_aurora_3840x2160_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-light-1024x768.jpg",
              _binary_aurora_light_1024x768_jpg_start, _binary_aurora_light_1024x768_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-light-1280x720.jpg",
              _binary_aurora_light_1280x720_jpg_start, _binary_aurora_light_1280x720_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-light-1920x1080.jpg",
              _binary_aurora_light_1920x1080_jpg_start, _binary_aurora_light_1920x1080_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-light-2560x1440.jpg",
              _binary_aurora_light_2560x1440_jpg_start, _binary_aurora_light_2560x1440_jpg_end);
    seed_blob("/usr/share/wallpapers/aurora-light-3840x2160.jpg",
              _binary_aurora_light_3840x2160_jpg_start, _binary_aurora_light_3840x2160_jpg_end);
}

static void launch_user_demo(void) {
    syscall_init();   kprintf("[ok] SYSCALL/SYSRET armed (LSTAR + EFER.SCE)\n");

    seed_blob("/bin/js",      _binary_js_elf_start,      _binary_js_elf_end);
    seed_blob("/bin/browser", _binary_browser_elf_start, _binary_browser_elf_end);
    seed_blob("/bin/crashme", _binary_crashme_elf_start, _binary_crashme_elf_end);
    seed_blob("/bin/netget",  _binary_netget_elf_start,  _binary_netget_elf_end);
    seed_blob("/bin/boltcraft", _binary_boltcraft_elf_start, _binary_boltcraft_elf_end);
    if (seed_blob("/bin/hello", _binary_hello_elf_start, _binary_hello_elf_end) != 0)
        return;

    if (proc_exec("/bin/hello") < 0)
        kprintf("[--] proc_exec(/bin/hello) failed\n");
}

void stackguard_seed(void);

static uint32_t g_boot_flags;

uint32_t boot_flags(void)     { return g_boot_flags; }
int      boot_is_safe(void)   { return (g_boot_flags & (BOOT_SAFE | BOOT_RECOVERY)) != 0; }
int      boot_is_recovery(void) { return (g_boot_flags & BOOT_RECOVERY) != 0; }
const char *boot_mode_name(void) {
    if (g_boot_flags & BOOT_RECOVERY) return "recovery";
    if (g_boot_flags & BOOT_SAFE)     return "safe";
    return "normal";
}

void kmain(struct bootinfo *bi) {
    stackguard_seed();
    g_boot_flags = bi->boot_flags;

    serial_init();
    fb_init(bi);
    console_init();

    kprintf("==================================================\n");
    kprintf("   BoltOS kernel  -  64-bit long mode\n");
    kprintf("   build %s\n", BOLT_BUILD_ID);
    kprintf("==================================================\n");
    kprintf("[ok] boot mode: %s%s\n", boot_mode_name(),
            (g_boot_flags & BOOT_FSCK) ? " (+fsck)" : "");
    if (fb_present())
        kprintf("[ok] framebuffer %ux%u @0x%lx (32bpp)\n",
                fb_width(), fb_height(), bi->fb_addr);
    else
        kprintf("[--] no framebuffer; serial only\n");

    gpu_init();

    gdt_init();   kprintf("[ok] GDT + TSS loaded\n");
    idt_init();   kprintf("[ok] IDT (256 vectors)\n");
    pic_init();   kprintf("[ok] PIC remapped to 0x20-0x2F\n");

    pmm_init(bi);
    vmm_init();   kprintf("[ok] VMM online (kernel PML4 @0x%lx)\n", vmm_kernel_pml4());
    kheap_init();
    { uint64_t hb, hs; kheap_window(&hb, &hs);
      kprintf("[ok] kernel heap online (%lu MiB @ 0x%lx)\n", hs >> 20, hb); }
    cpu_harden();

    {
        uint64_t as = vmm_new_address_space();
        uint64_t pg = pmm_alloc_frame();
        vmm_map(as, 0x400000, pg, PTE_PRESENT | PTE_WRITE | PTE_USER);
        kprintf("[vmm] map 0x400000 -> 0x%lx, lookup -> 0x%lx %s\n",
                pg, vmm_get_phys(as, 0x400000),
                vmm_get_phys(as, 0x400000) == pg ? "OK" : "FAIL");
        vmm_unmap(as, 0x400000);
        pmm_free_frame(pg);
    }

    acpi_init();

    pit_init(1000);  kprintf("[ok] PIT @ 1000 Hz\n");
    timeout_init();
    int ps2_kbd = keyboard_init();
    kprintf("[%s] PS/2 keyboard%s\n", ps2_kbd ? "ok" : "--",
            ps2_kbd ? "" :
            kbd_ps2_present() ? ": the 8042 answers, but no keyboard on the port"
                              : ": no 8042 behind the legacy ports");
    int ps2_mouse = 0;
    if (fb_present()) {
        ps2_mouse = mouse_init((int)fb_width(), (int)fb_height());
        kprintf("[%s] PS/2 mouse%s\n", ps2_mouse ? "ok" : "--",
                ps2_mouse ? "" : ": nothing on the auxiliary port");
    }

    apic_init();
    hpet_init();

    sti();
    kprintf("[ok] interrupts enabled\n");

    smp_init();

    ata_init();
    ahci_init();
    nvme_init();
    virtio_blk_init();
    xhci_init();

    {
        int usb_kbd = 0, usb_mouse = 0;
        xhci_hid_counts(&usb_kbd, &usb_mouse);
        int keys = ps2_kbd + usb_kbd, points = ps2_mouse + usb_mouse;
        kprintf("[%s] input: %d keyboard%s (%d PS/2, %d USB), %d pointer%s "
                "(%d PS/2, %d USB)\n", (keys && points) ? "ok" : "--",
                keys, keys == 1 ? "" : "s", ps2_kbd, usb_kbd,
                points, points == 1 ? "" : "s", ps2_mouse, usb_mouse);
        if (!keys || !points) {
            console_reveal();
            kprintf("[--] nothing will respond to the %s.\n",
                    !keys && !points ? "keyboard or the mouse"
                                     : (!keys ? "keyboard" : "mouse"));
            if (!usb_kbd && !usb_mouse)
                kprintf("[--] no USB input was found. Either the controller "
                        "did not come up -- see the [xhci] lines -- or the "
                        "device is behind a hub, which this kernel does not "
                        "drive. On a UEFI boot the firmware stops driving your "
                        "keyboard the moment this kernel starts, so USB is the "
                        "only way it can work.\n");
        }
    }
    fs_init();       kprintf("[ok] ramfs mounted (/)\n");
    fs_persist_init();
    vfs_init();      kprintf("[ok] VFS (ramfs + /dev + /proc)\n");
    ns_init(); ns_boot();
    kprintf("[ok] namespace: '#I' on /net, '#s' on /srv, '#f' on /dev\n");

    for (int i = 0; i < blk_count(); i++) {
        blkdev_t *d = blk_get(i);
        if (d->is_boot || d == fs_persist_disk()) continue;
        int sd  = d->name[0] == 's' && d->name[1] == 'd';
        int usb = d->name[0] == 'u' && d->name[1] == 's' && d->name[2] == 'b';
        if (!sd && !usb) continue;
        if (fat32_mount(d) != 0) {
            if (usb) continue;
            if (!boot_is_recovery() && blk_is_blank_scratch(d) &&
                fat32_format(d, "BOLTFAT") == 0) {
                const char *welcome =
                    "BoltOS FAT32 volume.\r\n"
                    "Read/written by the in-kernel FAT32 driver, and by any PC.\r\n";
                fat32_write("/README.TXT", welcome, (uint32_t)strlen(welcome));
                fat32_mkdir("/DOCS");
            }
        }
        if (fat32_mounted()) break;
    }
    for (int i = 0; i < blk_count(); i++) {
        blkdev_t *d = blk_get(i);
        if (d->is_boot) continue;
        if (ext2_mount(d) == 0) break;
    }

    proc_init();
    seed_system_sounds();
    seed_wallpapers();
    users_init();    kprintf("[ok] user accounts (%d) loaded\n", users_count());
    keymap_init();   kprintf("[ok] %d keyboard shortcuts\n", keymap_count());
    kbd_layout_init();
    kprintf("[ok] keyboard layout: %s (%s), %d available\n",
            kbd_layout_name(kbd_layout_current()),
            kbd_layout_label(kbd_layout_current()), kbd_layout_count());
    ttf_init();
    sysreg_init();   kprintf("[ok] service + task registry\n");
    if (boot_is_safe()) {
        kprintf("[--] safe mode: skipping network + audio bring-up\n");
    } else {
        net_init();

        int saved = netcfg_load();

        if (g_netcfg.sim_radio) wifi_sim_start(0, 0);
        wifi_autoconnect();

        if (saved && !g_netcfg.use_dhcp)
            kprintf("[ok] network: static configuration from %s\n", NETCFG_PATH);
        else
            dhcp_configure(2000);
        netcfg_apply();

        nd6_autoconfigure(netif_default(), 2000);

        if (g_netcfg.ntp_enabled && ntp_sync(g_netcfg.ntp_server, 3000) == 0) {
            struct rtc_time nt; ntp_now(&nt);
            kprintf("[ok] clock synced by NTP: %u-%02u-%02u %02u:%02u:%02u UTC\n",
                    nt.year, nt.mon, nt.day, nt.hour, nt.min, nt.sec);
        }

        audio_init();
    }

    sched_init();
    sched_add(demo_thread_a, "demoA");
    sched_add(demo_thread_b, "demoB");
    sched_add(watchdog_thread, "watchdog");
    launch_user_demo();
    kprintf("[ok] preemptive scheduler (%d threads)\n", sched_count());

    evlog("framebuffer console came up");
    evlog("memory managers initialised");
    evlog("timer and keyboard online");
    evlog("ramfs mounted and shell started");

    kprintf("\n--- input (build %s) ---\n", BOLT_BUILD_ID);
    xhci_report();
    kprintf("[ps2] 8042 %s, keyboard %s, mouse %s\n",
            kbd_ps2_present()  ? "answers"  : "absent",
            kbd_ps2_keyboard() ? "present"  : "none on the port",
            mouse_ps2_present() ? "present" : "none on the port");

    if (fb_present() && !boot_is_safe()) {
        kprintf("\nBoltOS is up. Launching desktop.\n");
        gui_run();
    }

    console_reveal();
    kprintf("\nBoltOS is up (%s mode). Starting BoltShell.\n", boot_mode_name());
    if (boot_is_safe())
        kprintf("The desktop is not running. 'help' lists commands; "
                "'reboot' returns to a normal boot.\n");
    shell_run();
}
