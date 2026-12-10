// boltkernel: the BoltOS kernel without the desktop. Memory, interrupts,
// a preemptive scheduler, ring 3, a file tree with namespaces, and a shell.
#include <stdint.h>
#include "boot.h"
#include "serial.h"
#include "framebuffer.h"
#include "console.h"
#include "kprintf.h"
#include "gdt.h"
#include "interrupts.h"
#include "pic.h"
#include "pmm.h"
#include "vmm.h"
#include "kheap.h"
#include "pit.h"
#include "timeout.h"
#include "keyboard.h"
#include "fs.h"
#include "vfs.h"
#include "ns.h"
#include "proc.h"
#include "sched.h"
#include "syscall.h"
#include "io.h"
#include "buildid.h"

void stackguard_seed(void);
void kshell_run(void);

extern const uint8_t _binary_hello_elf_start[], _binary_hello_elf_end[];

static uint32_t g_boot_flags;
uint32_t    boot_flags(void)       { return g_boot_flags; }
int         boot_is_safe(void)     { return 0; }
int         boot_is_recovery(void) { return 0; }
const char *boot_mode_name(void)   { return "lean"; }

static void seed(const char *path, const uint8_t *a, const uint8_t *b) {
    fs_node *n = fs_lookup(path);
    if (!n) n = fs_create(path, 0);
    if (n) fs_write(n, a, (uint32_t)(b - a));
}

void kmain(struct bootinfo *bi) {
    uint64_t t0 = rdtsc();
    stackguard_seed();
    g_boot_flags = bi->boot_flags;
    serial_init();
    fb_init(bi);
    console_init();
    console_reveal();
    kprintf("boltkernel %s (build %s)\n", BOLT_VERSION, BOLT_BUILD_ID);

    gdt_init();
    idt_init();
    pic_init();
    pmm_init(bi);
    vmm_init();
    kheap_init();
    pit_init(1000);
    timeout_init();
    keyboard_init();
    sti();

    fs_init();
    vfs_init();
    ns_init();
    ns_boot();
    proc_init();
    sched_init();
    syscall_init();
    if (!fs_lookup("/bin")) fs_create("/bin", 1);
    seed("/bin/hello", _binary_hello_elf_start, _binary_hello_elf_end);

    uint64_t hz = tsc_hz();
    kprintf("up in %lu ms: %lu MiB free, %u Hz timer, ring 3 armed\n",
            hz ? (unsigned long)((rdtsc() - t0) / (hz / 1000)) : 0ul,
            (unsigned long)(pmm_free_count() * 4096 >> 20), pit_hz());
    kshell_run();
}
