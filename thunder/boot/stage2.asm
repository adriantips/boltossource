; ThunderOS's BIOS second stage. boltkernel's, plus: asks the monitor its size, boots from CDs, carries a command line, keeps quiet.
[BITS 16]
[ORG 0x8000]

%ifndef KERNEL_SECTORS
%define KERNEL_SECTORS 32768
%endif

HDR_REL           equ 32          ; header and kernel, counted from wherever stage 2 itself lives
BASE_LBA          equ 0x7DB0      ; stage 1 is still in memory and knows where that is
CD_SHIFT          equ 0x7DAF      ; 2 on a CD, whose sectors are four of ours
EXT               equ 0x2400
HDR_BUF           equ 0x2600
KERNEL_PHYS       equ 0x100000
BOUNCE_SEG        equ 0x7000
BOUNCE_LIN        equ 0x70000
SECTORS_PER_CHUNK equ 64
BOOTINFO          equ 0x0500
E820_BUF          equ 0x0600

PML4_ADDR         equ 0x10000
PDPT_ADDR         equ 0x11000
PD0_ADDR          equ 0x12000
PDPT_K_ADDR       equ 0x16000
PDPT_D_ADDR       equ 0x17000

VBE_SEG           equ 0x7000
VBE_INFO_OFF      equ 0x0000
MODE_INFO_OFF     equ 0x0200

POISON            equ 0x5A5AA5A5
MAX_READ_TRIES    equ 4

stage2_start:
    cli
    xor     ax, ax
    mov     ds, ax
    mov     es, ax
    mov     ss, ax
    mov     sp, 0x7000
    sti
    mov     [boot_drive], dl

    call    ser_init
    mov     si, msg_stage2
    call    s2_print

    call    enable_a20
    jnc     .a20_done
    mov     byte [s2_quiet], 0
    mov     si, msg_a20fail
    call    s2_print
    cli
    hlt
    jmp     $
.a20_done:

    call    read_bhdr
    call    boot_menu
    call    grab_font
    call    do_vbe
    call    do_e820
    call    enter_unreal
    call    load_kernel

    call    recheck_a20

    mov     si, msg_loaded
    call    s2_print

    call    verify_kernel
    jnc     .kernel_ok
    mov     si, msg_retry
    call    s2_print
    mov     word [force_chunk], 1
    call    load_kernel
    call    recheck_a20
    call    verify_kernel
    jc      kernel_bad
.kernel_ok:

    call    build_paging

    mov     si, msg_paged
    call    s2_print

    mov     dword [BOOTINFO + 28], E820_BUF
    mov     eax, [boot_flags]
    mov     [BOOTINFO + 32], eax
    or      dword [BOOTINFO + 32], 1 << 31
    mov     dword [BOOTINFO + 36], EXT

    cli
    lgdt    [gdt64.ptr]
    mov     eax, cr4
    or      eax, 1 << 5
    mov     cr4, eax
    mov     eax, PML4_ADDR
    mov     cr3, eax
    mov     ecx, 0xC0000080
    rdmsr
    or      eax, 1 << 8
    wrmsr
    mov     eax, cr0
    or      eax, (1 << 31) | 1
    mov     cr0, eax
    jmp     0x08:long_mode_entry

rm_print:
.l: lodsb
    test    al, al
    jz      .d
    mov     ah, 0x0E
    mov     bx, 7
    int     0x10
    jmp     .l
.d: ret

s2_print:
    call    ser_print
    cmp     byte [s2_quiet], 0
    jne     .quiet
    cmp     byte [fb_ready], 0
    jne     fb_print
    jmp     rm_print
.quiet:
    ret

ser_init:
    push    ax
    push    dx
    mov     dx, 0x3F9
    xor     al, al
    out     dx, al
    mov     dx, 0x3FB
    mov     al, 0x80
    out     dx, al
    mov     dx, 0x3F8
    mov     al, 1
    out     dx, al
    mov     dx, 0x3F9
    xor     al, al
    out     dx, al
    mov     dx, 0x3FB
    mov     al, 0x03
    out     dx, al
    mov     dx, 0x3FA
    mov     al, 0xC7
    out     dx, al
    mov     dx, 0x3FC
    mov     al, 0x0B
    out     dx, al

    mov     dx, 0x3FF
    mov     al, 0xA5
    out     dx, al
    in      al, dx
    cmp     al, 0xA5
    sete    al
    mov     [ser_ok], al
    pop     dx
    pop     ax
    ret

