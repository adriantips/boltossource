#!/bin/bash
# Boot the test kernel in QEMU. run.sh [-t SECS] [-u TEXT] [-c CMDLINE] [-r ROOTIMG] [-- more qemu args]
# Stops as soon as TEXT shows up on the serial line, or after SECS.
cd "$(dirname "$0")/.."
Q=build/.tools/qemu/bin/qemu-system-x86_64; [ -x $Q ] || Q=qemu-system-x86_64
S=60 U= C= R=build/thunder/min.img M=2G N=2 L=build/thunder/serial.log
while [ $# -gt 0 ]; do case $1 in -t) S=$2; shift 2;; -u) U=$2; shift 2;; -c) C=$2; shift 2;; -r) R=$2; shift 2;; -m) M=$2; shift 2;; -n) N=$2; shift 2;; -l) L=$2; shift 2;; --) shift; break;; *) break;; esac; done
rm -f $L
$Q -L build/.tools/qemu/share/qemu -machine q35 -cpu "${CPU:-max,la57=off,pks=off,pku=off}" -accel tcg,thread=multi -m $M -smp $N -display none -no-reboot \
   -drive id=b,format=raw,file=build/thunder/boot.img,if=none,snapshot=on -device ide-hd,drive=b,bootindex=0 ${NET--nic none} -drive format=raw,file=$R,if=virtio,snapshot=on \
   ${C:+-fw_cfg name=opt/thunder,string="$C"} -serial file:$L -monitor unix:build/thunder/mon.sock,server,nowait "$@" &
P=$!; trap 'kill $P 2>/dev/null' EXIT
for ((i = 0; i < S * 5; i++)); do
    kill -0 $P 2>/dev/null || break
    [ -n "$U" ] && grep -qaF -- "$U" $L 2>/dev/null && break
    grep -qaE "ThunderOS stopped|KERNEL PANIC" $L 2>/dev/null && { sleep 0.5; break; }
    sleep 0.2
done
