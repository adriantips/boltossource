#!/bin/bash
# Boot the desktop, run commands on the serial shell, leave a screenshot. desk.sh OUT.png [t.py options] cmd...
cd "$(dirname "$0")/../.."; P=$1; shift
thunder/tools/t.py --tag "$(basename "$P" .png)" -r "${IMG:-build/thunder/root.img}" -c "${CMD:-shell=ttyS0}" -m "${MEM:-3G}" -n 4 -T 20 --net -q "-vga none -device VGA,xres=${W:-1280},yres=${H:-800},vgamem_mb=32 -device virtio-keyboard-pci -device virtio-tablet-pci" --shot "$P" "$@" 2>&1 | cut -c1-220
[ -f "$P.ppm" ] && sips -s format png "$P.ppm" --out "$P" > /dev/null 2>&1 && rm "$P.ppm"