ser_putc:
    cmp     byte [ser_ok], 0
    je      .gone
    push    ax
    push    cx
    push    dx
    mov     ah, al
    xor     cx, cx
.wait:
    mov     dx, 0x3FD
    in      al, dx
    test    al, 0x20
    jnz     .send
    dec     cx
    jnz     .wait
    jmp     .out
.send:
    mov     dx, 0x3F8
    mov     al, ah
    out     dx, al
.out:
    pop     dx
    pop     cx
    pop     ax
.gone:
    ret

ser_print:
    cmp     byte [ser_ok], 0
    je      .gone
    push    si
    push    ax
.l: lodsb
    test    al, al
    jz      .d
    call    ser_putc
    jmp     .l
.d: pop     ax
    pop     si
.gone:
    ret

grab_font:
    push    es
    push    bp
    xor     ax, ax
    mov     es, ax
    xor     bp, bp
    mov     ax, 0x1130
    mov     bh, 0x03
    int     0x10
    xor     eax, eax
    mov     ax, es
    shl     eax, 4
    movzx   ebx, bp
    add     eax, ebx
    mov     [font_lin], eax
    pop     bp
    pop     es
    ret

fb_print:
    pushad
    call    enter_unreal
.n: lodsb
    test    al, al
    jz      .d
    call    fb_putc
    jmp     .n
.d: popad
    ret

fb_putc:
    pushad
    cmp     al, 10
    je      .nl
    cmp     al, 13
    je      .cr
    cmp     al, 32
    jb      .out

    movzx   ebx, al
    shl     ebx, 3
    add     ebx, [font_lin]

    mov     eax, [fb_pitch]
    movzx   ecx, word [fb_cy]
    shl     ecx, 3
    mul     ecx
    mov     edi, eax
    movzx   eax, word [fb_cx]
    shl     eax, 5
    add     edi, eax
    add     edi, [fb_base]

    mov     dx, 8
.row:
    mov     al, [fs:ebx]
    mov     ah, al
    push    edi
    mov     cx, 8
.col:
    test    ah, 0x80
    jz      .off
    mov     dword [fs:edi], 0x00FFFFFF
    jmp     .adv
.off:
    mov     dword [fs:edi], 0x0015171C
.adv:
    add     edi, 4
    shl     ah, 1
    dec     cx
    jnz     .col
    pop     edi
    add     edi, [fb_pitch]
    inc     ebx
    dec     dx
    jnz     .row

    inc     word [fb_cx]
    mov     ax, [fb_cols]
    cmp     ax, [fb_cx]
    ja      .out
.nl:
    mov     word [fb_cx], 0
    inc     word [fb_cy]
    mov     ax, [fb_rows]
    cmp     ax, [fb_cy]
    ja      .out
    mov     word [fb_cy], 0
    jmp     .out
.cr:
    mov     word [fb_cx], 0
.out:
    popad
    ret

fb_clear:
    pushad
    call    enter_unreal
    movzx   ecx, word [fb_rows]
    shl     ecx, 3
    mov     esi, [fb_base]
.line:
    mov     edi, esi
    movzx   ebx, word [fb_cols]
    shl     ebx, 3
.px:
    mov     dword [fs:edi], 0x0015171C
    add     edi, 4
    dec     ebx
    jnz     .px
    add     esi, [fb_pitch]
    dec     ecx
    jnz     .line
    popad
    ret

print_hex32:
    pushad
    mov     di, hexbuf
    mov     cx, 8
.d: rol     eax, 4
    mov     bl, al
    and     bl, 0x0F
    add     bl, '0'
    cmp     bl, '9'
    jbe     .p
    add     bl, 7
.p: mov     [di], bl
    inc     di
    dec     cx
    jnz     .d
    mov     byte [di], 0
    mov     si, hexbuf
    call    s2_print
    popad
    ret

enable_a20:
    call    test_a20
    jnc     .done

    mov     ax, 0x2401
    int     0x15
    call    test_a20
    jnc     .done

    in      al, 0x92
    or      al, 2
    and     al, 0xFE
    out     0x92, al
    call    test_a20
    jnc     .done

    call    a20_kbc
    call    test_a20
