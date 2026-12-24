// Ways in and out of the kernel. Every path builds the same struct registers.
.intel_syntax noprefix
.section .text
.set NOFF, 120                 // int_no

// Spots that get filled in while starting, once we know what this CPU can do. guard.c has the other half.
.pushsection .rodata.fix, "a"
.align 8
.globl fix_a
fix_a:
.popsection
.macro FIX what, over=0
    .pushsection .rodata.fix, "a"
    .quad 771b
    .long \what, \over
    .popsection
.endm
.macro STAC
771: .byte 0x0F, 0x1F, 0x00
    FIX 1
.endm
.macro CLAC
771: .byte 0x0F, 0x1F, 0x00
    FIX 2
.endm
.macro WIPE                    // what's left in the CPU's buffers is nobody's business
771: verw word ptr [rip + kds]
    FIX 3
.endm
kds: .word 0x18

// Every jump through a pointer in C comes by here. What the CPU guesses goes round in circles, what really happens is the jump.
.globl __x86_indirect_thunk_r11
.align 32
__x86_indirect_thunk_r11:
    call 2f
1:  pause
    lfence
    jmp 1b
    .align 16
2:  mov [rsp], r11
    ret
.macro PUSHALL
    push rdi; push rsi; push rbp; push rdx; push rcx; push rbx; push rax
    push r8; push r9; push r10; push r11; push r12; push r13; push r14; push r15
    cld
.endm
.macro POPALL
    pop r15; pop r14; pop r13; pop r12; pop r11; pop r10; pop r9; pop r8
    pop rax; pop rbx; pop rcx; pop rdx; pop rbp; pop rsi; pop rdi
.endm

.globl syscall_entry
syscall_entry:
    swapgs
    mov gs:[8], rsp
    mov rsp, gs:[16]
    push 0x2B
    push qword ptr gs:[8]
    push r11
    push 0x33
    push rcx
    push rax                   // err_code slot keeps the number
    push 0x100                 // int_no: a syscall
    PUSHALL
    mov rdi, rsp
    xor ebp, ebp
    call syscall_c             // eax = 1 when sysret is safe
    test eax, eax
    jz user_iret
    WIPE
    POPALL
    add rsp, 16
    pop rcx
    add rsp, 8
    pop r11
    pop rsp
    swapgs
    sysretq

.globl user_iret
user_iret:                     // rsp = struct registers, going to ring 3
    WIPE
    POPALL
    add rsp, 16
    swapgs
.globl iret_user
iret_user:
    iretq

.globl fork_ret
fork_ret:
    mov rdi, rsp
    call fork_tail
    jmp user_iret
.globl kthread_ret
kthread_ret:
    call kthread_tail
    ud2

isr_common:
    PUSHALL
    CLAC
    test byte ptr [rsp + 144], 3
    jz 1f
    swapgs
    lfence                     // no guessing past here with the wrong gs
    mov rdi, rsp
    xor ebp, ebp
    call trap_user
    jmp user_iret
1:  lfence
    mov rdi, rsp
    call trap_kernel
    POPALL
    add rsp, 16
    iretq

.macro STUB n
    .align 16
    .if (\n == 8) || (\n >= 10 && \n <= 14) || (\n == 17) || (\n == 21) || (\n == 29) || (\n == 30)
    .else
    push 0
    .endif
    push \n
    jmp isr_common
.endm
.globl isr_stubs
.align 16
isr_stubs:
.set i, 0
.altmacro
.rept 256
    STUB %i
    .set i, i + 1
.endr
.noaltmacro

// NMI and double fault run on their own stack and only ever report.
.globl switch_stacks           // (u64 *save, u64 next)
switch_stacks:
    push rbp; push rbx; push r12; push r13; push r14; push r15
    mov [rdi], rsp
    mov rsp, rsi
    // Where the last task was going to return to is no hint for this one
771: .byte 0x66, 0x90
    FIX 4, "(773f - 771b)"
    mov ecx, 16
772: call 774f
775: pause
    lfence
    jmp 775b
774: call 776f
777: pause
    lfence
    jmp 777b
776: add rsp, 16
    dec ecx
    jnz 772b
773:
    pop r15; pop r14; pop r13; pop r12; pop rbx; pop rbp
    ret

// The last steps of a restart, run from a copy that's out of the way. rsi = a clean kernel, rcx = its size, rdx = what the loader told the first one.
.globl again_tramp, again_end
again_tramp:
    cld
    mov edi, 0x100000
    rep movsb
    mov rdi, rdx
    mov eax, 0x100000
    jmp rax
again_end:

// u64 efi_call(u64 fn, const u64 *arg, u64 cr3, u64 sp): five arguments the way Microsoft passes them, on the firmware's kind of map and stack
.globl efi_call
efi_call:
    push rbp; push rbx; push r12; push r13; push r14; push r15
    mov rbx, rsp
    mov r12, cr3
    mov rax, rdi
    mov r10, rsi
    mov r11, rcx
    mov cr3, rdx
    mov rsp, r11
    sub rsp, 64
    mov rcx, [r10]; mov rdx, [r10 + 8]; mov r8, [r10 + 16]; mov r9, [r10 + 24]; mov r11, [r10 + 32]
    mov [rsp + 32], r11
    call rax
    mov cr3, r12
    mov rsp, rbx
    pop r15; pop r14; pop r13; pop r12; pop rbx; pop rbp
    ret

