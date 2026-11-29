#pragma once
#include <stdint.h>

struct registers {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rax, rbx, rcx, rdx, rbp, rsi, rdi;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

typedef void (*irq_handler_t)(struct registers *);

void idt_init(void);
void idt_load(void);
void irq_install(int irq, irq_handler_t h);
void irq_install_pci(int irq, irq_handler_t h);

#define MSI_VECTOR_BASE 0x70
void msi_install(uint8_t vector, irq_handler_t h);

typedef struct registers *(*tick_hook_t)(struct registers *);
void irq_set_tick_hook(tick_hook_t h);

struct registers *isr_handler(struct registers *r);