.done:
    ret

test_a20:
    push    ds
    push    es
    push    di
    push    si
    push    ax
    push    bx
    cli

    xor     ax, ax
    mov     es, ax
    mov     di, 0x0500
    mov     ax, 0xFFFF
    mov     ds, ax
    mov     si, 0x0510

    mov     al, [es:di]
    mov     bl, [ds:si]
    push    ax
    push    bx

    mov     byte [es:di], 0x00
    mov     byte [ds:si], 0xFF
    cmp     byte [es:di], 0xFF

    pop     bx
    mov     [ds:si], bl
    pop     ax
    mov     [es:di], al

    jne     .enabled
    stc
    jmp     .out
.enabled:
    clc
.out:
    sti
    pop     bx
    pop     ax
    pop     si
    pop     di
    pop     es
    pop     ds
    ret

a20_kbc:
    cli
    call    .wait_in
    mov     al, 0xAD
    out     0x64, al

    call    .wait_in
    mov     al, 0xD0
    out     0x64, al

    call    .wait_out
    in      al, 0x60
    push    ax

    call    .wait_in
    mov     al, 0xD1
    out     0x64, al

    call    .wait_in
    pop     ax
    or      al, 2
    out     0x60, al

    call    .wait_in
    mov     al, 0xAE
    out     0x64, al

    call    .wait_in
    sti
    ret
.wait_in:
    in      al, 0x64
    test    al, 2
    jnz     .wait_in
    ret
.wait_out:
    in      al, 0x64
    test    al, 1
    jz      .wait_out
    ret

; A second to press something. If you do, a few ways to start; each one just adds words to the command line.
boot_menu:
    mov     si, msg_any
    call    rm_print
    xor     ax, ax
    mov     es, ax
    mov     eax, [es:0x046C]
    mov     [menu_t0], eax
.poll:
    mov     ah, 1
    int     0x16
    jnz     .open
    mov     eax, [es:0x046C]
    sub     eax, [menu_t0]
    cmp     eax, 20
    jb      .poll
    ret
.open:
    xor     ax, ax
    int     0x16
    mov     si, msg_menu
    call    rm_print
.ask:
    xor     ax, ax
    int     0x16
    mov     si, add_ram
    cmp     al, '2'
    je      .add
    mov     si, add_text
    cmp     al, '3'
    je      .add
    mov     si, add_loud
    cmp     al, '4'
    je      .add
    mov     si, add_nowl
    cmp     al, '5'
    je      .add
    mov     si, add_resc
    cmp     al, '6'
    je      .add
    mov     si, add_gues
    cmp     al, '7'
    je      .add
    cmp     al, '1'
    je      .go
    cmp     al, 13
    jne     .ask
.go:
    ret
.add:
    mov     di, EXT + 16
.end:
    cmp     byte [di], 0
    je      .copy
    inc     di
    jmp     .end
.copy:
    lodsb
    mov     [di], al
    inc     di
    test    al, al
    jnz     .copy
    ret

read_bhdr:
    mov     dword [kern_lba],     HDR_REL + 4
    mov     dword [kern_sectors], KERNEL_SECTORS
    mov     dword [EXT], 0x54484E44
    mov     dword [EXT + 4], 0
    mov     dword [EXT + 8], 0
    mov     dword [EXT + 12], 0
    mov     byte  [EXT + 16], 0

    mov     word [dap_count], 1
    mov     word [dap_off],   HDR_BUF
    mov     word [dap_seg],   0
    mov     eax, [BASE_LBA]
    add     [kern_lba], eax
    add     eax, HDR_REL
    mov     [dap_lba], eax
    mov     dword [dap_lba + 4], 0
    call    bios_read
    jc      .done

    xor     ax, ax
    mov     es, ax
    mov     di, HDR_BUF
    cmp     dword [es:di],     'BOLT'
    jne     .done
    cmp     dword [es:di + 4], 'BHDR'
    jne     .done
    mov     eax, [es:di + 8]
    test    eax, eax
    jz      .done
    cmp     eax, 2
    ja      .done
    mov     [hdr_ver], eax
    mov     eax, [es:di + 12]
    test    eax, eax
    jz      .done
    add     eax, [BASE_LBA]
    mov     [kern_lba], eax
    mov     si, HDR_BUF + 64         ; the command line rides along in the header
    mov     bx, EXT + 16
    mov     cx, 440
