#!/bin/bash
# Builds NVIDIA's own open driver core (MIT) with our compiler: core.o talks to the card, screen.o to the monitors.
# Their Linux part (kernel-open) isn't used, our side is in thunder/nv/*.c. Sources: build/nv/src, output: build/nv/out
set -e; cd "$(dirname "$0")/../.."; R=$PWD
T="${BOLTOS_TOOLS:-$R/build/.tools/env/bin}"; [ -x "$T/clang" ] && export PATH="$T:$PATH"
V=550.163.01; S=$(echo $R/build/nv/src/*-$V/src); O=$R/build/nv/out; J=$(getconf _NPROCESSORS_ONLN); mkdir -p $O
B="--target=x86_64-linux-gnu -nostdlibinc -ffreestanding -fno-pic -fno-pie -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-strict-aliasing
 -fno-omit-frame-pointer -fno-common -ffunction-sections -fdata-sections -fno-jump-tables -mretpoline-external-thunk -O2 -w -Werror=implicit-function-declaration -DNV_LINUX -DNV_X86_64 -DNV_ARCH_BITS=64"
part() {   # name, folder, flags from their Makefile, compile everything that changed
    local n=$1 d=$2; cd $S/$d; mkdir -p $O/$n
    local C=../common F; F=$(sed -n 's/^ *CFLAGS += \(-[ID].*\)$/\1/p' Makefile | sed "s#\$(SRC_COMMON)#$C#g" | grep -v '\$')
    F="$B -include $C/sdk/nvidia/inc/cpuopsys.h $(echo $F)"
    if [ $n = core ]; then      # the lists in openspdm.mk, spelled out
        F="$F $(sed -n 's/^LIBSPDM_DEFINES *+= */-D/p; s/^LIBSPDM_INCLUDES *+= */-I /p' src/libraries/libspdm/nvidia/openspdm.mk | sed 's#$(LIBSPDM_SOURCE_DIR)#src/libraries/libspdm#; s#$(LIBSPDM_VERSION)#3.1.1#' | tr '\n' ' ')"
    fi
    F=${F//\\/}
    printf 'const char NVRM_ID[] = "NVIDIA UNIX Open Kernel Module for x86_64  %s";\nconst char *const pNVRM_ID = NVRM_ID + 0;\n' $V > $O/$n/id.c
    grep -oE '[^ ]+\.(c|cpp)$' srcs.mk > $O/$n/list; echo $O/$n/id.c >> $O/$n/list
    export F O n; tr '\n' '\0' < $O/$n/list | xargs -0 -P $J -n 1 bash -c 'o=$O/$n/$(echo "$1" | tr "/" "_" | sed "s/\.\._common/common/").o; [ "$o" -nt "$1" ] && exit 0; s="-std=gnu11"; case $1 in *.cpp) s="-std=gnu++11 -fno-rtti -fno-exceptions -fno-operator-names -fcheck-new";; esac; clang $F $s -c "$1" -o "$o" 2> "$o.err" && rm -f "$o.err" || { rm -f "$o"; echo "$1"; }' _ > $O/$n/bad || true
    echo "$n: $(wc -l < $O/$n/list) files, $(wc -l < $O/$n/bad) failed"; cd $R
}
part core nvidia; part screen nvidia-modeset
[ -s $O/core/bad ] || [ -s $O/screen/bad ] && exit 1

# The shaders that let the screen part scale and blend: packed the way its own unpacker wants them.
(cd $O/screen && for c in maxwell pascal volta turing ampere hopper; do
    python3 -I -c 'import lzma,sys; open(sys.argv[2],"wb").write(lzma.compress(open(sys.argv[1],"rb").read(), check=lzma.CHECK_NONE, preset=9))' $S/nvidia-modeset/src/shaders/g_${c}_shaders ${c}_shaders.xz
    ld.lld -m elf_x86_64 -r -z noexecstack --format=binary ${c}_shaders.xz -o ${c}_shaders.xz.o; llvm-objcopy --rename-section .data=.rodata,contents,alloc,load,data,readonly ${c}_shaders.xz.o; done)
