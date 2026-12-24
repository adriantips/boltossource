; First stage, for disks (512 bytes at LBA 0) and, with -DCD, for CDs (2048 bytes, loaded by the BIOS itself).
; Where stage 2 lives is patched in at 0x1B0, counted in 512-byte sectors.
[BITS 16]
[ORG 0x7C00]
start:
    cli
    xor     ax, ax
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    mov     sp, 0x7C00
    sti
    cld
    jmp     0:.here                 ; some BIOSes start us at 07C0:0000
.here:
    mov     [drive], dl
    mov     eax, [base]
%ifdef CD
    shr     eax, 2
%endif
    mov     [dap.lba], eax
    mov     byte [tries], 4
.again:
    mov     si, dap
    mov     ah, 0x42
    mov     dl, [drive]
    int     0x13
    jnc     .go
    xor     ax, ax
    mov     dl, [drive]
    int     0x13
    dec     byte [tries]
    jnz     .again
    mov     si, oops
.say:
    lodsb
    test    al, al
    jz      $
    mov     ah, 0x0E
    mov     bx, 7
    int     0x10
    jmp     .say
.go:
    mov     dl, [drive]
    jmp     0:0x8000

oops:   db "ThunderOS: this disk can't be read.", 0
drive:  db 0
tries:  db 0
align 4
dap:    db 0x10, 0
%ifdef CD
        dw 8
%else
        dw 32
%endif
        dw 0x8000, 0
.lba:   dq 0

times 0x1AF - ($ - $$) db 0
%ifdef CD
        db 2
%else
        db 0
%endif
base:   dq 1
times 510 - ($ - $$) db 0
        dw 0xAA55
%ifdef CD
times 2048 - ($ - $$) db 0
%endif
