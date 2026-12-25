#!/bin/bash
# nvidia.mod for exactly this kernel. thunder/build.sh comes first, and TH_OUT means the same as there.
set -e; cd "$(dirname "$0")/../.."
T="${BOLTOS_TOOLS:-$PWD/build/.tools/env/bin}"; [ -x "$T/clang" ] && export PATH="$T:$PATH"
K=${TH_OUT:-build/thunder}/k; O=$K/nv; V=550.163.01; S=$(echo build/nv/src/*-$V/src); L=build/nv/out; mkdir -p $O
if [ ! -f $L/core.o ] || [ thunder/nv/core.sh -nt $L/core.o ] || [ thunder/nv/core.keep -nt $L/core.o ]; then
    thunder/nv/core.sh
    ld.lld -m elf_x86_64 -r --gc-sections $(printf -- '--undefined=%s ' $(cat thunder/nv/core.keep)) -o $L/core.o $(find $L/core -name '*.o')
    ld.lld -m elf_x86_64 -r -o $L/screen.o $(find $L/screen -name '*.o')
    tr ' ' '\n' < thunder/nv/core.keep > $L/core.names; printf 'nvKms*\n' > $L/screen.names
    llvm-objcopy --strip-debug --keep-global-symbols=$L/core.names $L/core.o; llvm-objcopy --strip-debug --wildcard --keep-global-symbols=$L/screen.names $L/screen.o
fi
CF=(--target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-stack-protector -mretpoline-external-thunk -fno-omit-frame-pointer -fno-strict-aliasing -O2 -std=gnu11 -g
    -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -Wno-macro-redefined -Wno-missing-field-initializers -DNV_LINUX -DNV_X86_64 -DNV_ARCH_BITS=64 -DNVRM -DNVCPU_X86_64
    -include $S/common/sdk/nvidia/inc/cpuopsys.h -Iinclude -Ithunder/kernel -Ithunder/nv)
[ -n "$NVFAKE" ] && CF+=(-DNVFAKE)
for i in nvidia/arch/nvalloc/unix/include nvidia/arch/nvalloc/common/inc nvidia/interface nvidia/inc nvidia/inc/kernel nvidia/inc/libraries common/sdk/nvidia/inc common/inc common/shared/inc nvidia-modeset/os-interface/include nvidia-modeset/kapi/interface nvidia-modeset/interface; do CF+=(-isystem $S/$i); done
rm -f $O/*.o; for c in os dev none nocc kms; do clang "${CF[@]}" -c thunder/nv/$c.c -o $O/$c.o & done; wait; for c in os dev none nocc kms; do [ -f $O/$c.o ] || exit 1; done
printf 'const char *const pNV_KMS_ID = "NVIDIA UNIX Open Kernel Mode Setting Driver for x86_64  %s";\n' $V | clang "${CF[@]}" -x c -c - -o $O/id.o
# What's still missing has to come from the kernel, by address. Anything it hasn't got is a mistake of ours.
U=($O/os.o $O/dev.o $O/none.o $O/nocc.o $O/kms.o $O/id.o $L/core.o $L/screen.o)
PYTHONDONTWRITEBYTECODE=1 python3 - $K $O "${U[@]}" <<'P'
import subprocess, sys
k, o, u = sys.argv[1], sys.argv[2], sys.argv[3:]; nm = lambda *a: [l.split() for l in subprocess.check_output(['llvm-nm', *a], text=True).splitlines() if l]
have = {x[2] for f in u for x in nm('--defined-only', '-g', f) if len(x) == 3}; want = {x[1] for f in u for x in nm('-u', f) if len(x) == 2} - have
kern = {x[2]: x[0] for x in nm('--defined-only', '-g', f'{k}/kernel.elf') if len(x) == 3}; miss = sorted(want - kern.keys())
if miss: sys.exit('nobody has: ' + ' '.join(miss))
open(f'{o}/kernel.ld', 'w').write(''.join(f'{n} = 0x{kern[n]};\n' for n in sorted(want)))
E=int(kern['__ro_end'], 16); B=int(kern['__text_end'], 16); h = 0xCBF29CE484222325
for c in open(f'{k}/kernel.bin', 'rb').read()[B - 0xFFFFFFFF80100000:E - 0xFFFFFFFF80100000]: h = (h ^ c) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
open(f'{o}/mark', 'wb').write(h.to_bytes(8, 'little'))
P
ld.lld -m elf_x86_64 -T thunder/nv/mod.ld $O/kernel.ld --gc-sections -z max-page-size=4096 -o $O/nvidia.elf "${U[@]}"
llvm-objcopy --strip-all $O/nvidia.elf $O/nvidia.mod
python3 - $O <<'P'
import sys; o = sys.argv[1]; b = bytearray(open(f'{o}/nvidia.mod', 'rb').read()); i = b.find((0x4B524D4B4B524D4B).to_bytes(8, 'little')); assert i > 0 and b[i - 8:i] == b'THUNDER\0'
b[i:i + 8] = open(f'{o}/mark', 'rb').read(); open(f'{o}/nvidia.mod', 'wb').write(b); print(f'nvidia.mod: {len(b)} bytes')
P