.cmd:
    mov     dl, [si]
    mov     [bx], dl
    inc     si
    inc     bx
    loop    .cmd
    mov     eax, [es:di + 16]
    test    eax, eax
    jz      .done
    mov     [kern_sectors], eax
    cmp     dword [hdr_ver], 2
    jb      .nosum
    mov     eax, [es:di + 28]
    mov     [kern_sum], eax
    mov     byte [have_sum], 1
.nosum:
    mov     si, msg_hdr
    call    s2_print
.done:
    ret

do_vbe:
    mov     dword [BOOTINFO + 0],  0
    mov     dword [BOOTINFO + 4],  0
    mov     dword [BOOTINFO + 8],  0
    mov     dword [BOOTINFO + 12], 0
    mov     dword [BOOTINFO + 16], 0
    mov     dword [BOOTINFO + 20], 0
    mov     word  [pref_mode], 0xFFFF

    mov     ax, VBE_SEG
    mov     es, ax
    mov     di, VBE_INFO_OFF
    mov     dword [es:di], 0x32454256
    mov     ax, 0x4F00
    int     0x10
    cmp     ax, 0x004F
    jne     .no_vesa

    mov     ax, [es:VBE_INFO_OFF + 0x10]
    mov     [mode_seg], ax
    mov     ax, [es:VBE_INFO_OFF + 0x0E]
    mov     [mode_off], ax

    mov     word [want_w], 1920
    mov     word [want_h], 1080
    mov     dword [best_area], 0
    mov     ax, VBE_SEG
    mov     es, ax
    mov     di, 0x400
    mov     dword [es:di], 0
    mov     ax, 0x4F15
    mov     bl, 1
    xor     cx, cx
    xor     dx, dx
    int     0x10
    cmp     ax, 0x004F
    jne     .next
    mov     ax, VBE_SEG
    mov     es, ax
    cmp     dword [es:0x400], 0xFFFFFF00
    jne     .next
    cmp     word [es:0x400 + 54], 0          ; first timing is the preferred one
    je      .next
    movzx   ax, byte [es:0x400 + 58]
    and     ax, 0xF0
    shl     ax, 4
    or      al, [es:0x400 + 56]
    movzx   bx, byte [es:0x400 + 61]
    and     bx, 0xF0
    shl     bx, 4
    or      bl, [es:0x400 + 59]
    cmp     ax, 640
    jb      .next
    cmp     bx, 480
    jb      .next
    mov     [want_w], ax
    mov     [want_h], bx

.next:
    mov     fs, [mode_seg]
    mov     si, [mode_off]
    mov     cx, [fs:si]
    cmp     cx, 0xFFFF
    je      .choose
    add     word [mode_off], 2

    mov     ax, VBE_SEG
    mov     es, ax
    mov     di, MODE_INFO_OFF
    mov     ax, 0x4F01
    int     0x10
    cmp     ax, 0x004F
    jne     .next

    mov     ax, [es:MODE_INFO_OFF + 0x00]
    and     ax, 0x90
    cmp     ax, 0x90
    jne     .next
    mov     al, [es:MODE_INFO_OFF + 0x19]
    cmp     al, 32
    jne     .next

    ; exact match wins, otherwise the biggest one that fits the monitor
    movzx   eax, word [es:MODE_INFO_OFF + 0x12]
    movzx   ebx, word [es:MODE_INFO_OFF + 0x14]
    cmp     ax, [want_w]
    ja      .next
    cmp     bx, [want_h]
    ja      .next
    jne     .area
    cmp     ax, [want_w]
    jne     .area
    mov     [pref_mode], cx
    jmp     .choose
.area:
    imul    eax, ebx
    cmp     eax, [best_area]
    jbe     .next
    mov     [best_area], eax
    mov     [pref_mode], cx
    jmp     .next

