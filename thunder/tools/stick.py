#!/usr/bin/env python3
# A USB stick with ThunderOS next to something else, looked after from a Mac. Works on image files too, which is how it gets tested.
#   stick.py look DEV              what's on it
#   stick.py save DEV DIR          copies of everything this script could ever change
#   stick.py add DEV [GB]          a normal drive called THUNDEROS in the free space at the end, for the ISO and for reports
#   stick.py iso DEV FILE.iso      put this version on that drive
#   stick.py loader DEV BOOTX64.EFI ['live report']   a newer loader for the ThunderOS that's there already, and the words it starts with
#   stick.py sum DEV N             checksum of partition N, to prove it wasn't touched
import hashlib, os, struct, sys, time, uuid, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
S = 512; DATA = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7'); EFI = uuid.UUID('C12A7328-F81F-11D2-BA4B-00A0C93EC93B')

class Dev:                               # reads and writes in whole sectors, because raw devices insist
    def __init__(s, p, wr=False): s.f = os.open(p, os.O_RDWR if wr else os.O_RDONLY); s.p = p; s.wr = wr; s.n = size(s.f, p)
    def rd(s, at, n):
        a = at // S * S; z = (at + n + S - 1) // S * S; b = bytearray()
        while len(b) < z - a:
            c = os.pread(s.f, min(1 << 22, z - a - len(b)), a + len(b))
            if not c: raise SystemExit(f'{s.p} ends at {a + len(b)}')
            b += c
        return bytes(b[at - a:at - a + n])
    def wr_(s, at, b):
        assert s.wr; a = at // S * S; z = (at + len(b) + S - 1) // S * S
        if a != at or z != at + len(b): t = bytearray(s.rd(a, z - a)); t[at - a:at - a + len(b)] = b; b = bytes(t)
        for o in range(0, len(b), 1 << 22):
            c = b[o:o + (1 << 22)]
            if os.pwrite(s.f, c, a + o) != len(c): raise SystemExit('a write came out short')
    def sync(s): os.fsync(s.f)
def size(f, p):
    if not p.startswith('/dev/'): return os.fstat(f).st_size
    import fcntl; n = struct.unpack('Q', fcntl.ioctl(f, 0x40086419, bytes(8)))[0]; b = struct.unpack('I', fcntl.ioctl(f, 0x40046418, bytes(4)))[0]; return n * b

class Gpt:
    def __init__(s, d):
        s.d = d; s.h = d.rd(S, 92)
        if s.h[:8] != b'EFI PART': raise SystemExit("This stick has no GUID partition table, so I don't know my way around it.")
        s.alt, s.first, s.last = struct.unpack('<QQQ', s.h[32:56]); s.at, s.n, s.sz, crc = struct.unpack('<QIII', s.h[72:92]); s.e = bytearray(d.rd(s.at * S, s.n * s.sz)); h = bytearray(s.h); h[16:20] = bytes(4)
        if zlib.crc32(h) != struct.unpack('<I', s.h[16:20])[0] or zlib.crc32(s.e) != crc: raise SystemExit("The partition table's checksum is wrong. Not touching that.")
        s.b = d.rd(s.alt * S, 92)
        if s.b[:8] != b'EFI PART' or s.b[88:92] != s.h[88:92]: raise SystemExit("The two copies of the partition table don't agree. Not touching that.")
    def parts(s):
        o = []
        for i in range(s.n):
            e = s.e[i * s.sz:(i + 1) * s.sz]
            if any(e[:16]): a, z, at = struct.unpack('<QQQ', e[32:56]); o.append((i + 1, uuid.UUID(bytes_le=bytes(e[:16])), a, z - a + 1, at, e[56:].decode('utf-16le').split('\0')[0]))
        return o
    def named(s, *n): return next((p for p in s.parts() if p[5] in n), None)
    def add(s, a, z, name):
        i = next(i for i in range(s.n) if not any(s.e[i * s.sz:(i + 1) * s.sz])); assert s.first <= a <= z <= s.last
        for p in s.parts(): assert z < p[2] or a > p[2] + p[3] - 1, 'that overlaps something'
        s.e[i * s.sz:(i + 1) * s.sz] = (DATA.bytes_le + uuid.uuid4().bytes_le + struct.pack('<QQQ', a, z, 0) + name.encode('utf-16le').ljust(72, b'\0')).ljust(s.sz, b'\0'); return i + 1
    def save(s):                         # the spare copy first, so there's a good one at every moment
        c = struct.pack('<I', zlib.crc32(s.e))
        for h, lba in ((s.b, s.alt), (s.h, 1)):
            h = bytearray(h); h[88:92] = c; h[16:20] = bytes(4); h[16:20] = struct.pack('<I', zlib.crc32(h)); s.d.wr_(struct.unpack('<Q', h[72:80])[0] * S, bytes(s.e)); s.d.wr_(lba * S, bytes(h)); s.d.sync()

