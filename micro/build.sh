#!/bin/bash
# boltmicro: the microkernel and its ring-3 tasks, on the BoltOS boot chain.
# Out: build/micro/boltmicro.img
set -e
cd "$(dirname "$0")/.."
T="${BOLTOS_TOOLS:-$PWD/build/.tools/env/bin}"
[ -x "$T/clang" ] && export PATH="$T:$PATH"
PYTHON="${BOLTOS_PYTHON:-$(command -v python3)}"
O=build/micro
mkdir -p "$O"

COMMON=(--target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mgeneral-regs-only
        -fno-stack-protector -fno-builtin -O2 -Wall -Wextra -std=c11 -c)
KFLAGS=("${COMMON[@]}" -mcmodel=kernel -mno-red-zone)

echo "[1/4] boot chain"
nasm -f bin boot/stage1.asm -o $O/stage1.bin
nasm -f bin boot/stage2.asm -o $O/stage2.bin
nasm -f elf64 kernel/boot.asm  -o $O/kboot.o
nasm -f elf64 micro/entry.asm  -o $O/entry.o

echo "[2/4] ring-3 tasks"
clang "${COMMON[@]}" micro/user/lib.c -o $O/u_lib.o
clang "${COMMON[@]}" kernel/font8x8.c -o $O/u_font.o
BLOBS=()
for t in kbd screen shell rt hog oops; do
    clang "${COMMON[@]}" micro/user/$t.c -o $O/u_$t.o
    extra=(); [ $t = screen ] && extra=($O/u_font.o)
    ld.lld -m elf_x86_64 -T user/user.ld -no-pie -o $O/$t.elf $O/u_$t.o $O/u_lib.o "${extra[@]}"
    ( cd $O && llvm-objcopy -I binary -O elf64-x86-64 $t.elf ${t}_blob.o )
    BLOBS+=($O/${t}_blob.o)
done

echo "[3/4] kernel"
for c in kernel cpu mem; do clang "${KFLAGS[@]}" micro/$c.c -o $O/k_$c.o; done
ld.lld -m elf_x86_64 -T linker.ld --oformat binary -o $O/kernel.bin \
       $O/kboot.o $O/entry.o $O/k_kernel.o $O/k_cpu.o $O/k_mem.o "${BLOBS[@]}"

echo "[4/4] disk image"
KSIZE=$(wc -c < $O/kernel.bin | tr -d ' ')
IMG=$O/boltmicro.img
dd if=/dev/zero     of=$IMG bs=512 count=$((34 + (KSIZE + 511) / 512)) status=none
dd if=$O/stage1.bin of=$IMG bs=512 seek=0  conv=notrunc status=none
dd if=$O/stage2.bin of=$IMG bs=512 seek=1  conv=notrunc status=none
dd if=$O/kernel.bin of=$IMG bs=512 seek=34 conv=notrunc status=none
"$PYTHON" mkboothdr.py "$IMG" 34 "$KSIZE"
echo "OK -> $IMG (image $KSIZE bytes with all six tasks inside)"
