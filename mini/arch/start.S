    .section .text.head, "ax"
    .globl _start
_start:
    b       real_start
    .long   0
    .quad   0x200000
    .quad   __image_size
    .quad   0x2
    .quad   0
    .quad   0
    .quad   0
    .ascii  "ARM\x64"
    .long   0

real_start:
    mov     x19, x0

    adr     x20, in_el1
    b       to_el1
in_el1:
    mov     x2, #(3 << 20)
    msr     cpacr_el1, x2
    isb

    ldr     x2, =__stack_top
    mov     sp, x2

    ldr     x2, =__bss_start
    ldr     x3, =__bss_end
1:  cmp     x2, x3
    b.hs    2f
    stp     xzr, xzr, [x2], #16
    b       1b
2:
    mov     x0, x19
    bl      mmu_init
    ldr     x2, =hyp_present
    str     w21, [x2]

    ldr     x2, =vectors
    msr     vbar_el1, x2
    isb

    mov     x0, x19
    bl      kmain
3:  wfe
    b       3b

to_el1:
    mov     x21, #0
    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    9f
    ldr     x2, =hyp_vectors
    msr     vbar_el2, x2
    msr     tpidr_el2, xzr
    mov     x21, #1

    mov     x2, #(1 << 31)
    msr     hcr_el2, x2
    mrs     x2, cnthctl_el2
    orr     x2, x2, #3
    msr     cnthctl_el2, x2
    msr     cntvoff_el2, xzr
    mrs     x2, midr_el1
    msr     vpidr_el2, x2
    mrs     x2, mpidr_el1
    msr     vmpidr_el2, x2
    mov     x2, #0x33ff
    msr     cptr_el2, x2
    msr     hstr_el2, xzr
    ldr     x2, =0x30d00800
    msr     sctlr_el1, x2
    mov     x2, #0x3c5
    msr     spsr_el2, x2
    msr     elr_el2, x20
    eret
9:  br      x20


    .globl secondary_start
secondary_start:
    mov     x19, x0
    adr     x20, 1f
    b       to_el1
1:  mov     x2, #(3 << 20)
    msr     cpacr_el1, x2
    isb
    ldr     x2, =secondary_stacks
    add     x2, x2, x19, lsl #18
    mov     sp, x2
    bl      mmu_enable
    ldr     x2, =vectors
    msr     vbar_el1, x2
    isb
    mov     x0, x19
    bl      secondary_main
2:  wfe
    b       2b

#define FRAME 800

.macro ENTRY kind
    .balign 0x80
    sub     sp, sp, #FRAME
    stp     x0, x1, [sp, #0]
    mov     x0, #\kind
    b       trap_common
.endm

    .section .bss
    .balign 4
    .globl hyp_present
hyp_present:
    .space  4

    .section .text
    .balign 0x800
    .globl vectors
vectors:
    ENTRY 0
    ENTRY 1
    ENTRY 2
    ENTRY 3
    ENTRY 0
    ENTRY 1
    ENTRY 2
    ENTRY 3
    ENTRY 4
    ENTRY 4
    ENTRY 4
    ENTRY 4
    ENTRY 4
    ENTRY 4
    ENTRY 4
    ENTRY 4

trap_common:
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x19, [sp, #144]
    stp     x20, x21, [sp, #160]
    stp     x22, x23, [sp, #176]
    stp     x24, x25, [sp, #192]
    stp     x26, x27, [sp, #208]
    stp     x28, x29, [sp, #224]
    mrs     x2, elr_el1
    stp     x30, x2, [sp, #240]
    mrs     x2, spsr_el1
    mrs     x3, fpsr
    stp     x2, x3, [sp, #256]
    mrs     x2, fpcr
    str     x2, [sp, #272]
    add     x2, sp, #288
    stp     q0, q1, [x2, #0]
    stp     q2, q3, [x2, #32]
    stp     q4, q5, [x2, #64]
    stp     q6, q7, [x2, #96]
    stp     q8, q9, [x2, #128]
    stp     q10, q11, [x2, #160]
    stp     q12, q13, [x2, #192]
    stp     q14, q15, [x2, #224]
    stp     q16, q17, [x2, #256]
    stp     q18, q19, [x2, #288]
    stp     q20, q21, [x2, #320]
    stp     q22, q23, [x2, #352]
    stp     q24, q25, [x2, #384]
    stp     q26, q27, [x2, #416]
    stp     q28, q29, [x2, #448]
    stp     q30, q31, [x2, #480]

    mov     x1, x0
    mov     x0, sp
    bl      trap

    add     x2, sp, #288
    ldp     q0, q1, [x2, #0]
    ldp     q2, q3, [x2, #32]
    ldp     q4, q5, [x2, #64]
    ldp     q6, q7, [x2, #96]
    ldp     q8, q9, [x2, #128]
    ldp     q10, q11, [x2, #160]
    ldp     q12, q13, [x2, #192]
    ldp     q14, q15, [x2, #224]
    ldp     q16, q17, [x2, #256]
    ldp     q18, q19, [x2, #288]
    ldp     q20, q21, [x2, #320]
    ldp     q22, q23, [x2, #352]
    ldp     q24, q25, [x2, #384]
    ldp     q26, q27, [x2, #416]
    ldp     q28, q29, [x2, #448]
    ldp     q30, q31, [x2, #480]
    ldr     x2, [sp, #272]
    msr     fpcr, x2
    ldp     x2, x3, [sp, #256]
    msr     spsr_el1, x2
    msr     fpsr, x3
    ldp     x30, x2, [sp, #240]
    msr     elr_el1, x2
    ldp     x28, x29, [sp, #224]
    ldp     x26, x27, [sp, #208]
    ldp     x24, x25, [sp, #192]
    ldp     x22, x23, [sp, #176]
    ldp     x20, x21, [sp, #160]
    ldp     x18, x19, [sp, #144]
    ldp     x16, x17, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp, #0]
    add     sp, sp, #FRAME
    eret

    .globl psci_smc
psci_smc:
    smc     #0
    ret
    .globl psci_hvc
psci_hvc:
    hvc     #0
    ret