// Returns what's left. A fault in here jumps to the matching *_bad label.
.globl raw_copy, uc_a, uc_abad, uc_b, uc_bbad
raw_copy:
    STAC
    mov rcx, rdx
    shr rcx, 3
    and edx, 7
uc_a:
    rep movsq
    mov ecx, edx
uc_b:
    rep movsb
    CLAC
    xor eax, eax
    ret
uc_abad:
    CLAC
    lea rax, [rcx * 8 + rdx]
    ret
uc_bbad:
    CLAC
    mov rax, rcx
    ret
.globl raw_zero, uz_a, uz_abad, uz_b, uz_bbad
raw_zero:
    STAC
    mov rcx, rsi
    mov rdx, rsi
    xor eax, eax
    shr rcx, 3
    and edx, 7
uz_a:
    rep stosq
    mov ecx, edx
uz_b:
    rep stosb
    CLAC
    xor eax, eax
    ret
uz_abad:
    CLAC
    lea rax, [rcx * 8 + rdx]
    ret
uz_bbad:
    CLAC
    mov rax, rcx
    ret
// u32 raw_xchg(u32 *u, u32 op, u32 arg, u32 *old): 0 fine, 1 bad address
.globl raw_atomic, ua_a, ua_bad
raw_atomic:
    STAC
    mov r8, rcx
    mov eax, 0
ua_a:
    mov eax, [rdi]
1:  mov ecx, eax
    cmp esi, 1; je 2f
    cmp esi, 2; je 3f
    cmp esi, 3; je 4f
    cmp esi, 4; je 5f
    mov ecx, edx; jmp 6f
2:  add ecx, edx; jmp 6f
3:  or ecx, edx; jmp 6f
4:  and ecx, edx; jmp 6f
5:  xor ecx, edx
6:  lock cmpxchg [rdi], ecx
    jne 1b
    CLAC
    mov [r8], eax
    xor eax, eax
    ret
ua_bad:
    CLAC
    mov eax, 1
    ret
// u32 raw_cmpxchg(u32 *u, u32 old, u32 new, u32 *seen)
.globl raw_cmpxchg, ub_a
raw_cmpxchg:
    STAC
    mov r8, rcx
    mov eax, esi
ub_a:
    lock cmpxchg [rdi], edx
    CLAC
    mov [r8], eax
    xor eax, eax
    ret
// u32 raw_rdmsr(u32 msr, u64 *v): 0 fine, 1 no such thing
.globl raw_rdmsr
raw_rdmsr:
    mov ecx, edi
    rdmsr
    mov [rsi], eax
    mov [rsi + 4], edx
    xor eax, eax
    ret
// u32 raw_wrmsr(u32 msr, u64 v): the same in the other direction
.globl raw_wrmsr
raw_wrmsr:
    mov ecx, edi
    mov eax, esi
    mov rdx, rsi
    shr rdx, 32
    wrmsr
    xor eax, eax
    ret
.globl uend
uend:

// The other processors start here, in real mode, copied to 0x8000.
.section .rodata
.globl ap_tramp, ap_tramp_end
ap_tramp:
.code16
    cli
    xor ax, ax
    mov ds, ax
    .byte 0x0F, 0x01, 0x16           // lgdt [abs16]
    .word 0x8000 + ap_gdtr - ap_tramp
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    .byte 0x66, 0xEA
    .long 0x8000 + ap32 - ap_tramp
    .word 8
.code32
ap32:
    mov ax, 16
    mov ds, ax
    mov ss, ax
    mov eax, cr4
    or eax, 0x620
    mov cr4, eax
    mov eax, [0x8F00]
    mov cr3, eax
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x900
    wrmsr
    mov eax, cr0
    and eax, 0xFFFFFFFB
    or eax, 0x80010002
    mov cr0, eax
    .byte 0xEA
    .long 0x8000 + ap64 - ap_tramp
    .word 24
.code64
ap64:
    mov rsp, [0x8F08]
    mov rdi, [0x8F18]
    mov rax, [0x8F10]
    xor ebp, ebp
    call rax
.align 8
ap_gdt: .quad 0, 0x00CF9A000000FFFF, 0x00CF92000000FFFF, 0x00AF9A000000FFFF
ap_gdtr: .word 31
    .long 0x8000 + ap_gdt - ap_tramp
ap_tramp_end:

.globl vdso_a, vdso_b
.align 4096
vdso_a:
.incbin "vdso.so"
vdso_b:
.section .text
.globl enter_user
enter_user:
    mov rsp, rdi
    call fork_tail
    jmp user_iret
.pushsection .rodata.fix, "a"
.globl fix_b
fix_b:
.popsection
