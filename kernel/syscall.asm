; SYSCALL entry (IA32_LSTAR). We arrive with RCX = user RIP, R11 = user RFLAGS
; and RSP still on the user stack. Switch stacks, call into C, sysret.
[BITS 64]

extern syscall_dispatch
extern syscall_kstack_top
extern syscall_user_rsp
global syscall_entry

section .text
syscall_entry:
    mov     [rel syscall_user_rsp], rsp     ; scratch across the switch (IF=0 here)
    mov     rsp, [rel syscall_kstack_top]   ; per-process kernel stack
    push    qword [rel syscall_user_rsp]    ; user RSP, now per-invocation
    push    rax                             ; padding: keeps the pushes even, so
                                            ; RSP stays 16-aligned for the C ABI
    push    rcx                             ; save user RIP
    push    r11                             ; save user RFLAGS
    push    rdi                             ; save user arg/temp registers that
    push    rsi                             ; the C dispatcher may clobber
    push    rdx
    push    r10
    push    r8
    push    r9

    sti                                     ; see the note above: a blocking
                                            ; syscall needs the timer to run

    ; (num=rax, a1=rdi, a2=rsi, a3=rdx, a4=r10, a5=r8)
    ;   -> C ABI dispatch(num, a1, a2, a3, a4, a5) in (rdi,rsi,rdx,rcx,r8,r9)
    mov     r9,  r8                         ; a5
    mov     r8,  r10                        ; a4
    mov     rcx, rdx                        ; a3
    mov     rdx, rsi                        ; a2
    mov     rsi, rdi                        ; a1
    mov     rdi, rax                        ; num
    call    syscall_dispatch                ; result in rax

    cli                                     ; back to the atomic SYSRET sequence
    pop     r9                              ; restore user registers
    pop     r8
    pop     r10
    pop     rdx
    pop     rsi
    pop     rdi
    pop     r11                             ; restore user RFLAGS
    pop     rcx                             ; restore user RIP
    add     rsp, 8                          ; drop the alignment padding
    pop     rsp                             ; restore user RSP from this stack
    o64 sysret                              ; 64-bit SYSRET -> ring 3