class Fat:                               # just enough of FAT16 and FAT32 to read a volume, and to put one long file on it
    def __init__(s, d, at):
        s.d, s.at = d, at; b = d.rd(at, 512); s.bs = b; ss, sc, res, nf, rn, t16 = struct.unpack('<HBHBHH', b[11:21]); f16 = struct.unpack('<H', b[22:24])[0]; s.ok = b[510:] == b'\x55\xaa' and ss == 512 and sc and nf
        if not s.ok: return
        s.fz = (f16 or struct.unpack('<I', b[36:40])[0]) * S; tot = t16 or struct.unpack('<I', b[32:36])[0]; s.nf = nf; s.cs = sc * S; s.fat = at + res * S; s.root = s.fat + nf * s.fz; s.rz = rn * 32; s.data = s.root + s.rz; s.n = (at + tot * S - s.data) // s.cs; s.w = 32 if s.n >= 65525 else 16; s.rc = struct.unpack('<I', b[44:48])[0] if s.w == 32 else 0
        s.t = memoryview(bytearray(d.rd(s.fat, s.fz))).cast('I' if s.w == 32 else 'H'); s.label = b[71:82] if s.w == 32 else b[43:54]
    def chain(s, c):
        o = []; end = 0x0ffffff7 if s.w == 32 else 0xfff7
        while 2 <= c < end and len(o) < s.n: o.append(c); c = s.t[c] & 0x0fffffff
        return o
    def read(s, c, n=None): b = b''.join(s.d.rd(s.data + (a - 2) * s.cs, s.cs) for a in s.chain(c)); return b if n is None else b[:n]
    def dirb(s, c): return s.read(c) if c else s.d.rd(s.root, s.rz)
    def ls(s, c=None):                   # name, attributes, first cluster, size
        b = s.dirb(s.rc if c is None else c); lf = ''; o = []
        for i in range(0, len(b), 32):
            e = b[i:i + 32]
            if e[0] == 0: break
            if e[0] == 0xe5: lf = ''; continue
            if e[11] == 15: lf = (e[1:11] + e[14:26] + e[28:32]).decode('utf-16le', 'replace').split('\0')[0].rstrip('\uffff') + lf; continue
            if e[11] & 8: lf = ''; continue
            n = lf or (e[:8].decode('latin1').rstrip() + ('.' + e[8:11].decode('latin1').rstrip() if e[8:11].strip() else '')); lf = ''
            if n.strip(' .'): o.append((n, e[11], struct.unpack('<H', e[20:22])[0] << 16 | struct.unpack('<H', e[26:28])[0], struct.unpack('<I', e[28:32])[0]))
        return o
    def walk(s, c=None, p=''):
        for n, a, k, z in s.ls(c):
            if a & 16: yield p + n + '/', None; yield from s.walk(k, p + n + '/')
            else: yield p + n, (k, z)

