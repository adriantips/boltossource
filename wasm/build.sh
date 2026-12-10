#!/bin/bash
# BoltOS in a browser tab: the desktop kernel built for wasm32, with
# wasm/platform.c playing the machine and wasm/boltos.js playing the screen.
# Run ./build.sh first (it makes the fonts, ids and wallpapers used here).
# Out: build/web/ (index.html, boltos.js, boltos.wasm)
set -e
cd "$(dirname "$0")/.."

T=build/.tools/env/bin
CLANG="${CLANG:-$T/clang}"
LD="${WASMLD:-$T/wasm-ld}"
OPT="${WASMOPT:-build/.tools/binaryen/node_modules/.bin/wasm-opt}"
[ -x "$OPT" ] || OPT=$(command -v wasm-opt || true)
[ -n "$OPT" ] || { echo "need wasm-opt (npm install binaryen into build/.tools/binaryen)"; exit 1; }
[ -f build/font_r.bfnt ] && [ -f build/gen/pcimatch.h ] || { echo "run ./build.sh first"; exit 1; }

O=build/wasm/o
OUT=build/web
mkdir -p "$O" "$OUT"
rm -f build/wasm/.fail

CF=(--target=wasm32 -ffreestanding -nostdlib -fno-stack-protector -O2 -std=gnu11 -w
    -mbulk-memory -mnontrapping-fptoint -msign-ext -mmutable-globals
    -DBOLT_WASM -Iinclude -Ibuild/gen -c)

# the same source list as the real kernel, less the parts that are the machine
SKIP=" kernel/main.c kernel/gdt.c kernel/idt.c kernel/interrupts.c kernel/pic.c kernel/pit.c
       kernel/acpi.c kernel/apic.c kernel/hpet.c kernel/smp.c kernel/timeout.c kernel/hw.c
       kernel/pci.c kernel/sched.c kernel/syscall.c kernel/proc.c kernel/elf.c kernel/pe.c
       kernel/sleep.c kernel/power.c kernel/stackguard.c mm/pmm.c mm/vmm.c mm/dma.c
       drivers/ata.c drivers/ahci.c drivers/nvme.c drivers/xhci.c drivers/usbstor.c
       drivers/usbnet.c drivers/usbserial.c drivers/pcspk.c drivers/ac97.c drivers/hda.c
       drivers/e1000.c drivers/rtl8139.c drivers/rtl8169.c drivers/pcnet.c drivers/ne2k.c
       drivers/virtio_net.c drivers/virtio_pci.c drivers/virtio_blk.c drivers/virtio_input.c
       drivers/wifi_sim.c drivers/backlight.c drivers/gpu.c kernel/serial.c
       kernel/app_oldbrowser.c oldbrowser/ob_nsurl.c oldbrowser/ob_llcache.c
       oldbrowser/ob_content.c oldbrowser/ob_window.c oldbrowser/ob_hotlist.c
       oldbrowser/ob_fbtk.c oldbrowser/ob_gui.c "
SRCS=()
for f in $(sed -n '/^SRCS=(/,/^)/p' build.sh | grep -v 'SRCS=(\|^)'); do
    case "$SKIP" in *" $f "*|*" $f"$'\n'*) continue ;; esac
    SRCS+=("$f")
done
SRCS+=(wasm/platform.c wasm/main.c)
LIBC=($(sed -n '/^LIBC_SRCS=(/,/^)/p' build.sh | grep -v 'SRCS=(\|^)'))

JOBS="${BOLTOS_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
cc1() {
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 0.02; done
    ( "$@" || { echo "FAILED: $*" >&2; touch build/wasm/.fail; } ) &
}

echo "[1/4] kernel + libc -> wasm32"
OBJS=()
for c in "${LIBC[@]}"; do
    o="$O/$(basename "${c%.c}").o"; OBJS+=("$o")
    cc1 "$CLANG" "${CF[@]}" -fno-math-errno -fno-trapping-math "$c" -o "$o"
done
for c in "${SRCS[@]}"; do
    o="$O/$(basename "${c%.c}").o"; OBJS+=("$o")
    cc1 "$CLANG" "${CF[@]}" "$c" -o "$o"
done

