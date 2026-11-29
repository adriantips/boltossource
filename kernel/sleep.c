#include <stdint.h>
#include <stddef.h>
#include <setjmp.h>
#include "sleep.h"
#include "acpi.h"
#include "apic.h"
#include "gdt.h"
#include "interrupts.h"
#include "pic.h"
#include "pit.h"
#include "hpet.h"
#include "io.h"
#include "mm.h"
#include "vmm.h"
#include "kheap.h"
#include "keyboard.h"
#include "mouse.h"
#include "framebuffer.h"
#include "gpu.h"
#include "gui.h"
#include "settings.h"
#include "audio.h"
#include "blk.h"
#include "hw.h"
#include "smp.h"
#include "syscall.h"
#include "string.h"
#include "kprintf.h"

#define WAKE_PHYS   0x9000
#define WAKE_PARAM  0x9F00

extern const uint8_t _binary_s3_wake_bin_start[];
extern const uint8_t _binary_s3_wake_bin_end[];

static jmp_buf   resume_to;
static uint32_t  suspends;
static const char *why = "";

static uint8_t resume_stack[8192] __attribute__((aligned(16)));

int         sleep_s3_ok(void);
uint32_t    sleep_count(void) { return suspends; }
const char *sleep_why(void)   { sleep_s3_ok(); return why; }

int sleep_s3_ok(void) {
    uint16_t a, b, pa, pb;
    (void)b; (void)pb;
    if (!acpi_sleep_type(3, &a, &b)) {
        why = "this firmware's DSDT declares no S3 state";
        return 0;
    }
    acpi_pm1_ports(&pa, &pb);
    if (!pa) {
        why = "the FADT gives no PM1a control register";
        return 0;
    }
    if (acpi_set_waking_vector(0) != 0) {
        why = "there is no FACS, so there is nowhere to leave a waking vector";
        return 0;
    }
    why = "";
    return 1;
}

static void mark(char c) { outb(0x3F8, (uint8_t)c); }

void s3_resume64(void);
void s3_resume64(void) {
    mark('g');
    gdt_init();
    mark('G');

    smp_reload_gs_base();

    mark('i');
    idt_init();

    mark('c');
    pci_restore_state();
    mark('p');
    pic_init();
    pit_init(1000);
    mark('a');
    apic_init();
    mark('h');
    hpet_init();
    mark('s');
    syscall_init();

    mark('k');
    keyboard_init();
    mouse_init((int)fb_width(), (int)fb_height());

    mark('d');
    blk_resume_all();

    mark('R');
    suspends++;
    longjmp(resume_to, 1);
}

static void video_restore(void) {
    if (!gpu_present()) return;
    settings_apply();
    gui_request_redraw();
}

static void quiesce(void) {
    audio_capture_close();
    audio_stop();
}

int sleep_suspend(void) {
    if (!sleep_s3_ok()) return -1;

    uint16_t slp_a, slp_b, pm1a, pm1b;
    acpi_sleep_type(3, &slp_a, &slp_b);
    acpi_pm1_ports(&pm1a, &pm1b);

    uint64_t len = (uint64_t)(_binary_s3_wake_bin_end - _binary_s3_wake_bin_start);
    if (len > 0x0F00) {
        why = "the resume trampoline does not fit below its parameter block";
        return -1;
    }
    memcpy(P2V(WAKE_PHYS), _binary_s3_wake_bin_start, len);
    volatile uint64_t *param = (volatile uint64_t *)P2V(WAKE_PARAM);
    param[0] = vmm_kernel_pml4();
    param[1] = (uint64_t)(uintptr_t)(resume_stack + sizeof resume_stack) & ~0xFull;
    param[2] = (uint64_t)(uintptr_t)&s3_resume64;

    if (acpi_set_waking_vector(WAKE_PHYS) != 0) {
        why = "the FACS would not take a waking vector";
        return -1;
    }

    kprintf("[s3] suspending: SLP_TYP %u on PM1a 0x%x, waking vector 0x%x\n",
            (unsigned)(slp_a >> 10), pm1a, WAKE_PHYS);

    quiesce();
    pci_save_state();

    if (setjmp(resume_to) == 0) {
        cli();
        outb(0x70, 0x0F);
        outb(0x71, 0xFE);
        outw(pm1a, (uint16_t)(slp_a | (1 << 13)));
        if (pm1b) outw(pm1b, (uint16_t)(slp_b | (1 << 13)));

        for (volatile int i = 0; i < 1000000; i++) __asm__ volatile("pause");
        sti();
        why = "the firmware accepted SLP_EN and stayed awake";
        kprintf("[s3] the machine did not sleep (%s)\n", why);
        return -1;
    }

    sti();

    video_restore();
    kprintf("[s3] resumed (suspend #%u). The application processors did not\n"
            "     come back -- they need a fresh INIT-SIPI-SIPI and nothing\n"
            "     here sends one, so this is the boot processor alone.\n",
            (unsigned)suspends);
    return 0;
}
