#!/bin/bash
# romgop.sh OUT.rom [-DHANG]: builds the pretend card's driver and wraps it up the way a card has it
set -e; cd "$(dirname "$0")/../.."; export PATH=$PWD/build/.tools/env/bin:$PWD/build/.tools/llvm/bin:$PATH; o=$1; shift
clang --target=x86_64-unknown-windows -ffreestanding -fno-stack-protector -fshort-wchar -mno-red-zone -mno-sse -mno-mmx -mno-80387 -Wall -O2 "$@" -c thunder/test/romgop.c -o "$o.o"
lld-link -subsystem:efi_boot_service_driver -entry:efi_main -out:"$o.efi" "$o.o"
python3 - "$o" <<'P'
import struct, sys
d = open(sys.argv[1] + '.efi', 'rb').read(); n = (64 + len(d) + 511) // 512
h = struct.pack('<HHIHHH8xHH', 0xAA55, n, 0xEF1, 11, 0x8664, 0, 64, 28); h = h.ljust(28, b'\0') + struct.pack('<4sHHHHB3sHHBBH', b'PCIR', 0x1234, 0x1111, 0, 24, 3, b'\0\0\x03', n, 0, 3, 0x80, 0)
old = struct.pack('<HB', 0xAA55, 1).ljust(28, b'\0') + struct.pack('<4sHHHHB3sHHBBH', b'PCIR', 0x1234, 0x1111, 0, 24, 3, b'\0\0\x03', 1, 0, 0, 0, 0)      # and something for old PCs in front, like the real ones
old = bytearray(old.ljust(512, b'\0')); old[0x18:0x1A] = b'\x1c\0'; r = bytes(old) + h.ljust(64, b'\0') + d; r = r.ljust((len(r) + 511) // 512 * 512, b'\0')
open(sys.argv[1], 'wb').write(r.ljust(1 << (len(r) - 1).bit_length(), b'\xff'))
P
