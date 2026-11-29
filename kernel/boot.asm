[BITS 64]

global _start
extern kmain
extern __bss_start
extern __bss_end

KERNEL_VBASE    equ 0xFFFFFFFF80000000
BOOTINFO_SZ     equ 40
BI_E820_COUNT   equ 24
BI_E820_ADDR    equ 28
E820_ENT        equ 24
E820_MAX        equ 256

section .text.boot
_start:
    cli
    mov     rax, .high
    jmp     rax
.high:
    lea     rsp, [rel stack_top]
    mov     rbx, rdi

    mov     rax, cr0
    and     ax, 0xFFFB
    or      ax, 0x0002
    mov     cr0, rax
    mov     rax, cr4
    or      rax, (1 << 9) | (1 << 10)
    mov     cr4, rax

    cld
    mov     r10d, [rbx + 0]
    test    r10d, r10d
    jz      .no_mark_entry
    mov     r8d, [rbx + 16]
    xor     r9d, r9d
.mark_entry:
    mov     eax, r9d
    imul    eax, r8d
    mov     rdi, r10
    add     rdi, rax
    add     rdi, 170 * 4
    mov     ecx, 160
    mov     eax, 0x0000FF00
    rep     stosd
    inc     r9d
    cmp     r9d, 32
    jb      .mark_entry
.no_mark_entry:

    lea     rdi, [rel bootinfo_copy]
    mov     rsi, rbx
    mov     ecx, BOOTINFO_SZ
    rep     movsb

    lea     rbx, [rel bootinfo_copy]
    mov     ecx, [rbx + BI_E820_COUNT]
    cmp     ecx, E820_MAX
    jbe     .e820_fits
    mov     ecx, E820_MAX
    mov     [rbx + BI_E820_COUNT], ecx
.e820_fits:
    imul    ecx, ecx, E820_ENT
    mov     esi, [rbx + BI_E820_ADDR]
    lea     rdi, [rel e820_copy]
    rep     movsb
    lea     rax, [rel e820_copy]
    mov     r8, KERNEL_VBASE
    sub     rax, r8
    mov     [rbx + BI_E820_ADDR], eax

    lea     rdi, [rel __bss_start]
    lea     rcx, [rel __bss_end]
    sub     rcx, rdi
    xor     eax, eax
    rep     stosb

    cld
    mov     r10d, [rbx + 0]
    test    r10d, r10d
    jz      .no_mark_kmain
    mov     r8d, [rbx + 16]
    xor     r9d, r9d
.mark_kmain:
    mov     eax, r9d
    imul    eax, r8d
    mov     rdi, r10
    add     rdi, rax
    add     rdi, 340 * 4
    mov     ecx, 160
    mov     eax, 0x000000FF
    rep     stosd
    inc     r9d
    cmp     r9d, 32
    jb      .mark_kmain
.no_mark_kmain:

    mov     rdi, rbx
    xor     rbp, rbp
    call    kmain

.hang:
    cli
    hlt
    jmp     .hang

section .data
align 16
bootinfo_copy:  times BOOTINFO_SZ            db 0
align 16
e820_copy:      times (E820_MAX * E820_ENT)  db 0

section .bss
align 16
stack_bottom:
    resb 524288
stack_top:
