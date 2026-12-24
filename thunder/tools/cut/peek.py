#!/usr/bin/env python3
# What's on an ext2/ext3 disk, and what its journal says: peek.py IMAGE [journal | inode N | block N]
import struct, sys
im = open(sys.argv[1], 'rb').read(); B = 4096
u = lambda f, o: struct.unpack_from(f, im, o)
sb = lambda o, f='<I': struct.unpack_from(f, im, 1024 + o)[0]
nblk, bpg, ipg, isz = sb(4), sb(32), sb(40), sb(88, '<H')
def ino(n): t = u('<I', B + (n - 1) // ipg * 32 + 8)[0]; return t * B + (n - 1) % ipg * isz
def bmap(o, x):
    if x < 12: return u('<I', o + 40 + x * 4)[0]
    x -= 12
    for lv in 1, 2, 3:
        if x < 1024 ** lv: break
        x -= 1024 ** lv
    b = u('<I', o + 40 + 44 + lv * 4)[0]
    while lv and b: lv -= 1; b = u('<I', b * B + (x >> 10 * lv & 1023) * 4)[0]
    return b
def journal(show=0):
    o = ino(sb(224)); n = u('<I', o + 4)[0] // B; m = [bmap(o, x) for x in range(n)]; j = lambda x, k: struct.unpack_from('>I', im, m[x] * B + k * 4)[0]
    size, first, seq, start = j(0, 4), j(0, 5), j(0, 6), j(0, 7); print(f'journal: {size} blocks from {first}, change {seq} starts at {start}')
    out = []; k = start or first; want = seq
    for _ in range(size * 2):
        if j(k, 0) != 0xC03B3998 or j(k, 2) != want: print(f'  ends at {k}: {j(k,0):x} type {j(k,1)} change {j(k,2)}, wanted {want}'); break
        ty = j(k, 1); at = k; nx = lambda x: x + 1 if x + 1 < size else first
        if ty == 1:
            i = 3; tags = []
            while 1:
                b, f = j(k, i), j(k, i + 1) & 0xFFFF; i += 2; i += 0 if f & 2 else 4; at = nx(at); tags.append((b, at, f))
                if f & 8 or i + 2 > 1024: break
            print(f'  {k}: change {want}: {len(tags)} blocks', ' '.join(f'{b}{"!" if f & 1 else ""}@{a}' for b, a, f in tags) if show else ''); out += [(want, b, a, f) for b, a, f in tags]
        elif ty == 2: print(f'  {k}: change {want} done'); want += 1
        elif ty == 5: n = j(k, 3); print(f'  {k}: change {want} takes back', [j(k, x) for x in range(4, n // 4)] if show else (n - 16) // 4)
        k = nx(at)
    return out, m
if __name__ == '__main__':
    a = sys.argv[2:]; print(f'{nblk} blocks, {bpg}/{ipg} per group, inode {isz}, free {sb(12)}/{sb(16)}, state {sb(58, "<H")}, features {sb(92):x}/{sb(96):x}/{sb(100):x}, waiting to go: {sb(232)}')
    if not a:
        for g in range((nblk + bpg - 1) // bpg): print('group', g, *u('<IIIHHH', B + g * 32))
    elif a[0] == 'journal': journal(1)
    elif a[0] == 'inode': o = ino(int(a[1])); print(f'mode {u("<H", o)[0]:o} uid {u("<H", o+2)[0] | u("<H", o+120)[0] << 16} links {u("<H", o+26)[0]} size {u("<I", o+4)[0] | u("<I", o+108)[0] << 32} sectors {u("<I", o+28)[0]} dtime/next {u("<I", o+20)[0]}', u('<15I', o + 40))
    elif a[0] == 'block': b = int(a[1]) * B; [print(f'{k:4x}', im[b+k:b+k+32].hex(' ', 4), ''.join(chr(c) if 32 <= c < 127 else '.' for c in im[b+k:b+k+32])) for k in range(0, B, 32) if any(im[b+k:b+k+32])]
