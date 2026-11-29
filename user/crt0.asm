; crt0: grab argc/argv off the entry stack, call main, exit with its return value.
[BITS 64]
global _start
extern main
extern exit

section .text
_start:
    xor     rbp, rbp
    mov     rdi, [rsp]          ; argc
    lea     rsi, [rsp + 8]      ; argv
    and     rsp, -16            ; 16-byte align before the call
    call    main
    mov     edi, eax            ; exit status
    call    exit
.hang:
    jmp     .hang               ; exit never returns
