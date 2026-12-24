#!/usr/bin/env python3
# A disk that looks like a PC with Windows on it, to practise installing next to it.
#   windisk.py FILE [bitlocker]    makes one: what Windows 11 sets up, 30 GB of it, then 20 GB nobody uses, then its rescue partition
#   windisk.py FILE check          is everything that was there still there, bit for bit? In the start partition only its own files count
import hashlib, json, os, random, struct, subprocess, sys, uuid, zlib
S = 512; M = 1 << 20; G = 1 << 30; HERE = os.path.dirname(os.path.abspath(__file__))
KINDS = {'esp': 'C12A7328-F81F-11D2-BA4B-00A0C93EC93B', 'msr': 'E3C9E316-0B5C-4DB8-817D-F92DF00215AE', 'data': 'EBD0A0A2-B9E5-4433-87C0-68B6B72699C7', 'help': 'DE94BBA4-06D1-4D40-A16A-BFD50179D6AC'}
PARTS = [('EFI system partition', 'esp', M, 100 * M, 1 << 63), ('Microsoft reserved partition', 'msr', 101 * M, 16 * M, 1 << 63), ('Basic data partition', 'data', 117 * M, 30 * G - 117 * M, 0), ('', 'help', 50 * G - 700 * M, 699 * M, 1 << 63 | 1)]
def fake():                              # stands in for the Windows boot manager: says so on the serial port, and stays
    o = os.path.join(os.environ.get('TH_OUT', 'build/thunder'), 'fakewin.efi'); c = os.path.join(HERE, 'fakewin.c')
    if not os.path.exists(o) or os.path.getmtime(o) < os.path.getmtime(c):
        e = dict(os.environ, PATH=os.path.join(HERE, '../../build/.tools/env/bin') + ':' + os.environ['PATH'])
        subprocess.run(['clang', '--target=x86_64-unknown-windows', '-ffreestanding', '-fno-stack-protector', '-fshort-wchar', '-mno-red-zone', '-O2', '-c', c, '-o', o + '.o'], check=True, env=e); subprocess.run(['lld-link', '-subsystem:efi_application', '-entry:efi_main', '-out:' + o, o + '.o'], check=True, env=e)
    return open(o, 'rb').read()