.choose:
    mov     cx, [pref_mode]
    cmp     cx, 0xFFFF
    je      .no_mode

    mov     ax, VBE_SEG
    mov     es, ax
    mov     di, MODE_INFO_OFF
    mov     ax, 0x4F01
    int     0x10
    cmp     ax, 0x004F
    jne     .no_info

    mov     si, msg_vbe_set
    call    s2_print

    mov     bx, [pref_mode]
    or      bx, 0x4000
    mov     ax, 0x4F02
    int     0x10
    cmp     ax, 0x004F
    jne     .no_set

    mov     ax, VBE_SEG
    mov     es, ax
    mov     eax, [es:MODE_INFO_OFF + 0x28]
    mov     [BOOTINFO + 0], eax
    movzx   eax, word [es:MODE_INFO_OFF + 0x12]
    mov     [BOOTINFO + 8], eax
    movzx   eax, word [es:MODE_INFO_OFF + 0x14]
    mov     [BOOTINFO + 12], eax
    movzx   eax, word [es:MODE_INFO_OFF + 0x10]
    mov     [BOOTINFO + 16], eax
    movzx   eax, byte [es:MODE_INFO_OFF + 0x19]
    mov     [BOOTINFO + 20], eax

    mov     eax, [BOOTINFO + 0]
    cmp     eax, 0x100000
    jb      .done
    cmp     dword [font_lin], 0
    je      .done
    mov     [fb_base], eax
    mov     eax, [BOOTINFO + 16]
    mov     [fb_pitch], eax
    mov     eax, [BOOTINFO + 8]
    shr     eax, 3
    mov     [fb_cols], ax
    mov     eax, [BOOTINFO + 12]
    shr     eax, 3
    mov     [fb_rows], ax
    mov     word [fb_cx], 0
    mov     word [fb_cy], 0
    mov     byte [fb_ready], 1
    call    fb_clear
    jmp     .done

.no_vesa:
    mov     si, msg_vbe_none
    jmp     .say
.no_mode:
    mov     si, msg_vbe_nomode
    jmp     .say
.no_info:
    mov     si, msg_vbe_noinfo
    jmp     .say
.no_set:
    mov     si, msg_vbe_noset
.say:
    call    s2_print
.done:
    xor     ax, ax
    mov     es, ax
    ret

do_e820:
    xor     ax, ax
    mov     es, ax
    mov     di, E820_BUF
    xor     ebx, ebx
    xor     bp, bp
    mov     edx, 0x534D4150
    mov     eax, 0xE820
    mov     dword [es:di + 20], 1
    mov     ecx, 24
    int     0x15
    jc      .done
    cmp     eax, 0x534D4150
    jne     .done
    jmp     .check
.nexte:
    mov     eax, 0xE820
    mov     dword [es:di + 20], 1
    mov     ecx, 24
    int     0x15
    jc      .done
.check:
    jcxz    .skip
    inc     bp
    add     di, 24
.skip:
    test    ebx, ebx
    jz      .done
    jmp     .nexte
.done:
    movzx   eax, bp
    mov     [BOOTINFO + 24], eax
    ret

enter_unreal:
    cli
    push    eax
    lgdt    [gdt64.ptr]
    mov     eax, cr0
    or      al, 1
    mov     cr0, eax
    jmp     .pflush
.pflush:
    mov     bx, 0x10
    mov     fs, bx
    mov     gs, bx
    mov     eax, cr0
    and     al, 0xFE
    mov     cr0, eax
    jmp     .rflush
.rflush:
    pop     eax
    sti
    ret

load_kernel:
    mov     eax, [kern_lba]
    mov     [cur_lba], eax
    mov     dword [dest_off],  KERNEL_PHYS
    mov     eax, [kern_sectors]
    mov     [remaining], eax
    mov     word [chunk], SECTORS_PER_CHUNK
    cmp     word [force_chunk], 0
    je      .sized
    mov     ax, [force_chunk]
    mov     [chunk], ax
.sized:
    mov     dword [dots], 0
.loop:
    mov     eax, [remaining]
    test    eax, eax
    jz      .done
    movzx   ecx, word [chunk]
    cmp     eax, ecx
    jae     .have
    mov     ecx, eax
.have:
    mov     [dap_count], cx
    call    read_chunk
    jc      .shrink

    call    enter_unreal
    mov     esi, BOUNCE_LIN
    mov     edi, [dest_off]
    movzx   ecx, word [dap_count]
    shl     ecx, 7
