[BITS 64]

section .rodata
global user_blob_start
global user_blob_end

user_blob_start:
.loop:
    mov     rax, 1
    lea     rdi, [rel .msg]
    mov     rsi, 2
    syscall

    mov     rax, 2
    syscall

    mov     rcx, 0x4000000
.delay:
    dec     rcx
    jnz     .delay

    jmp     .loop
.msg:
    db      "U", 10
user_blob_end:
