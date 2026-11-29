[BITS 64]
global _start
extern main
extern exit

section .text
_start:
    xor     rbp, rbp
    mov     rdi, [rsp]
    lea     rsi, [rsp + 8]
    and     rsp, -16
    call    main
    mov     edi, eax
    call    exit
.hang:
    jmp     .hang
