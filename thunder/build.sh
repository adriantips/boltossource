#!/bin/bash
# ThunderOS kernel. Out: build/thunder/k/kernel.bin, and build/thunder/boot.img to try it with. TH_OUT=build/other keeps it all somewhere else.
set -e
cd "$(dirname "$0")/.."
T="${BOLTOS_TOOLS:-$PWD/build/.tools/env/bin}"; [ -x "$T/clang" ] && export PATH="$T:$PATH"
O=${TH_OUT:-build/thunder}/k; mkdir -p $O
[ -f include/buildid.h ] || printf '#pragma once\n#define BOLT_BUILD_ID "thunder"\n#define BOLT_VERSION "%s"\n' "$(cat kernel/VERSION)" > include/buildid.h
python3 thunder/drivers/ids.py $O/nicids.new; cmp -s $O/nicids.new $O/nicids.h || cp $O/nicids.new $O/nicids.h
[ -f $O/gen/usbmatch.h ] || { mkdir -p $O/gen; python3 mkids.py $O/gen/ids.bin --match $O/gen/pcimatch.h --usbmatch $O/gen/usbmatch.h > /dev/null; }
CF=(-I$O/gen --target=x86_64-elf -ffreestanding -fno-pic -fno-pie -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fstack-protector-strong -mstack-protector-guard=global -mretpoline-external-thunk
    -fno-omit-frame-pointer -fno-strict-aliasing -O2 -std=gnu11 -Iinclude -Ithunder/kernel -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -g -c)
clang --target=x86_64-linux-gnu -O2 -fPIC -ffreestanding -fno-stack-protector -mno-sse -nostdlib -c thunder/kernel/vdso.c -o $O/vdso.o
ld.lld -shared -T thunder/kernel/vdso.ld -z norelro --hash-style=both -soname=linux-vdso.so.1 -z max-page-size=4096 --no-rosegment -o $O/vdso.so $O/vdso.o
nasm -f bin thunder/boot/stage1.asm -o $O/stage1.bin; nasm -DCD -f bin thunder/boot/stage1.asm -o $O/stagecd.bin; nasm -f bin thunder/boot/stage2.asm -o $O/stage2.bin; nasm -f elf64 kernel/boot.asm -o $O/kboot.o
clang --target=x86_64-elf -g -I$O -c thunder/kernel/trap.S -o $O/trap.o || echo trap.S >> $O/.sfail
if [ thunder/boot/uefi.c -nt $O/BOOTX64.EFI ] || [ thunder/kernel/loader.h -nt $O/BOOTX64.EFI ]; then
    clang --target=x86_64-unknown-windows -ffreestanding -fno-stack-protector -fshort-wchar -mno-red-zone -mno-sse -mno-mmx -mno-80387 -Wall -O2 -c thunder/boot/uefi.c -o $O/uefi.o
    lld-link -subsystem:efi_application -entry:efi_main -out:$O/BOOTX64.EFI $O/uefi.o
fi
OLD=(kernel/serial.c kernel/kprintf.c kernel/font8x8.c kernel/acpi.c kernel/apic.c kernel/pic.c kernel/pci.c kernel/hw.c kernel/hidparse.c mm/dma.c
     drivers/keyboard.c drivers/mouse.c drivers/ata.c drivers/virtio_pci.c drivers/virtio_blk.c 
     libc/string.c libc/string_ext.c)
# BoltOS never needed the keys on the right-hand side of a keyboard. A PC does.
python3 - $O <<'P'
import glob, sys, os
def fix(f, *r):
    s = open(f'drivers/{f}').read(); o = f'{sys.argv[1]}/src/{f}'; os.makedirs(os.path.dirname(o), exist_ok=True)
    for a, b in r: assert s.count(a) == 1, (f, a); s = s.replace(a, b)
    if not os.path.exists(o) or open(o).read() != s:
        open(o, 'w').write(s)
        for u in glob.glob(f'{sys.argv[1]}/t_*[0-3].o') + glob.glob(f'{sys.argv[1]}/t_[bu]*k.o'): os.unlink(u)