def fat32(files, size):
    # clusters of 1 KB, the way Windows formats these
    n = size // S; res = 32; cs = 2; nf = (n // cs * 4 + S - 1) // S; ft = [0x0ffffff8, 0x0fffffff]; body = bytearray(); C = cs * S
    def put(b): c = len(ft); k = max(1, (len(b) + C - 1) // C); ft.extend([c + i + 1 for i in range(k - 1)] + [0x0fffffff]); body.extend(b.ljust(k * C, b'\0')); return c
    def ent(nm, at, c, z):
        a, _, e = nm.partition('.') if nm.strip('.') else (nm, '', ''); long = b''; a, e = a.upper(), e.upper()
        if nm.strip('.') and (len(a) > 8 or nm != nm.upper()):
            if len(a) > 8: a = a[:6] + '~1'
            k = 0
            for x in (a.ljust(8) + e.ljust(3)).encode(): k = ((k & 1) << 7 | k >> 1) + x & 255
            u = (nm + '\0').encode('utf-16le'); u = u.ljust(-(-len(u) // 26) * 26, b'\xff'); n = len(u) // 26
            for i in range(n, 0, -1): q = u[i * 26 - 26:i * 26]; long += bytes([i | (64 if i == n else 0)]) + q[:10] + bytes([15, 0, k]) + q[10:22] + b'\0\0' + q[22:]
        return long + struct.pack('<8s3sB8xHHHHI', a.ljust(8).encode(), e.ljust(3).encode(), at, c >> 16, 0, 0x5b21, c & 0xffff, z)
    tree = {}
    for p, b in files.items():
        d = tree; *ds, f = p.split('/')
        for x in ds: d = d.setdefault(x, {})
        d[f] = b
    def lay(d, up):
        c = put(bytes(C)); es = [] if up is None else [ent('.', 16, c, 0), ent('..', 16, 0 if up == 2 else up, 0)]
        for k, v in d.items(): es.append(ent(k, 16, lay(v, c), 0) if isinstance(v, dict) else ent(k, 32, put(v), len(v)))
        b = b''.join(es); assert len(b) <= C; o = (c - 2) * C; body[o:o + len(b)] = b; return c
    lay(tree, None); bs = b'\xeb\x58\x90MSDOS5.0' + struct.pack('<HBHBHHBHHHIIIHHIHH12xBBBI', S, cs, res, 2, 0, 0, 0xf8, 0, 63, 255, 2048, n, nf, 0, 0, 2, 1, 6, 0x80, 0, 0x29, 0x5c1a77e5) + b'NO NAME    FAT32   '
    bs = bs.ljust(510, b'\0') + b'\x55\xaa'; info = struct.pack('<I480xIII12xI', 0x41615252, 0x61417272, n // cs - len(ft), len(ft), 0xaa550000); f = struct.pack(f'<{len(ft)}I', *ft).ljust(nf * S, b'\0')
    return bs + info + bytes(4 * S) + bs + info + bytes((res - 8) * S) + f + f + bytes(body)
def ntfs(size, bit): b = bytearray(S); b[:3] = b'\xeb\x52\x90'; b[3:11] = b'-FVE-FS-' if bit else b'NTFS    '; struct.pack_into('<HB', b, 11, S, 8); struct.pack_into('<Q', b, 40, size // S - 1); b[510:] = b'\x55\xaa'; return bytes(b)
def entries(f): f.seek(S); h = f.read(92); at, n, z = struct.unpack('<QII', h[72:88]); f.seek(at * S); b = f.read(n * z); return h, [b[i * z:(i + 1) * z] for i in range(n)]
def marks(f):                            # a few hundred pieces all over it, and the edges
    r = random.Random(7); o = {}
    for i, (nm, k, a, z, _) in enumerate(PARTS):
        if k == 'esp': continue
        for at in [0, z - 65536] + sorted(r.randrange(z // 65536) * 65536 for _ in range(120)): f.seek(a + at); o[f'{i + 1}:{at}'] = hashlib.sha256(f.read(65536)).hexdigest()
    return o
FILES = lambda: {'EFI/Microsoft/Boot/bootmgfw.efi': fake(), 'EFI/Microsoft/Boot/BCD': bytes(range(256)) * 100, 'EFI/Boot/bootx64.efi': fake()}
def make(p, bit=False):
    n = 50 * G; r = random.Random(1)
    if os.path.exists(p): os.unlink(p)
    with open(p, 'wb') as f:
        f.truncate(n); mbr = bytearray(S); mbr[446:462] = struct.pack('<B3sB3sII', 0, b'\0\2\0', 0xee, b'\xff\xff\xff', 1, 0xffffffff); mbr[510:] = b'\x55\xaa'; f.write(mbr)
        t = bytearray(128 * 128)
        for i, (nm, k, a, z, fl) in enumerate(PARTS): t[i * 128:(i + 1) * 128] = uuid.UUID(KINDS[k]).bytes_le + uuid.UUID(int=r.getrandbits(128)).bytes_le + struct.pack('<QQQ', a // S, (a + z) // S - 1, fl) + nm.encode('utf-16le').ljust(72, b'\0')
        last = n // S - 1; did = uuid.UUID(int=r.getrandbits(128)).bytes_le
        def head(me, other, at): h = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, me, other, 34, last - 33, did, at, 128, 128, zlib.crc32(t))); h[16:20] = struct.pack('<I', zlib.crc32(h)); return bytes(h)
        f.seek(S); f.write(head(1, last, 2)); f.seek(2 * S); f.write(t); f.seek((last - 32) * S); f.write(t); f.seek(last * S); f.write(head(last, 1, last - 32))
        for nm, k, a, z, _ in PARTS:
            f.seek(a)
            if k == 'esp': f.write(fat32(FILES(), z)); continue
            if k == 'msr': continue
            f.write(ntfs(z, bit and k == 'data'))
            for at in [z - 65536] + [r.randrange(1, z // 65536) * 65536 for _ in range(200)]: f.seek(a + at); f.write(r.randbytes(65536))
    with open(p, 'rb') as f: h, e = entries(f); json.dump({'disk': h[56:72].hex(), 'parts': [x.hex() for x in e[:4]], 'marks': marks(f)}, open(p + '.json', 'w'))
def check(p):
    w = json.load(open(p + '.json')); bad = []; sys.path.insert(0, HERE); import stick
    with open(p, 'rb') as f:
        h, e = entries(f)
        if h[56:72].hex() != w['disk']: bad.append("the disk's own number changed")
        for i, x in enumerate(w['parts']):
            if e[i].hex() != x: bad.append(f'partition {i + 1} changed in the table')
        m = marks(f); bad += [f'something wrote over partition {k}' for k in m if m[k] != w['marks'][k]][:5]
    d = stick.Dev(p); v = stick.Fat(d, PARTS[0][2]); have = {n.lower(): at for n, at in v.walk() if at}
    for n, b in FILES().items():
        g = have.get(n.lower())
        if not g or v.read(g[0], g[1]) != b: bad.append(f'{n} is not what it was')
    stick.Gpt(d); print('\n'.join('BAD ' + b for b in bad) or f'windows is untouched, {len(m)} places looked at, and the start partition has {", ".join(sorted(n for n in have if n not in {x.lower() for x in FILES()})) or "nothing new"}'); return not bad
if __name__ == '__main__': sys.exit(0 if (check(sys.argv[1]) if sys.argv[2:] == ['check'] else make(sys.argv[1], 'bitlocker' in sys.argv) or True) else 1)
