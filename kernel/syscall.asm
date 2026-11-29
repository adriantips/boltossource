[BITS 64]

extern syscall_dispatch
extern syscall_kstack_top
extern syscall_user_rsp
global syscall_entry

section .text
syscall_entry:
    mov     [rel syscall_user_rsp], rsp
    mov     rsp, [rel syscall_kstack_top]
    push    qword [rel syscall_user_rsp]
    push    rax
    push    rcx
    push    r11
    push    rdi
    push    rsi
    push    rdx
    push    r10
    push    r8
    push    r9

    sti

    mov     r9,  r8
    mov     r8,  r10
    mov     rcx, rdx
    mov     rdx, rsi
    mov     rsi, rdi
    mov     rdi, rax
    call    syscall_dispatch

    cli
    pop     r9
    pop     r8
    pop     r10
    pop     rdx
    pop     rsi
    pop     rdi
    pop     r11
    pop     rcx
    add     rsp, 8
    pop     rsp
    o64 sysret