.copy:
    mov     eax, [gs:esi]
    mov     [fs:edi], eax
    add     esi, 4
    add     edi, 4
    dec     ecx
    jnz     .copy
    movzx   eax, word [dap_count]
    add     [cur_lba], eax
    movzx   eax, word [dap_count]
    shl     eax, 9
    add     [dest_off], eax
    movzx   eax, word [dap_count]
    sub     [remaining], eax
    call    progress
    jmp     .loop
.shrink:
    shr     word [chunk], 1
    jnz     .loop
    jmp     .err
.done:
    cmp     byte [dotted], 0
    je      .quiet
    mov     byte [dotted], 0
    mov     si, msg_crlf
    call    s2_print
.quiet:
    ret
.err:
    mov     byte [s2_quiet], 0
    mov     si, msg_readfail
    call    s2_print
    mov     eax, [cur_lba]
    call    print_hex32
    mov     si, msg_readtail
    call    s2_print
    cli
    hlt
    jmp     .err

bios_read:
    cmp     byte [CD_SHIFT], 0
    je      .disk
    pushad
    push    dword [dap_lba]
    push    word  [dap_count]
    shr     dword [dap_lba], 2
    add     word  [dap_count], 3
    shr     word  [dap_count], 2
    mov     si, dap
    mov     ah, 0x42
    mov     dl, [boot_drive]
    int     0x13
    pop     word  [dap_count]
    pop     dword [dap_lba]
    popad
    ret                             ; carry survives the pops
.disk:
    mov     ax, [dap_count]
    mov     [bios_want], ax
    mov     si, dap
    mov     ah, 0x42
    mov     dl, [boot_drive]
    int     0x13
    jnc     .ret
    pushad
    push    es
    cmp     byte [chs_spt], 0
    jne     .geom
    mov     ah, 0x08
    mov     dl, [boot_drive]
    xor     di, di
    mov     es, di
    int     0x13
    jc      .fail
    and     cl, 0x3F
    jz      .fail
    mov     [chs_spt], cl
    movzx   ax, dh
    inc     ax
    mov     [chs_heads], ax
.geom:
    mov     eax, [dap_lba]
    xor     edx, edx
    movzx   ecx, byte [chs_spt]
    div     ecx
    mov     bx, dx
    mov     si, cx
    sub     si, bx
    cmp     si, [bios_want]
    jbe     .count
    mov     si, [bios_want]
.count:
    mov     [dap_count], si
    inc     bx
    xor     edx, edx
    movzx   ecx, word [chs_heads]
    div     ecx
    cmp     eax, 1023
    ja      .fail
    mov     ch, al
    mov     cl, ah
    shl     cl, 6
    or      cl, bl
    mov     dh, dl
    mov     dl, [boot_drive]
    mov     ax, si
    mov     ah, 0x02
    les     bx, [dap_off]
    int     0x13
    jc      .fail
    pop     es
    popad
    clc
    ret
.fail:
    pop     es
    popad
    stc
.ret:
    ret

read_chunk:
    mov     cx, [dap_count]
    mov     [want], cx
    mov     byte [tries], MAX_READ_TRIES
.try:
    call    enter_unreal
    mov     edi, BOUNCE_LIN
    mov     dword [fs:edi], POISON
    movzx   eax, word [want]
    shl     eax, 9
    add     edi, eax
    sub     edi, 4
    mov     dword [fs:edi], POISON

    mov     cx, [want]
    mov     [dap_count], cx
    mov     word [dap_off], 0
    mov     word [dap_seg], BOUNCE_SEG
    mov     eax, [cur_lba]
    mov     [dap_lba], eax
    mov     dword [dap_lba + 4], 0
    call    bios_read
    jc      .retry
    mov     cx, [dap_count]
    test    cx, cx
    jz      .retry

    call    enter_unreal
    mov     edi, BOUNCE_LIN
    cmp     dword [fs:edi], POISON
    jne     .ok
    movzx   eax, word [dap_count]
    shl     eax, 9
    add     edi, eax
    sub     edi, 4
    cmp     dword [fs:edi], POISON
    jne     .ok
.retry:
    dec     byte [tries]
    jz      .fail
    xor     ax, ax
    mov     dl, [boot_drive]
    int     0x13
    jmp     .try
.ok:
    clc
    ret
.fail:
    stc
    ret

