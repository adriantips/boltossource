#include <stdint.h>
#include "interrupts.h"
#include "kprintf.h"
#include "pic.h"
#include "apic.h"
#include "io.h"
#include "klog.h"
#include "console.h"
#include "sched.h"
#include "proc.h"

static irq_handler_t handlers[16];
static irq_handler_t shared[16][4];
static irq_handler_t msi_handlers[16];
static tick_hook_t   tick_hook;

void irq_install(int irq, irq_handler_t h) {
    if (irq >= 0 && irq < 16) handlers[irq] = h;
}

void irq_install_pci(int irq, irq_handler_t h) {
    if (irq < 0 || irq >= 16) return;
    // PCI lines are shared: two NICs on INTA# both get a look.
    if (handlers[irq] && handlers[irq] != h) {
        for (int i = 0; i < 4; i++)
            if (!shared[irq][i] || shared[irq][i] == h) { shared[irq][i] = h; break; }
    } else handlers[irq] = h;
    if (apic_active()) ioapic_route_pci_irq((uint8_t)irq, (uint8_t)(32 + irq));
}

void msi_install(uint8_t vector, irq_handler_t h) {
    if (vector >= MSI_VECTOR_BASE && vector < MSI_VECTOR_BASE + 16)
        msi_handlers[vector - MSI_VECTOR_BASE] = h;
}

void irq_set_tick_hook(tick_hook_t h) { tick_hook = h; }

#define IRQ_STORM_PER_TICK 10000

static uint32_t irq_count[16];
static int      irq_stuck[16];

static void irq_storm_check(void) {
    for (int i = 0; i < 16; i++) {
        if (irq_count[i] > IRQ_STORM_PER_TICK && !irq_stuck[i]) {
            irq_stuck[i] = 1;
            ioapic_mask_irq((uint8_t)i, 1);
            kprintf("[irq] line %d fired %u times in a millisecond and nothing "
                    "cleared it; masking it\n", i, (unsigned)irq_count[i]);
        }
        irq_count[i] = 0;
    }
}

static const char *exc[32] = {
    "Divide-by-zero", "Debug", "NMI", "Breakpoint", "Overflow",
    "BOUND range", "Invalid opcode", "Device not available", "Double fault",
    "Coproc segment", "Invalid TSS", "Segment not present", "Stack-segment",
    "General protection", "Page fault", "Reserved", "x87 FP",
    "Alignment check", "Machine check", "SIMD FP", "Virtualization",
    "Control protection", "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Hypervisor", "VMM comm", "Security", "Reserved"
};

static inline uint64_t read_cr3(void) { uint64_t v; __asm__ volatile("mov %%cr3,%0":"=r"(v)); return v; }

static int rbp_ok(uint64_t p) {
    if (p & 7) return 0;
    if (p >= 0x1000 && p < 0x100000000ull)   return 1;
    if (p >= 0xffffffff80000000ull)           return 1;
    return 0;
}

static void backtrace(uint64_t rbp, uint64_t rip) {
    kprintf("    backtrace:\n      #0 0x%lx\n", rip);
    for (int i = 1; i <= 16 && rbp_ok(rbp); i++) {
        uint64_t next = ((uint64_t *)rbp)[0];
        uint64_t ret  = ((uint64_t *)rbp)[1];
        if (ret < 0x1000) break;
        kprintf("      #%d 0x%lx\n", i, ret);
        if (next <= rbp || next - rbp > 0x40000) break;
        rbp = next;
    }
}

static void panic_dump(struct registers *r) {
    console_reveal();
    kprintf("\n\n================ KERNEL PANIC ================\n");
    kprintf("  CPU EXCEPTION #%lu", r->int_no);
    if (r->int_no < 32) kprintf(" (%s)", exc[r->int_no]);
    kprintf("   err=0x%lx\n", r->err_code);
    kprintf("  RIP=0x%016lx  CS=0x%lx  RFLAGS=0x%lx\n", r->rip, r->cs, r->rflags);
    kprintf("  RSP=0x%016lx  SS=0x%lx\n", r->rsp, r->ss);
    kprintf("  RAX=0x%016lx  RBX=0x%016lx\n", r->rax, r->rbx);
    kprintf("  RCX=0x%016lx  RDX=0x%016lx\n", r->rcx, r->rdx);
    kprintf("  RSI=0x%016lx  RDI=0x%016lx\n", r->rsi, r->rdi);
    kprintf("  RBP=0x%016lx  R8 =0x%016lx\n", r->rbp, r->r8);
    kprintf("  R9 =0x%016lx  R10=0x%016lx\n", r->r9,  r->r10);
    kprintf("  R11=0x%016lx  R12=0x%016lx\n", r->r11, r->r12);
    kprintf("  R13=0x%016lx  R14=0x%016lx  R15=0x%016lx\n", r->r13, r->r14, r->r15);
    kprintf("  CR2=0x%016lx  CR3=0x%016lx\n", read_cr2(), read_cr3());
    if (r->int_no == 14) {
        uint64_t e = r->err_code;
        kprintf("  page fault: %s while %s in %s mode%s%s\n",
                (e & 1) ? "protection-violation" : "non-present page",
                (e & 2) ? "write" : "read",
                (e & 4) ? "user" : "kernel",
                (e & 8)  ? ", reserved-bit set" : "",
                (e & 16) ? ", instruction fetch" : "");
    }
    backtrace(r->rbp, r->rip);
    kprintf("  System halted.\n");
    kprintf("=============================================\n");
}

struct registers *isr_handler(struct registers *r) {
    if (r->int_no < 32) {
        if ((r->cs & 3) == 3 && sched_current_proc() && !crash_in_progress()) {
            struct registers *next = proc_fault_kill(r);
            if (next) return next;
        }
        if (!crash_in_progress())
            crash_record("kernel panic", 0, r);
        panic_dump(r);
        kprintf("  (crash log saved to %s)\n", CRASH_LOG_PATH);
        for (;;) __asm__ volatile("cli; hlt");
    }

    if (r->int_no >= 32 && r->int_no < 48) {
        int irq = (int)r->int_no - 32;
        irq_count[irq]++;
        if (handlers[irq]) handlers[irq](r);
        for (int i = 0; i < 4 && shared[irq][i]; i++) shared[irq][i](r);
        if (apic_active()) lapic_eoi(); else pic_eoi(irq);
        if (irq == 0) {
            irq_storm_check();
            if (tick_hook) r = tick_hook(r);
        }
    }

    if (r->int_no >= MSI_VECTOR_BASE && r->int_no < MSI_VECTOR_BASE + 16) {
        irq_handler_t h = msi_handlers[r->int_no - MSI_VECTOR_BASE];
        if (h) h(r);
        if (apic_active()) lapic_eoi();
    }
    return r;
}