fix('xhci.c', # Several CPUs can be looking at the event ring at once here, and interrupts have to be let in before one can arrive.
    ('    if (draining) { irq_restore(f); return; }\n    draining = 1;\n', 'more:\n    if (__atomic_exchange_n(&draining, 1, __ATOMIC_ACQUIRE)) { irq_restore(f); return; }\n'),
    # One that came while we were closing up: whoever brought it saw us still at it and left.
    ('    draining = 0;\n    irq_restore(f);\n', '    __atomic_store_n(&draining, 0, __ATOMIC_SEQ_CST);\n    if ((xh.evt.trb[xh.evt_deq * 4 + 3] & 1u) == xh.evt_cycle) goto more;\n    irq_restore(f);\n    th_rang();\n'),
    ('            p->done[s] = 1;\n', '            p->done[s] = 1; th_news = 1;\n'),
    ('    if (type != TRB_TR_EVENT) return;\n', '    if (type == TRB_PORTSC_EVENT) th_knock();\n    if (type != TRB_TR_EVENT) return;\n'),
    # Waiting for an answer doesn't have to stop everybody else.
    ('__ATOMIC_ACQUIRE)) cpu_pause(); }\nstatic void unlock(void)', '__ATOMIC_ACQUIRE)) th_rest(~0ull); }\nstatic void unlock(void)'),
    ('        if (*flag) return 1;\n        if (expired) return 0;\n        cpu_pause();\n', '        if (*flag) return 1;\n        if (expired) return 0;\n        th_rest(now_us() + us - deadline);\n'),
    # Written down before it leaves. With several on the road, one can be back before the next line runs.
    ('    p->trb[s] = ring_push(&p->ring, (uint32_t)p->bphys[s], (uint32_t)(p->bphys[s] >> 32), len,\n                          (TRB_NORMAL << 10) | TRB_IOC | TRB_ISP);\n    p->sub++;\n', '    p->trb[s] = p->ring.phys + p->ring.enq * 16; p->sub++;\n    __asm__ volatile("" ::: "memory");\n    ring_push(&p->ring, (uint32_t)p->bphys[s], (uint32_t)(p->bphys[s] >> 32), len, (TRB_NORMAL << 10) | TRB_IOC | TRB_ISP);\n'),
    # Out of the box a controller calls once a millisecond at most. Every 40 microseconds is better.
    ('    rt_wr(IR0_IMAN, 0x2);\n', '    rt_wr(IR0_IMOD, 160);\n    rt_wr(IR0_IMAN, 0x2);\n'),
    ('static int cmd_exec(', 'static int cmd_one('),
    # many.h: one copy of the driver per controller
    ('#define XHCI_MSI_VECTOR (MSI_VECTOR_BASE + 2)', '#define XHCI_MSI_VECTOR (MSI_VECTOR_BASE + 2 + NTH)'),
    ('            if (!found) { pd = all[i]; found = 1; } else extra++;\n', '            if (extra++ == NTH) { pd = all[i]; found = 1; }\n'),
    ('        if (extra)\n            kprintf("[xhci] %d xHCI controllers; driving the first, so a device "\n                    "on any other is invisible\\n", extra + 1);\n', '        if (extra > MANY && !NTH) kprintf("[xhci] %d controllers, and only %d of them get a driver\\n", extra, MANY);\n'),
    ('// Get an endpoint moving again after a stall', 'static int cmd_exec(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t *s) { static int l; while (__atomic_exchange_n(&l, 1, __ATOMIC_ACQUIRE)) th_rest(~0ull); int r = cmd_one(a, b, c, d, s); __atomic_store_n(&l, 0, __ATOMIC_RELEASE); return r; }\n// Get an endpoint moving again after a stall'),
    # Unplugged things leave gaps to reuse, and hubs need watching for new arrivals too.
    ('    struct usbdev *d = &xh.dev[xh.ndev];\n', '    int at = 0; while (at < xh.ndev && xh.dev[at].slot) at++;\n    struct usbdev *d = &xh.dev[at];\n'),
    ('    xh.ndev++;\n', '    if (at == xh.ndev) xh.ndev++;\n'),
    ('    struct hidkbd *h = &hidk[nhid];\n', '    int hat = 0; while (hat < nhid && hidk[hat].used) hat++;\n    struct hidkbd *h = &hidk[hat];\n'),
    ('    nhid++;\n', '    if (hat == nhid) nhid++;\n'),
    ('    if (!mv.any) return;\n', '    if (!mv.any) return;\n    static uint8_t held[MAX_HID]; int me = (int)(h - hidk); if (mv.wheel || mv.buttons != held[me]) heard(h, r, got); held[me] = mv.buttons;\n'),
    ('static int hub_port(struct usbdev *d, const struct usbpath *path, uint16_t port) {\n', 'static void th_hub(struct usbdev *d, const struct usbpath *path, int n); static int th_below(struct usbdev *d, int port, const struct usbpath *below);\nstatic int hub_port(struct usbdev *d, const struct usbpath *path, uint16_t port) {\n'),
    ('    d->driver = "hub";\n', '    d->driver = "hub"; th_hub(d, path, nports);\n'),
    ('    return enumerate_device(&below);\n', '    return th_below(d, port, &below);\n'),
    ('    if (wait_until(xh.irqs != 0, W_MSI_US)) {', '    th_open(); int hit = wait_until(xh.irqs != 0, W_MSI_US); th_close();\n    if (hit) {'))
# More disks than boltkernel ever saw at once, and a pulled stick's seat goes to the next one.
fix('../kernel/blk.c', ('#define BLK_MAX 8\n', '#define BLK_MAX 24\n'))
fix('usbstor.c', ('#define MAX_STOR      4', '#define MAX_STOR      8'), ('    b.flush       = 0;\n', '    b.flush       = inq[1] >> 7 ? 0 : stor_flush;\n'),
    ('    if (g_count >= MAX_STOR) return -1;\n', '    int at = 0; while (at < g_count && g_stor[at].blocks) at++;\n    if (at >= MAX_STOR) return -1;\n'),
    ('    stor_t *s = &g_stor[g_count];\n', '    stor_t *s = &g_stor[at];\n'), ("(char)('0' + g_count)", "(char)('0' + at)"), ('    g_count++;\n', '    if (at == g_count) g_count++;\n'))
