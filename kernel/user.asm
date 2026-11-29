; A tiny ring-3 program, stored in the kernel image and copied to a user page to run.
[BITS 64]

section .rodata
global user_blob_start
global user_blob_end

user_blob_start:
.loop:
    mov     rax, 1                  ; SYS_WRITE
    lea     rdi, [rel .msg]         ; ptr (RIP-relative -> self-adjusts)
    mov     rsi, 2                  ; len
    syscall

    mov     rax, 2                  ; SYS_YIELD
    syscall

    mov     rcx, 0x4000000          ; throttle so serial isn't flooded
.delay:
    dec     rcx
    jnz     .delay

    jmp     .loop
.msg:
    db      "U", 10
user_blob_end:
