[BITS 16]
ORG 0x8000

%define PARAM 0x8F00

ap_start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax

    lgdt [gdt32_desc]

    mov eax, cr0
    or  eax, 1
    mov cr0, eax
    jmp 0x08:pm32

[BITS 32]
pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    mov eax, cr4
    or  eax, (1 << 5)
    mov cr4, eax

    mov eax, [PARAM + 0x00]
    mov cr3, eax

    mov ecx, 0xC0000080
    rdmsr
    or  eax, (1 << 8) | (1 << 11)
    wrmsr

    mov eax, cr0
    or  eax, (1 << 31) | (1 << 16)
    mov cr0, eax

    jmp 0x18:lm64

[BITS 64]
lm64:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    mov rsp, [PARAM + 0x08]
    mov rdi, [PARAM + 0x18]
    mov rax, [PARAM + 0x10]
    jmp rax

.hang:
    hlt
    jmp .hang

align 16
gdt32:
    dq 0x0000000000000000
    dq 0x00CF9A000000FFFF
    dq 0x00CF92000000FFFF
    dq 0x00AF9A000000FFFF
    dq 0x00AF92000000FFFF
gdt32_end:

gdt32_desc:
    dw gdt32_end - gdt32 - 1
    dq gdt32

times 0x0F00 - ($ - $$) db 0
