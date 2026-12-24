# Where ThunderOS starts from, for the installer, the updater and mkiso.py.
import os, re, struct, subprocess
def area(stage2, kernel, cmdline):
    # on an old PC: stage 2, a header, the kernel, one after the other
    if len(stage2) > 16384: raise SystemExit('stage 2 is too big')
    k = kernel + bytes(-len(kernel) % 2048); n = len(k) // 512; at = 36
    h = struct.pack('<8sIIIIII', b'BOLTBHDR', 2, at, n, len(kernel), 0, sum(struct.unpack(f'<{len(k) // 4}I', k)) & 0xffffffff); h += struct.pack('<I', sum(h) & 0xffffffff)
    c = cmdline.encode()
    if len(c) > 250: raise SystemExit('the command line is too long')
    return stage2.ljust(16384, b'\0') + (h.ljust(64, b'\0') + c).ljust(2048, b'\0') + k
def stage1(code, lba): return code[:0x1b0] + struct.pack('<Q', lba) + code[0x1b8:]

# On a newer one: files on a small FAT partition, which mtools can reach without mounting it
def dos(*a, ok=False):
    r = subprocess.run(a, stdin=subprocess.DEVNULL, capture_output=True, env={**os.environ, 'MTOOLS_SKIP_CHECK': '1'})
    if ok and r.returncode: raise RuntimeError(f"{a[0]}: {r.stderr.decode('utf8', 'replace').strip()[-200:] or r.returncode}")
    return r
def fatput(esp, src, to): dos('mcopy', '-o', '-i', esp, src, '::' + to, ok=True)
def fattext(esp, to, s):
    f = '/run/thunder-fat'
    with open(f, 'w') as o: o.write(s)
    fatput(esp, f, to); os.unlink(f)
def fatget(esp, p): r = dos('mtype', '-i', esp, '::' + p); return None if r.returncode else r.stdout
def fathas(esp, p): return not dos('mdir', '-b', '-i', esp, '::' + p).returncode
def fatdrop(esp, *p): dos('mdel', '-i', esp, *('::' + x for x in p))
def fatfree(esp): m = re.search(rb'([\d ]+) bytes free', dos('mdir', '-i', esp, '::').stdout); return int(m[1].replace(b' ', b'')) if m else 0
def home():
    # the one this ThunderOS came from, or nothing if it started some other way
    me = re.search(r'root=UUID=(\S+)', open('/proc/cmdline').read())
    for p in sorted(os.listdir('/sys/class/block')) if me else ():
        try: b = open(f'/dev/{p}', 'rb').read(96)
        except OSError: continue
        if (b[82:85] == b'FAT' or b[54:57] == b'FAT') and me[1].encode() in (fatget(f'/dev/{p}', 'thunder/cmdline') or b''): return f'/dev/{p}'
def fixed():
    # the partition an old PC reads, if this disk has one of ours
    r = next((l.split()[0] for l in open('/proc/mounts') if l.split()[1] == '/' and l.startswith('/dev/')), ''); d = re.sub(r'(?<=\d)p\d+$|(?<=[a-z])\d+$', '', r)
    if not r or d == r: return None
    p = d + ('p1' if d[-1].isdigit() else '1')
    try:
        with open(p, 'rb') as f: f.seek(16384); return p if f.read(8) == b'BOLTBHDR' else None
    except OSError: return None
