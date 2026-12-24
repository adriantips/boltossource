#!/usr/bin/env python3
# blank.py IMG: zeroes what the file system says is free. Deleted files leave their insides behind, and those would travel along in every ISO.
import struct, sys
f = open(sys.argv[1], 'r+b'); f.seek(1024); s = f.read(1024); u = lambda o, k='I': struct.unpack_from('<' + k, s, o)[0]
if u(56, 'H') != 0xef53 or u(96) & 0x2d0 or u(100) & 0x610: sys.exit('blank.py only knows plain ext2 and ext3')      # nothing with flexible groups, 64 bits or lazy bitmaps
B = 1024 << u(24); n, first, per = u(4), u(20), u(32); G = (n - first + per - 1) // per; f.seek(B if B > 1024 else 2048); t = f.read(32 * G); Z = bytes(256 * B); gone = 0
def wipe(a, b):
    global gone
    while a < b:
        k = min(b - a, 256) * B; f.seek(a * B); d = f.read(k)
        if d != Z[:k]: f.seek(a * B); f.write(Z[:k]); gone += k
        a += 256
for g in range(G):
    f.seek(struct.unpack_from('<I', t, 32 * g)[0] * B); m = int.from_bytes(f.read(B), 'little'); a = first + g * per; e = min(per, n - a); i = 0
    while i < e:
        r = (~m >> i); r = (r & -r).bit_length() - 1 + i if r else e       # the next free one
        if r >= e: break
        q = m >> r; j = min((q & -q).bit_length() - 1 + r if q else e, e); wipe(a + r, a + j); i = j
print(f'blanked {gone >> 20} MB nobody owns')
