#!/bin/bash
# boltkernel: just the kernel. Same boot chain and core as BoltOS, none of
# the desktop, apps, network or drivers beyond a keyboard and a screen.
# Out: build/lean/boltkernel.img (boot it: qemu-system-x86_64 -drive format=raw,file=...)
set -e
cd "$(dirname "$0")/.."
ROOT="$PWD"
T="${BOLTOS_TOOLS:-$ROOT/build/.tools/env/bin}"
if [ -x "$T/clang" ]; then
    export PATH="$T:$PATH"
fi
NASM=nasm CLANG=clang LLD=ld.lld OBJCOPY=llvm-objcopy
PYTHON="${BOLTOS_PYTHON:-$(command -v python3)}"
O=build/lean
mkdir -p "$O"

[ -f include/buildid.h ] || printf '#pragma once\n#define BOLT_BUILD_ID "lean"\n#define BOLT_VERSION "%s"\n' "$(cat kernel/VERSION)" > include/buildid.h

CFLAGS=(--target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mcmodel=kernel
        -mno-red-zone -msse -msse2 -mno-mmx -mno-80387
        -fstack-protector-strong -mstack-protector-guard=global
        -Wall -Wextra -O2 -std=c11 -Iinclude -DBOLT_LEAN -c)
UCFLAGS=(--target=x86_64-elf -ffreestanding -fno-stack-protector -fno-pic -fno-pie
         -mno-red-zone -msse -msse2 -mno-mmx -mno-80387 -O2 -std=c11 -Iuser -Iinclude -c)

SRCS=(
    lean/main.c lean/shell.c lean/stubs.c
    kernel/serial.c kernel/console.c kernel/kprintf.c kernel/font8x8.c kernel/boltmark.c
    kernel/gdt.c kernel/idt.c kernel/interrupts.c kernel/pic.c kernel/pit.c kernel/timeout.c
    kernel/sched.c kernel/syscall.c kernel/proc.c kernel/elf.c kernel/vfs.c kernel/stackguard.c
    kernel/keymap.c kernel/kbdlayout.c kernel/klog.c
    mm/pmm.c mm/vmm.c mm/kheap.c
    fs/ramfs.c fs/ns.c
    drivers/keyboard.c drivers/framebuffer.c
    libc/string.c libc/string_ext.c libc/printf.c libc/stdlib.c libc/support.c libc/malloc.c
)

echo "[1/4] boot chain"
"$NASM" -f bin boot/stage1.asm -o $O/stage1.bin
"$NASM" -f bin boot/stage2.asm -o $O/stage2.bin
"$NASM" -f elf64 kernel/boot.asm    -o $O/kboot.o
"$NASM" -f elf64 kernel/isr.asm     -o $O/isr.o
"$NASM" -f elf64 kernel/syscall.asm -o $O/sc_entry.o

echo "[2/4] a ring-3 program to run (user/hello.c)"
"$NASM" -f elf64 user/crt0.asm -o $O/u_crt0.o
for u in user/ulibc.c user/stdlib_ext.c user/libm.c user/hello.c libc/string.c; do
    "$CLANG" "${UCFLAGS[@]}" "$u" -o "$O/u_$(basename "${u%.c}").o"
done
"$LLD" -m elf_x86_64 -T user/user.ld -no-pie -o $O/hello.elf $O/u_crt0.o $O/u_hello.o \
       $O/u_ulibc.o $O/u_stdlib_ext.o $O/u_libm.o $O/u_string.o
( cd $O && "$OBJCOPY" -I binary -O elf64-x86-64 hello.elf hello_blob.o )

echo "[3/4] kernel"
OBJS=($O/kboot.o $O/isr.o $O/sc_entry.o $O/hello_blob.o)
for c in "${SRCS[@]}"; do
    o="$O/$(basename "${c%.c}").o"
    "$CLANG" "${CFLAGS[@]}" "$c" -o "$o" &
    OBJS+=("$o")
done
wait
for o in "${OBJS[@]}"; do [ -f "$o" ] || { echo "ERROR: $o did not build"; exit 1; }; done
"$LLD" -m elf_x86_64 -T linker.ld --error-limit=0 --oformat binary -o $O/kernel.bin "${OBJS[@]}"

echo "[4/4] disk image"
KSIZE=$(wc -c < $O/kernel.bin | tr -d ' ')
KSECT=$(( (KSIZE + 511) / 512 ))
IMG=$O/boltkernel.img
dd if=/dev/zero        of=$IMG bs=512 count=$((34 + KSECT)) status=none
dd if=$O/stage1.bin    of=$IMG bs=512 seek=0  conv=notrunc status=none
dd if=$O/stage2.bin    of=$IMG bs=512 seek=1  conv=notrunc status=none
dd if=$O/kernel.bin    of=$IMG bs=512 seek=34 conv=notrunc status=none
"$PYTHON" mkboothdr.py "$IMG" 34 "$KSIZE"
echo "OK -> $IMG (kernel $KSIZE bytes)"