progress:
    push    eax
    movzx   eax, word [dap_count]
    add     [dots], eax
    cmp     dword [dots], 1024
    jb      .skip
    sub     dword [dots], 1024
    mov     byte [dotted], 1
    mov     si, msg_dot
    call    s2_print
.skip:
    pop     eax
    ret

verify_kernel:
    cmp     byte [have_sum], 0
    je      .ok
    call    enter_unreal
    mov     esi, KERNEL_PHYS
    mov     ecx, [kern_sectors]
    shl     ecx, 7
    xor     eax, eax
.sum:
    add     eax, [gs:esi]
    add     esi, 4
    dec     ecx
    jnz     .sum
    mov     [kern_got], eax
    cmp     eax, [kern_sum]
    jne     .bad
    mov     si, msg_sumok
    call    s2_print
.ok:
    clc
    ret
.bad:
    stc
    ret

kernel_bad:
    mov     byte [s2_quiet], 0
    mov     si, msg_sumbad
    call    s2_print
    mov     eax, [kern_got]
    call    print_hex32
    mov     si, msg_sumwant
    call    s2_print
    mov     eax, [kern_sum]
    call    print_hex32
    mov     si, msg_sumhelp
    call    s2_print
    cli
    hlt
    jmp     $

recheck_a20:
    call    test_a20
    jnc     .ok
    call    enable_a20
    jc      .dead
    mov     si, msg_a20back
    call    s2_print
    ret
.dead:
    mov     byte [s2_quiet], 0
    mov     si, msg_a20lost
    call    s2_print
    cli
    hlt
    jmp     $
.ok:
    ret

build_paging:
    mov     ax, 0x1000
    mov     es, ax
    xor     di, di
    xor     ax, ax
    mov     cx, 0x4000
    rep     stosw

    mov     dword [es:0x0000], PDPT_ADDR   | 3
    mov     dword [es:0x0800], PDPT_D_ADDR | 3
    mov     dword [es:0x0FF8], PDPT_K_ADDR | 3

    mov     dword [es:0x1000], (PD0_ADDR + 0x0000) | 3
    mov     dword [es:0x1008], (PD0_ADDR + 0x1000) | 3
    mov     dword [es:0x1010], (PD0_ADDR + 0x2000) | 3
    mov     dword [es:0x1018], (PD0_ADDR + 0x3000) | 3

    mov     dword [es:0x7000], (PD0_ADDR + 0x0000) | 3
    mov     dword [es:0x7008], (PD0_ADDR + 0x1000) | 3
    mov     dword [es:0x7010], (PD0_ADDR + 0x2000) | 3
    mov     dword [es:0x7018], (PD0_ADDR + 0x3000) | 3

    mov     dword [es:0x6FF0], (PD0_ADDR + 0x0000) | 3

    mov     di, 0x2000
    xor     eax, eax
    mov     cx, 2048
.fill:
    mov     ebx, eax
    or      ebx, 0x83
    mov     [es:di], ebx
    mov     dword [es:di + 4], 0
    add     eax, 0x200000
    add     di, 8
    dec     cx
    jnz     .fill
    xor     ax, ax
    mov     es, ax
    ret

[BITS 64]
long_mode_entry:
    mov     ax, 0x10
    mov     ds, ax
    mov     es, ax
    mov     fs, ax
    mov     gs, ax
    mov     ss, ax
    mov     rsp, 0x90000

    mov     rdi, BOOTINFO
    mov     rax, KERNEL_PHYS
    jmp     rax

[BITS 16]
boot_drive:   db 0
menu_t0:      dd 0
boot_flags:   dd 0
kern_lba:     dd 0
kern_sectors: dd 0
cur_lba:      dd 0
dest_off:     dd 0
remaining:    dd 0
mode_seg:     dw 0
mode_off:     dw 0
pref_mode:    dw 0xFFFF
%ifdef BOLT_TV
best_w:       dw 0
%endif
s2_quiet:     db 1
hdr_ver:      dd 0
kern_sum:     dd 0
have_sum:     db 0
chunk:        dw 0
force_chunk:  dw 0
kern_got:     dd 0
want:         dw 0
tries:        db 0
dots:         dd 0
dotted:       db 0
bios_want:    dw 0
chs_heads:    dw 0
chs_spt:      db 0