# The keyboard and the mouse share one mailbox. Only take letters addressed to you, and after a pause a mouse starts a new sentence.
fix('keyboard.c', ('    uint8_t sc = inb(0x60);\n    if (sc == 0xE0)', '    extern int mouse_ps2_present(void); uint8_t st = inb(0x64);\n    if (!(st & 1) || ((st & 0x20) && mouse_ps2_present())) return;\n    uint8_t sc = inb(0x60);\n    if (sc == 0xE0)'))
fix('mouse.c', ('    uint8_t data = inb(PS2_DATA);\n\n', '    uint8_t data = inb(PS2_DATA);\n    static uint64_t last; uint64_t t = now_us(); if (t - last > 100000) phase = 0; last = t;\n\n'))
fix('virtio_input.c', ('    case 87: return 0x57;', '    case 99: return 0x80 | 0x37; case 119: return 0x80 | 0x45; case 113: return 0x80 | 0x20; case 114: return 0x80 | 0x2E; case 115: return 0x80 | 0x30;\n    case 87: return 0x57;'))
P
[ -f thunder/kernel/old.txt ] && OLD+=($(grep -v '^#' thunder/kernel/old.txt))
OBJ=($O/kboot.o $O/trap.o); fail=$O/.fail; rm -f $fail
cc1() { local c=$1 o=$2; shift 2; if [ "$o" -nt "$c" ] && [ "$o" -nt thunder/kernel/k.h ] && [ "$o" -nt thunder/kernel/block.h ] && [ "$o" -nt thunder/kernel/sock.h ] && [ "$o" -nt thunder/build.sh ] && [ "$o" -nt thunder/kernel/net.h ] && [ "$o" -nt thunder/kernel/loader.h ] && [ "$o" -nt thunder/kernel/gpu.h ] && [ "$o" -nt thunder/kernel/mod.h ] && [ "$o" -nt thunder/kernel/wl.h ] && [ "$o" -nt thunder/kernel/disk.h ] && [ "$o" -nt thunder/drivers/nic.h ] && [ "$o" -nt $O/nicids.h ]; then return; fi; clang "${CF[@]}" "$@" "$c" -o "$o" || { rm -f "$o"; echo "$c" >> $fail; }; }
for x in rtwusb:rtw.c rtwusb:rtwusb.h iwl:iwl.h ath:ath.h athtab:ath.h; do [ thunder/kernel/${x#*:} -nt $O/t_${x%:*}.o ] && rm -f $O/t_${x%:*}.o; done
n=0
for c in "${OLD[@]}"; do [ -f "$O/src/${c#drivers/}" ] && c=$O/src/${c#drivers/}; o=$O/o_$(basename "${c%.c}").o; OBJ+=("$o"); x=(); case $c in */virtio_input.c) x=(-Dmouse_x=th_mouse_x -Dmouse_inject=th_mouse_inject);; net/crypto.c) x=(-Dx25519=old_x25519);; kernel/kprintf.c) x=(-Dpanic=old_panic);; esac; cc1 "$c" "$o" -w "${x[@]}" & n=$((n+1)); [ $((n % 8)) = 0 ] && wait; done
for c in thunder/kernel/*.c thunder/drivers/*.c ${TH_SIM:+thunder/test/wlsim.c}; do [ "$c" = thunder/kernel/vdso.c ] && continue; b=$(basename "${c%.c}")
    case $b in usb) for k in 0 1 2 3; do o=$O/t_$b$k.o; OBJ+=("$o"); cc1 "$c" "$o" -Os -DNTH=$k -I$O -I$O/src -Idrivers & done; wait; continue;; esac
    o=$O/t_$b.o; OBJ+=("$o"); [ $b = main ] && { rm -f "$o"; CF+=(-DSTAMP="\"$(date +%m%d-%H%M)\""); }; cc1 "$c" "$o" -I$O -I$O/src -Idrivers & n=$((n+1)); [ $((n % 8)) = 0 ] && wait; done
wait
[ -f $fail ] && { echo "did not build:"; cat $fail; exit 1; }
ld.lld -m elf_x86_64 -T thunder/kernel/link.ld --error-limit=0 -o $O/kernel.elf "${OBJ[@]}" "$@"
llvm-objcopy -O binary $O/kernel.elf $O/kernel.bin
KS=$(wc -c < $O/kernel.bin | tr -d ' ')
PYTHONDONTWRITEBYTECODE=1 python3 - $O $O/../boot.img <<'E'
import sys; sys.path.insert(0, 'thunder/root/files/usr/lib/thunder'); import bootarea; r = lambda f: open(f'{sys.argv[1]}/{f}', 'rb').read()
open(sys.argv[2], 'wb').write((bootarea.stage1(r('stage1.bin'), 1) + bootarea.area(r('stage2.bin'), r('kernel.bin'), '')).ljust(8 << 20, b'\0'))
E
echo "kernel: $KS bytes"
