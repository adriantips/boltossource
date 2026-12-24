#!/bin/sh
# Builds the power-cut rig out of the real disk code and runs it: thunder/tools/cut/run.sh [-u] [-s FIRST] [-n SEEDS] [-k CUTS] ...   -u: on a stick, the way the USB edition does it
cd "$(dirname "$0")/../../.." || exit 1
O=${CUT_OUT:-build/cut}; K=thunder/kernel; rm -rf "$O/k"; mkdir -p "$O/k" build/cut
cp $K/fat.c $K/block.c $K/disk.c $K/vfs.c $K/ext2.c $K/journal.c $K/keep.c $K/usbdisk.c $K/*.h "$O/k/" && cp -n include/*.h "$O/k/"
# This side of the fence the memory sits somewhere else, and there's only one CPU. On a Mac with its own kind of CPU it runs as that, without a translator.
A=$(uname -m); [ $A = arm64 ] || A=x86_64
python3 - "$O/k" <<'P'
import re, sys
d = sys.argv[1]
def sub(f, *r):
    s = open(d + '/' + f).read()
    for a, b in r:
        s, n = re.subn(a, b, s)
        assert n, (f, a)
    open(d + '/' + f, 'w').write(s)
sub('mm.h', (r'#define PHYS_BASE\s+\S+', '#define PHYS_BASE 0x100000000000ull'))
sub('io.h', (r'#ifndef __wasm__', '#if 0'))
sub('k.h', (r'static inline void wrmsr\(.*\n', ''), (r'static inline u64 rdmsr\(.*\n', ''), (r'__asm__ volatile\("cpuid"[^;]*;', '*a = *b = *c = *d = l + s;'), (r'static inline u64 below\(.*\n', 'static inline u64 below(u64 i, u64 n) { return i < n ? i : 0; }\n'))
sub('k.h', (r'static inline struct cpu \*cpu\(void\) \{.*?\n', 'static inline struct cpu *cpu(void) { return &g_cpu[0]; }\n'), (r'#define IO_OPEN\(\).*\n#define IO_CLOSE\(\).*\n', 'void io_open(void), io_close(void);\n#define IO_OPEN() io_open()\n#define IO_CLOSE() io_close()\n'))
P
F="-arch $A -O1 -g -std=gnu11 -fno-strict-aliasing -Wall -Wno-unused-function -Wno-misleading-indentation -Wno-format -Wno-unused-variable"
for f in block disk vfs ext2 fat journal keep usbdisk; do clang $F -ffreestanding -fno-builtin -I"$O/k" -c "$O/k/$f.c" -o "$O/k/$f.o" || exit 1; done
for f in rig look; do clang $F -ffreestanding -fno-builtin -I"$O/k" -Ithunder/tools/cut -c thunder/tools/cut/$f.c -o "$O/k/$f.o" || exit 1; done
clang -arch $A -O1 -g -Ithunder/tools/cut -c thunder/tools/cut/host.c -o "$O/k/host.o" && rm -f "$O/cut"; clang -arch $A "$O"/k/*.o -o "$O/cut" || exit 1
[ "$1" = build ] || exec "$O/cut" "$@"
