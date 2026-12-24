#!/usr/bin/env python3
"""A camera card for the tests: exFAT, with files in one piece, files in many, one that was never written to its end,
and names nobody would type. exfat.py IMAGE [MB], and IMAGE.sum says what should be read from it."""
import hashlib, random, struct, sys

SS, CS = 512, 4096
FAT0, HEAP = 128, 1024                                      # in sectors


def put(img, at, b): img[at:at + len(b)] = b


def upcase():
    up = [0xFFFF, 0x61] + list(range(0x41, 0x5B)) + [0xFFFF, 0x10000 - 0x7B]        # only a to z change, the rest are long runs of "same"
    return struct.pack(f'<{len(up)}H', *up)


def csum(b, skip=(), bits=32):
    c = 0
    for i, x in enumerate(b):
        if i not in skip: c = ((c << bits - 1 | c >> 1) + x) & (1 << bits) - 1
    return c


class Card:
    def __init__(self, mb):
        self.img = bytearray(random.Random(1).randbytes(1 << 20) * mb)              # whatever was on it before
        self.n = (len(self.img) // SS - HEAP) // (CS // SS); self.fat = [0] * (self.n + 2); self.fat[:2] = 0xFFFFFFF8, 0xFFFFFFFF; self.used = set(); self.next = 2; self.sums = []
        fl = ((self.n + 2) * 4 + SS - 1) // SS; assert FAT0 + fl <= HEAP; self.fl = fl
        self.bm = self.take((self.n + 7) // 8, True); up = upcase(); self.up = self.take(len(up), True); self.write(self.up, up); self.upn = up

    def take(self, size, whole):                            # clusters, next to each other or with gaps
        c = []
        while len(c) * CS < size:
            if self.next not in self.used: c.append(self.next); self.used.add(self.next)
            self.next += 1 if whole else 2
            if self.next >= self.n + 2: self.next = 3
        return c

    def chain(self, c):
        for a, b in zip(c, c[1:] + [0xFFFFFFFF]): self.fat[a] = b

    def write(self, c, b):
        for i, x in enumerate(c): put(self.img, HEAP * SS + (x - 2) * CS, b[i * CS:(i + 1) * CS])

    def entry(self, name, isdir, c, size, valid, whole):
        w = name.encode('utf-16-le'); n = len(w) // 2; h = csum(''.join(x.upper() if 'a' <= x <= 'z' else x for x in name).encode('utf-16-le'), bits=16)
        t = (2026 - 1980) << 25 | 12 << 21 | 24 << 16 | 18 << 11; e = struct.pack('<BBHHHIIIBBBBB7x', 0x85, 1 + (n + 14) // 15, 0, 0x10 if isdir else 0x20, 0, t, t, t, 0, 0, 0x80, 0x80, 0x80)
        e += struct.pack('<BBBBHHQIIQ', 0xC0, 3 if whole and c else 1, 0, n, h, 0, valid, 0, c[0] if c else 0, size)
        for i in range(0, n, 15): e += b'\xc1\x00' + w[i * 2:i * 2 + 30].ljust(30, b'\0')
        e = bytearray(e); struct.pack_into('<H', e, 2, csum(e, (2, 3), 16)); return bytes(e)

    def file(self, path, data, whole=True, valid=None, shown=None):
        c = self.take(len(data), whole); valid = len(data) if valid is None else valid
        if not whole: self.chain(c)
        self.write(c, data[:valid]); real = data[:valid] + bytes(len(data) - valid)
        self.sums.append((hashlib.sha256(real).hexdigest(), (path + '/' if path else '') + (shown or self.name))); return self.entry(self.name, False, c, len(data), valid, whole)

    def folder(self, name, entries, whole=False):
        b = b''.join(entries); size = max(1, -(-len(b) // CS)) * CS; c = self.take(size, whole)
        if not whole: self.chain(c)
        self.write(c, b.ljust(size, b'\0')); return self.entry(name, True, c, size, size, whole)

    def done(self, label, entries):
        up = self.upn; w = label.encode('utf-16-le'); b = struct.pack('<BB22s8x', 0x83, len(label), w) + struct.pack('<BB18xIQ', 0x81, 0, self.bm[0], (self.n + 7) // 8) + struct.pack('<B3xI12xIQ', 0x82, csum(up), self.up[0], len(up)) + b''.join(entries)
        root = self.take(-(-len(b) // CS) * CS + CS, False); self.chain(root); self.chain(self.bm); self.chain(self.up); self.write(root, b.ljust(len(root) * CS, b'\0'))
        m = bytearray((self.n + 7) // 8)
        for x in self.used: m[(x - 2) // 8] |= 1 << ((x - 2) & 7)
        self.write(self.bm, bytes(m).ljust(len(self.bm) * CS, b'\0')); put(self.img, FAT0 * SS, struct.pack(f'<{self.n + 2}I', *self.fat).ljust(self.fl * SS, b'\0'))
        s = bytearray(SS * 12); s[:11] = b'\xeb\x76\x90EXFAT   '; struct.pack_into('<QQIIIIIIHHBBBBB', s, 64, 0, len(self.img) // SS, FAT0, self.fl, HEAP, self.n, root[0], 0xB017CA4D, 0x100, 0, 9, 3, 1, 0x80, 100 * len(self.used) // self.n); s[510:512] = b'\x55\xaa'
        for k in range(1, 9): s[k * SS + 508:k * SS + 512] = b'\0\0\x55\xaa'
        s[11 * SS:] = struct.pack('<I', csum(s[:11 * SS], (106, 107, 112))) * (SS // 4); put(self.img, 0, s * 2)


def main():
    out, mb = sys.argv[1], int((sys.argv[2:] or ['24'])[0]); r = random.Random(7); k = Card(mb)
    def f(path, name, n, **a): k.name = name; return k.file(path, r.randbytes(n), **a)
    long_ = '\u65e5\u672c' * 45 + '.jpeg'                  # 275 bytes, and 255 is what fits
    cut = '\u65e5\u672c' * 41 + '\u65e5.jpeg'
    pics = [f('DCIM/100 Holiday', f'IMG_{i:04}.JPG', r.choice([0, 1, 4096, 30000, 200000]), whole=i % 3 != 0) for i in range(150)]
    root = [k.folder('DCIM', [k.folder('100 Holiday', pics)], True), f('', 'in pieces.bin', 3000000, whole=False), f('', 'in one.bin', 3000000), f('', 'half written.bin', 1000000, valid=123457), f('', long_, 5000, shown=cut), f('', 'Gr\u00fc\u00dfe \U0001F600.txt', 700), f('', 'empty', 0)]
    k.done('CAMERA', root); open(out, 'wb').write(k.img); open(out + '.sum', 'w').write(''.join(f'{a}  {b}\n' for a, b in k.sums))


main()
