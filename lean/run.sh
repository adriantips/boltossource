#!/bin/bash
# Boot it in QEMU, console on this terminal too. Ctrl-A X quits.
cd "$(dirname "$0")"
IMG=build/boltkernel.img
[ -f "$IMG" ] || IMG=build/lean/boltkernel.img
exec "${QEMU:-qemu-system-x86_64}" -m 256M -drive format=raw,file="$IMG" -serial mon:stdio "$@"