echo "[2/4] DOOM"
DCF=(--target=wasm32 -ffreestanding -fno-stack-protector -O2 -w -std=gnu11 -nostdlibinc
     -mbulk-memory -mnontrapping-fptoint -msign-ext
     -Idoom/libc -Idoom -Iinclude -DNORMALUNIX -DLINUX -c)
for s in $(sed -n '/^for s in abort/,/; do$/p' build.sh | sed 's/^for s in//; s/; do$//; s/\\//g'); do
    DCF+=("-D${s}=dg_${s}")
done
for d in $(sed -n '/^DOOM_SRCS=(/,/^)/p' build.sh | grep -v 'SRCS=(\|^)'); do
    o="$O/doom_$d.o"; OBJS+=("$o")
    cc1 "$CLANG" "${DCF[@]}" "doom/$d.c" -o "$o"
done
wait
[ -f build/wasm/.fail ] && { echo "ERROR: compile failed"; exit 1; }

echo "[3/4] assets"
# the blobs the kernel embeds, under the same symbol names; the x86 programs
# and boot sectors stay empty, a browser can't run them anyway
S=build/wasm/blobs.s
: > "$S"
blob() {   # symbol file
    echo "	.section .rodata.$1,\"\",@" >> "$S"
    echo "	.globl _binary_$1_start" >> "$S"
    echo "	.globl _binary_$1_end" >> "$S"
    echo "	.p2align 4" >> "$S"
    echo "_binary_$1_start:" >> "$S"
    [ -n "$2" ] && echo "	.incbin \"$2\"" >> "$S"
    echo "_binary_$1_end:" >> "$S"
    echo "	.size _binary_$1_start, $( [ -n "$2" ] && wc -c < "$2" | tr -d ' ' || echo 0)" >> "$S"
    echo "	.size _binary_$1_end, 0" >> "$S"
}
for f in font_b font_d font_m font_mono font_monob font_r font_sb; do blob ${f}_bfnt build/$f.bfnt; done
blob font_ttf build/font.ttf
blob ids_bin build/ids.bin
blob chime_wav build/chime.wav
blob blip_wav build/blip.wav
blob doom1_wad build/doom1.wad
for w in mountain aurora aurora_light; do
    for r in 1024x768 1280x720 1920x1080; do blob ${w}_${r}_jpg build/${w//_/-}-$r.jpg; done
    for r in 2560x1440 3840x2160; do blob ${w}_${r}_jpg ""; done
done
for a in apps-16 apps-20 apps-24 apps-32 apps-40 apps-48 apps-64 apps-96 cursors-32 \
         glyphs-16 glyphs-20 glyphs-24; do blob ${a//-/_}_png build/$a.png; done
# linker-script symbols: no drivers to register, and no kernel image to measure
cat >> "$S" <<'ASM'
	.section .rodata.wasm_marks,"",@
	.globl __drivers_start
	.globl __drivers_end
	.globl __bss_start
	.p2align 4
__drivers_start:
__drivers_end:
__bss_start:
	.int32 0
	.size __drivers_start, 0
	.size __drivers_end, 0
	.size __bss_start, 4
ASM
for b in BOOTX64_EFI ap_boot_bin boltcraft_elf boltrt_exe browser_elf crashme_elf hello_elf \
         js_elf netget_elf s3_wake_bin stage1_bin stage2_bin winhello_exe; do blob $b ""; done
"$CLANG" --target=wasm32 -c "$S" -o "$O/blobs.o"
OBJS+=("$O/blobs.o")

echo "[4/4] link + asyncify"
"$LD" --no-entry --error-limit=0 -z stack-size=4194304 --initial-memory=67108864 \
      --max-memory=2147483648 --export=__stack_pointer --export=__heap_base \
      -o build/wasm/boltos.raw.wasm "${OBJS[@]}"
"$OPT" -O2 --enable-bulk-memory --enable-nontrapping-float-to-int --enable-sign-ext \
       --enable-mutable-globals --asyncify --pass-arg=asyncify-imports@env.wasm_idle \
       build/wasm/boltos.raw.wasm -o "$OUT/boltos.wasm"
cp wasm/index.html wasm/boltos.js "$OUT/"
ls -l "$OUT/boltos.wasm" | awk '{print "OK -> " $9 " (" $5 " bytes)"}'
