#include "boot.h"

    .syntax unified
    .arm
    .text
    .globl _head
_head:
    b       start32
    .ascii  "eGON.BT0"
    .long   0x5F0A6C39
    .long   0
    .ascii  "BOLT"
    .long   0
    .long   0
    .long   0
    .long   0
    .long   0

    .org    OFF_START32
start32:
    ldr     r0, =SRAM_BASE + OFF_FEL_STASH
    str     sp, [r0]
    str     lr, [r0, #4]
    mrs     r1, cpsr
    str     r1, [r0, #8]
    mrc     p15, 0, r1, c1, c0, 0
    str     r1, [r0, #12]
    mrc     p15, 0, r1, c12, c0, 0
    str     r1, [r0, #16]
    mrs     r1, SP_irq
    str     r1, [r0, #20]

    ldr     r1, =RVBAR_A
    ldr     r0, =SRAM_VER_REG
    ldr     r0, [r0]
    ands    r0, r0, #0xFF
    ldrne   r1, =RVBAR_B
    ldr     r0, =BOOT0_ENTRY64
    str     r0, [r1]
    dsb     sy
    isb     sy
    mrc     p15, 0, r0, c12, c0, 2
    orr     r0, r0, #3
    mcr     p15, 0, r0, c12, c0, 2
    isb     sy
1:  wfi
    b       1b
    .ltorg

    .org    OFF_BACK_IN_32
back_in_32:
    ldr     r2, =HOTPLUG_FLAG
    mov     r1, #0
    str     r1, [r2]
    ldr     r0, =SRAM_BASE + OFF_FEL_STASH
    ldr     r1, [r0, #8]
    msr     cpsr_fc, r1
    isb     sy
    ldr     sp, [r0]
    ldr     lr, [r0, #4]
    ldr     r1, [r0, #20]
    msr     SP_irq, r1
    ldr     r1, [r0, #16]
    mcr     p15, 0, r1, c12, c0, 0
    ldr     r1, [r0, #12]
    mcr     p15, 0, r1, c1, c0, 0
    isb     sy
    bx      lr
    .ltorg

    .org    OFF_FEL_STASH
fel_stash:
    .space  32

    .org    0x1000
