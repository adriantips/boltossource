; Every way into the kernel lands here: exceptions, IRQs and int 0x80.
; Save the registers, let C pick who runs next, restore theirs.
[BITS 64]
global isr_table, isr_return, gdt_load
extern isr_dispatch

%macro STUB 1
isr_%1:
%if %1 = 8 || (%1 >= 10 && %1 <= 14) || %1 = 17 || %1 = 21 || %1 = 29 || %1 = 30
%else
    push    0                   ; the CPU pushed no error code, fake one
%endif
    push    %1
    jmp     isr_common
%endmacro

section .text
%assign i 0
%rep 256
STUB i
%assign i i+1
%endrep

isr_common:
    push    rax
    push    rbx
    push    rcx
    push    rdx
    push    rsi
    push    rdi
    push    rbp
    push    r8
    push    r9
    push    r10
    push    r11
    push    r12
    push    r13
    push    r14
    push    r15
    mov     rdi, rsp
    cld
    call    isr_dispatch        ; hands back the stack of whoever runs next
    mov     rdi, rax
isr_return:
    mov     rsp, rdi
    pop     r15
    pop     r14
    pop     r13
    pop     r12
    pop     r11
    pop     r10
    pop     r9
    pop     r8
    pop     rbp
    pop     rdi
    pop     rsi
    pop     rdx
    pop     rcx
    pop     rbx
    pop     rax
    add     rsp, 16             ; vector and error code
    iretq

; gdt_load(gdtr): new GDT, fresh segments, then the TSS at 0x28
gdt_load:
    lgdt    [rdi]
    mov     ax, 0x10
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    xor     eax, eax
    mov     fs, ax
    mov     gs, ax
    push    0x08
    lea     rax, [rel .cs]
    push    rax
    retfq
.cs:
    mov     ax, 0x28
    ltr     ax
    ret

section .rodata
align 8
isr_table:
%assign i 0
%rep 256
    dq      isr_ %+ i
%assign i i+1
%endrep
