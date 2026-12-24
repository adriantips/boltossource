#!/bin/bash
# Talk to the test QEMU's monitor. mon.sh "command"; mon.sh shot FILE.png
cd "$(dirname "$0")/../.."
m() { printf '%s\n' "$1" | nc -U -w 1 build/thunder/mon.sock 2>/dev/null | tr -d '\r' | sed 1,2d; }
if [ "$1" = shot ]; then m "screendump $PWD/build/thunder/shot.ppm" >/dev/null; python3 - "$2" <<'P'
import sys,zlib,struct
d=open('build/thunder/shot.ppm','rb').read(); p=d.split(b'\n',3); w,h=map(int,p[1].split()); px=p[3]
raw=b''.join(b'\0'+px[y*w*3:(y+1)*w*3] for y in range(h))
c=lambda t,b: struct.pack('>I',len(b))+t+b+struct.pack('>I',zlib.crc32(t+b))
open(sys.argv[1],'wb').write(b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+c(b'IDAT',zlib.compress(raw,6))+c(b'IEND',b''))
P
else m "$1"; fi