font_lin:     dd 0
fb_base:      dd 0
fb_pitch:     dd 0
fb_cols:      dw 0
fb_rows:      dw 0
fb_cx:        dw 0
fb_cy:        dw 0
fb_ready:     db 0
hexbuf:       times 12 db 0
ser_ok:       db 0

align 4
dap:
    db  0x10
    db  0
dap_count: dw 0
dap_off:   dw 0
dap_seg:   dw 0
dap_lba:   dq 0

align 16
gdt64:
    dq  0x0000000000000000
    dq  0x00AF9A000000FFFF
    dq  0x00CF92000000FFFF
.ptr:
    dw  .ptr - gdt64 - 1
    dd  gdt64

msg_stage2:  db "ThunderOS: stage 2 loaded.", 13, 10, 0
msg_a20fail: db "ThunderOS: A20 line would not enable, stopping here.", 13, 10, 0
msg_paged:   db "ThunderOS: page tables built.", 13, 10, 0
want_w: dw 0
want_h: dw 0
best_area: dd 0
msg_vbe_set:   db "  VBE: setting the mode now", 13, 10, 0
msg_vbe_none:  db "  VBE: no VESA BIOS here -- kernel will be serial-only", 13, 10, 0
msg_vbe_nomode:db "  VBE: no 32bpp LFB mode offered -- kernel will be serial-only", 13, 10, 0
msg_vbe_noinfo:db "  VBE: mode info refused -- kernel will be serial-only", 13, 10, 0
msg_vbe_noset: db "  VBE: mode set refused -- kernel will be serial-only", 13, 10, 0
msg_loaded:  db "ThunderOS: kernel at 1MiB, going long mode.", 13, 10, 0
msg_diskerr: db "ThunderOS disk error", 13, 10, 0
msg_hdr:     db "  boot header found", 13, 10, 0
msg_banner:  db "BoltOS stage 2", 13, 10, 0
msg_dot:     db ".", 0
msg_crlf:    db 13, 10, 0
msg_sumok:   db 13, 10, "  kernel verified: checksum matches", 13, 10, 0
msg_retry:   db 13, 10, "  checksum mismatch -- reloading one sector at a time", 13, 10, 0
msg_sumbad:  db 13, 10, "ThunderOS: the kernel did not survive the trip from disk.", 13, 10
             db "  loaded 0x", 0
msg_sumwant: db "  expected 0x", 0
msg_sumhelp: db 13, 10
             db "  Stopping here instead of jumping into it.", 13, 10
             db "  INT 13h reported every one of those reads as a success, so", 13, 10
             db "  this is firmware mis-serving the boot device rather than a", 13, 10
             db "  damaged image. Worth trying, in order: a different USB port", 13, 10
             db "  (a rear one, USB 2.0 if the board has any), then booting the", 13, 10
             db "  stick in UEFI mode instead of CSM.", 13, 10, 0
msg_readfail:db 13, 10, "ThunderOS: INT 13h will not read LBA 0x", 0
msg_readtail:db 13, 10
             db "  Retried with a controller reset and down to one sector at a", 13, 10
             db "  time, and the drive still refused. The image may be short --", 13, 10
             db "  check that the whole file was written to the stick.", 13, 10, 0
msg_a20back: db "  A20 had gone back off; re-enabled it", 13, 10, 0
msg_a20lost: db 13, 10, "ThunderOS: A20 went back off and will not re-enable.", 13, 10
             db "  Everything above 1 MiB is aliased; cannot boot.", 13, 10, 0

msg_any:     db 13, 10, "  ThunderOS", 13, 10, "  Press any key for options", 13, 10, 0
msg_menu:    db 13, 10
             db "   1  Start ThunderOS", 13, 10
             db "   2  Start from memory (live only: the stick can come out)", 13, 10
             db "   3  Text console, no desktop", 13, 10
             db "   4  Show what the kernel is doing", 13, 10
             db "   5  Safe mode, without Wi-Fi and power saving", 13, 10
             db "   6  Rescue, when something is wrong", 13, 10
             db "   7  As a guest, nothing is kept (USB edition)", 13, 10, 0
add_ram:     db " toram", 0
add_text:    db " nodesktop shell=tty0", 0
add_loud:    db " verbose", 0
add_nowl:    db " safe nowifi", 0
add_resc:    db " rescue", 0
add_gues:    db " guest", 0