def dos(): t = time.localtime(); return struct.pack('<HH', t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec // 2, (t.tm_year - 1980) << 9 | t.tm_mon << 5 | t.tm_mday)
def short(n11, attr, c, z): t = dos(); return n11 + bytes([attr, 0, 0]) + t + t[2:] + struct.pack('<H', c >> 16) + t + struct.pack('<HI', c & 0xffff, z)
def long(name, n11):                     # the long name goes in front of the short one, backwards
    k = 0
    for x in n11: k = ((k >> 1) + (k << 7) + x) & 255
    w = [ord(c) for c in name] + [0]; w += [0xffff] * (-len(w) % 13) if len(name) % 13 else []; w = w[:len(name)] if len(name) % 13 == 0 else w; o = []
    for i in range(0, len(w), 13):
        q = struct.pack('<13H', *w[i:i + 13]); o.append(bytes([i // 13 + 1 | (64 if i + 13 >= len(w) else 0)]) + q[:10] + bytes([15, 0, k]) + q[10:22] + bytes(2) + q[22:])
    return b''.join(reversed(o))
def format32(d, at, n, label):           # at, n in sectors. Files start on a whole megabyte, sticks like that
    sc = 64; res = 32; fz = (n // sc + 2) * 4 // S + 8; data = (at + res + 2 * fz + 2047) // 2048 * 2048; res = data - at - 2 * fz; ncl = (n - (data - at)) // sc; assert ncl >= 65525, 'too small for FAT32'; assert fz * 128 >= ncl + 2
    b = b'\xeb\x58\x90MSWIN4.1' + struct.pack('<HBHBHHBHHHII', S, sc, res, 2, 0, 0, 0xf8, 0, 63, 255, at, n) + struct.pack('<IHHIHH12sBBBI', fz, 0, 0, 2, 1, 6, bytes(12), 0x80, 0, 0x29, int(time.time()) & 0xffffffff) + label.ljust(11).encode() + b'FAT32   '; b = b.ljust(510, b'\0') + b'\x55\xaa'
    fi = b'RRaA' + bytes(480) + b'rrAa' + struct.pack('<II', ncl - 1, 3) + bytes(12) + b'\0\0\x55\xaa'
    d.wr_(at * S, bytes(res * S)); d.wr_((at + res) * S, bytes(2 * fz * S)); d.wr_(data * S, short(label.ljust(11).encode(), 8, 0, 0).ljust(sc * S, b'\0'))
    for f in range(2): d.wr_((at + res + f * fz) * S, struct.pack('<III', 0x0ffffff8, 0x0fffffff, 0x0fffffff).ljust(S, b'\0'))
    for o in (0, 6): d.wr_((at + o) * S, b); d.wr_((at + o + 1) * S, fi)
def put(d, at, name, n11, src, attr=32, what=None):          # one new file (or an empty folder) in the root of a FAT32 volume, in one piece
    v = Fat(d, at * S); assert v.ok and v.w == 32; z = 0 if src is None else os.path.getsize(src); need = max(1, (z + v.cs - 1) // v.cs); run = 0; c0 = 0
    for i in range(2, v.n + 2):
        run = run + 1 if not v.t[i] & 0x0fffffff else 0
        if run == need: c0 = i - need + 1; break
    if not c0: raise SystemExit('not enough room on the stick for that')
    if src is None: t = short(b'.'.ljust(11), 16, c0, 0) + short(b'..'.ljust(11), 16, 0, 0); d.wr_(v.data + (c0 - 2) * v.cs, t.ljust(v.cs, b'\0'))
    else:
        t0 = time.time(); done = 0
        with open(src, 'rb') as f:
            while (b := f.read(1 << 22)):
                d.wr_(v.data + (c0 - 2) * v.cs + done, b.ljust((len(b) + S - 1) // S * S, b'\0')); done += len(b)
                if what and sys.stdout.isatty(): print(f'\r{what}: {done * 100 // z}%', end='', flush=True)
        d.sync(); print(f'\r{what}: {z >> 20} MB, {z / 1048576 / max(.01, time.time() - t0):.0f} MB/s')
    for i in range(need): v.t[c0 + i] = c0 + i + 1 if i < need - 1 else 0x0fffffff
    a, b = c0 * 4 // S * S, (c0 + need) * 4 + S; b = min(b // S * S, v.fz)
    for f in range(v.nf): d.wr_(v.fat + f * v.fz + a, bytes(v.t.cast('B')[a:b]))
    e = (long(name, n11) if n11.strip() != name.encode() else b'') + short(n11, attr, c0, 0 if src is None else z); rb = v.dirb(v.rc); k = len(e) // 32; free = next(i for i in range(0, len(rb), 32) if all(rb[i + j * 32:i + j * 32 + 1] in (b'\0', b'\xe5') for j in range(k)))
    assert free + len(e) <= v.cs, 'the root folder is full'; d.wr_(v.data + (v.rc - 2) * v.cs + free, e); tally(d, at); d.sync(); return c0
def tally(d, at):                        # how much is free, where systems look first
    v = Fat(d, at * S); fr = [i for i in range(2, v.n + 2) if not v.t[i] & 0x0fffffff]
    for o in (1, 7): d.wr_((at + o) * S + 488, struct.pack('<II', len(fr), fr[0] if fr else 2))
def drop(d, at, name):                   # make a file go away
    v = Fat(d, at * S); rb = bytearray(v.dirb(v.rc)); st = None
    for i in range(0, len(rb), 32):
        if rb[i] == 0: break
        if rb[i] == 0xe5: st = None; continue
        if rb[i + 11] == 15: st = i if st is None else st; continue
        c = struct.unpack('<H', rb[i + 20:i + 22])[0] << 16 | struct.unpack('<H', rb[i + 26:i + 28])[0]
        if any(n == name and k == c for n, a, k, z in v.ls()) and not rb[i + 11] & 24:
            for j in range(st if st is not None else i, i + 32, 32): rb[j] = 0xe5
            d.wr_(v.data + (v.rc - 2) * v.cs, bytes(rb[:v.cs]))
            for q in v.chain(c): v.t[q] = 0
            for f in range(v.nf): d.wr_(v.fat + f * v.fz, bytes(v.t.cast('B')))
            tally(d, at); d.sync(); return True
        st = None
    return False

def made(iso):
    with open(iso, 'rb') as f: f.seek(32768); b = f.read(2048)
    if b[1:6] != b'CD001' or os.path.getsize(iso) < struct.unpack('<I', b[80:84])[0] * 2048: raise SystemExit(f"{iso} isn't a whole ThunderOS ISO")
    return b[813:827].decode()
def look(d):
    g = Gpt(d); print(f'{d.p}: {d.n / 1e9:.1f} GB'); end = 0
    for i, t, a, n, at, name in g.parts():
        if a - end > 4096: print(f'      free: {(a - end) * S / 1e9:.1f} GB')
        v = Fat(d, a * S); m = d.rd(a * S, 2048); k = 'FAT ' + v.label.decode('latin1').strip() if v.ok else 'ThunderOS, packed' if m[:8] == b'THUNLIVE' else 'ext' if m[1080:1082] == b'\x53\xef' else 'LUKS' if m[:4] == b'LUKS' else 'nothing I know' if any(m) else 'empty'
        print(f'  {i:2}  {name:20} {n * S / 1e9:6.1f} GB  {k}  (sector {a}, flags {at:x})'); end = a + n
    if g.last - end > 4096: print(f'      free: {(g.last - end) * S / 1e9:.1f} GB')
def ours(g):
    p = g.named('THUNDEROS')
    if not p: raise SystemExit("There's no THUNDEROS drive on this stick yet (stick.py add)")
    return p
def main(cmd, dev, *a):
    wr = cmd in ('add', 'iso', 'loader'); d = Dev(dev, wr)
    if cmd == 'look': look(d)
    elif cmd == 'files':
        g = Gpt(d); p = g.parts()[int(a[0]) - 1]; v = Fat(d, p[2] * S)
        for n, x in v.walk(): print(f'{x[1] if x else "":>12}  {n}')
    elif cmd == 'cat':
        g = Gpt(d); p = next(p for p in g.parts() if p[0] == int(a[0])); v = Fat(d, p[2] * S); x = next(x for n, x in v.walk() if n.lower() == a[1].lower()); sys.stdout.buffer.write(v.read(*x))
    elif cmd == 'sum':
        g = Gpt(d); p = next(p for p in g.parts() if p[0] == int(a[0])); h = hashlib.sha256(); at, z = p[2] * S, (p[2] + p[3]) * S
        while at < z: b = d.rd(at, min(1 << 22, z - at)); h.update(b); at += len(b)
        print(h.hexdigest())
    elif cmd == 'save':
        g = Gpt(d); o = a[0]; os.makedirs(o, exist_ok=True); w = lambda n, b: open(os.path.join(o, n), 'wb').write(b); w('front.bin', d.rd(0, 34 * S)); t = (g.alt - 32) * S; w('back.bin', d.rd(t, d.n - t)); print('partition table, both copies')
        for i, t, x, n, at, name in g.parts():
            if n * S > 1 << 30 or name == 'Tails': k = min(n * S, 1 << 20); w(f'part{i}-start.bin', d.rd(x * S, k)); print(f'{name}: the first MB'); continue
            with open(os.path.join(o, f'part{i}.bin'), 'wb') as f:
                for q in range(0, n * S, 1 << 22): f.write(d.rd(x * S + q, min(1 << 22, n * S - q)))
            print(f'{name}: all of it')
    elif cmd == 'add':
        g = Gpt(d)
        if g.named('THUNDEROS'): print('It has one already'); return
        end = max(p[2] + p[3] for p in g.parts()); st = (end + 2047) // 2048 * 2048; n = (g.last + 1 - st) // 2048 * 2048; n = min(n, int(float(a[0]) * 1e9) // S // 2048 * 2048) if a else n
        if n * S < 3 << 30: raise SystemExit('not enough free space at the end of this stick')
        format32(d, st, n, 'THUNDEROS'); put(d, st, 'Reports', b'REPORTS    ', None, 16); i = g.add(st, st + n - 1, 'THUNDEROS'); g.save(); print(f'Partition {i}: THUNDEROS, {n * S / 1e9:.1f} GB')
    elif cmd == 'iso':
        g = Gpt(d); p = ours(g); new = made(a[0]); v = Fat(d, p[2] * S); old = [n for n, at, c, z in v.ls() if n.lower().startswith('thunderos') and n.lower().endswith('.iso')]
        for n in old: drop(d, p[2], n)
        put(d, p[2], 'thunderos.iso', b'THUNDE~1ISO', a[0], what=f'ThunderOS from {new[:4]}-{new[4:6]}-{new[6:8]} {new[8:10]}:{new[10:12]} UTC'); v = Fat(d, p[2] * S); c, z = next((c, z) for n, at, c, z in v.ls() if n == 'thunderos.iso'); at = v.data + (c - 2) * v.cs; bad = 0
        with open(a[0], 'rb') as f:
            for o in range(0, z, 1 << 22): bad |= f.read(1 << 22) != d.rd(at + o, min(1 << 22, z - o))
        if bad: raise SystemExit("What's on the stick isn't what I wrote. This stick may be dying.")
        print('Read back, every byte is right')
    elif cmd == 'loader':
        import mkiso; g = Gpt(d); p = g.named('ThunderOS boot'); v = Fat(d, p[2] * S)
        if not v.ok or v.label.strip() != b'THUNDEREFI': raise SystemExit("That isn't ThunderOS's boot partition")
        fs = {n: v.read(*x) for n, x in v.walk() if x}; k = next(n for n in fs if n.upper() == 'EFI/BOOT/BOOTX64.EFI'); fs[k] = open(a[0], 'rb').read()
        if len(a) > 1: fs[next(n for n in fs if n.upper() == 'THUNDER/CMDLINE')] = a[1].encode() + b'\n'
        assert mkiso.fat(fs)[39:43] == v.bs[39:43], 'another menu finds this partition by its number, and that would change'; b = mkiso.fat(fs); assert len(b) <= p[3] * S, 'too big'
        d.wr_(p[2] * S, b); d.sync(); v = Fat(d, p[2] * S); assert {n.upper(): v.read(*x) for n, x in v.walk() if x} == {n.upper(): x for n, x in fs.items()}, 'it reads back wrong'; print('Loader updated, ' + ', '.join(sorted(fs)) + ' kept')
if __name__ == '__main__':
    if len(sys.argv) < 3: raise SystemExit(open(__file__).read().split('import')[0].replace('#', ''))
    main(*sys.argv[1:])
