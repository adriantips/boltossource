#include "boot.h"

    .section .text.head, "ax"
    .globl _start
_start:
    .incbin START32_BIN
    .space  0x1000

entry64:
    ldr     x0, =BOOT0_STACK_TOP
    mov     sp, x0
    msr     daifset, #0xF
    mrs     x0, sctlr_el3
    orr     x0, x0, #(1 << 12)
    msr     sctlr_el3, x0
    isb

    ldr     x1, =__bss_start
    ldr     x2, =__bss_end
1:  cmp     x1, x2
    b.hs    2f
    str     xzr, [x1], #8
    b       1b
2:
    bl      boot0_main
3:  wfi
    b       3b
    .ltorg

    .text
    .globl return_to_fel
return_to_fel:
    ldr     x2, =HOTPLUG_FLAG
    ldr     w0, =HOTPLUG_MAGIC
    str     w0, [x2]
    ldr     x2, =HOTPLUG_ENTRY
    ldr     w0, =SRAM_BASE + OFF_BACK_IN_32
    str     w0, [x2]
    ic      iallu
    dsb     sy
    isb
    mov     x0, #2
    msr     rmr_el3, x0
    isb
4:  wfi
    b       4b
    .ltorg
