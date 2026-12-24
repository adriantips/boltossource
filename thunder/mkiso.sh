#!/bin/bash
# Everything into one bootable file. Out: build/thunder/thunderos.iso, and thunderos-usb.iso, which keeps everything on its stick.  LEVEL=3 packs quicker and bigger.  Needs thunder/build.sh and thunder/root/build.sh first.
set -e
cd "$(dirname "$0")/.."; O=${TH_OUT:-build/thunder}; K=${TH_K:-$O/k}
[ -x $O/pack ] && [ $O/pack -nt thunder/tools/pack.c ] || cc -O2 -o $O/pack thunder/tools/pack.c thunder/tools/lz4/lz4.c thunder/tools/lz4/lz4hc.c
# The installer hands out the kernel inside root.img, not the one that started the stick. They had better be the same one.
{ [ $O/root.img -nt $K/kernel.bin ] && [ $O/root.img -nt $K/BOOTX64.EFI ]; } || thunder/root/build.sh
[ $O/live.img -nt $O/root.img ] && [ "$(cat $O/live.level 2>/dev/null)" = "${LEVEL:-11}" ] || { $O/pack $O/root.img $O/live.img ${LEVEL:-11}; echo ${LEVEL:-11} > $O/live.level; }
PYTHONDONTWRITEBYTECODE=1 python3 thunder/tools/mkiso.py $O/thunderos.iso $K $O/live.img $O/thunderos-usb.iso
