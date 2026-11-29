[BITS 16]
[ORG 0x7C00]

STAGE2_LBA      equ 1
STAGE2_SECTORS  equ 32
STAGE2_SEG      equ 0x0000
STAGE2_OFF      equ 0x8000

start:
    cli
    xor     ax, ax
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    mov     sp, 0x7C00
    sti

    mov     [boot_drive], dl

    mov     si, dap
    mov     ah, 0x42
    mov     dl, [boot_drive]
    int     0x13
    jnc     .loaded

    mov     ax, 0x0200 | STAGE2_SECTORS
    mov     bx, STAGE2_OFF
    mov     cx, 0x0002
    xor     dh, dh
    mov     dl, [boot_drive]
    int     0x13
    jc      disk_error

.loaded:
    mov     dl, [boot_drive]
    jmp     STAGE2_SEG:STAGE2_OFF

disk_error:
    mov     si, err_msg
.print:
    lodsb
    test    al, al
    jz      .hang
    mov     ah, 0x0E
    mov     bx, 0x0007
    int     0x10
    jmp     .print
.hang:
    cli
    hlt
    jmp     .hang

boot_drive: db 0

align 4
dap:
    db  0x10
    db  0
    dw  STAGE2_SECTORS
    dw  STAGE2_OFF
    dw  STAGE2_SEG
    dq  STAGE2_LBA

err_msg: db "BoltOS S1 disk error", 0

times 510 - ($ - $$) db 0
dw 0xAA55
