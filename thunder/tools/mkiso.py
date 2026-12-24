#!/usr/bin/env python3
# One file that boots four ways: from a stick or a disc, on UEFI or an old BIOS.  mkiso.py OUT.iso KDIR LIVE.img [OUT-USB.iso]
# The USB edition is the same thing with one more word for the kernel: keep. That makes it remember everything on the stick it runs from.
# LBA 0 is an MBR for sticks, sector 16 starts an ISO 9660 disc, and both point at the same three blobs.
import os, shutil, struct, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../root/files/usr/lib/thunder')); import bootarea
S = 2048
def both(v, f): return struct.pack('<' + f, v) + struct.pack('>' + f, v)
def fat(files, mb=8):                    # FAT16, one-sector clusters, everything laid out in a row
    n = mb * 2048; nf = 64; root = 512; data = 1 + 2 * nf + root // 16; ft = [0xfff8, 0xffff]; body = bytearray()
    def put(b):
        c = len(ft); k = max(1, (len(b) + 511) // 512); ft.extend([c + i + 1 for i in range(k - 1)] + [0xffff]); body.extend(b.ljust(k * 512, b'\0')); return c
    def ent(nm, at, c, z): a, _, e = nm.partition('.') if nm.strip('.') else (nm, '', ''); return a.ljust(8).encode() + e.ljust(3).encode() + struct.pack('<B10sHHHI', at, b'', 0, 0x5b21, c, z)
    tree = {}
    for p, b in files.items():
        d = tree; *ds, f = p.upper().split('/')
        for x in ds: d = d.setdefault(x, {})
        d[f] = b
    def lay(d, up):
        c = put(bytes(512)) if up is not None else 0; es = [ent('.', 16, c, 0), ent('..', 16, up, 0)] if up is not None else [b'THUNDEREFI '[:11] + struct.pack('<B20s', 8, b'')]
        for k, v in d.items(): es.append(ent(k, 16, lay(v, c), 0) if isinstance(v, dict) else ent(k, 32, put(v), len(v)))
        if up is None: return b''.join(es)
        es = b''.join(es); assert len(es) <= 512; o = (c - 2) * 512; body[o:o + len(es)] = es; return c
    r = lay(tree, None); bs = b'\xeb\x3c\x90THUNDER ' + struct.pack('<HBHBHHBHHHII', 512, 1, 1, 2, root, n, 0xf8, nf, 63, 255, 0, 0) + struct.pack('<BBBI', 0x80, 0, 0x29, 0x54484e44) + b'THUNDEREFI FAT16   '
    f = struct.pack(f'<{len(ft)}H', *ft).ljust(nf * 512, b'\0'); return (bs.ljust(510, b'\0') + b'\x55\xaa' + f + f + r.ljust(root * 32, b'\0') + bytes(body)).ljust(n * 512, b'\0')
def rec(name, lba, size, d=0): n = name if isinstance(name, bytes) else name.encode(); r = both(lba, 'I') + both(size, 'I') + bytes(7) + bytes([2 if d else 0, 0, 0]) + both(1, 'H') + bytes([len(n)]) + n + (b'' if len(n) & 1 else b'\0'); return bytes([len(r) + 2, 0]) + r
def main(out, kd, live, usb=None):
    now = time.gmtime(); make(out, kd, live, 'live', now)
    if usb:
        if os.path.exists(usb): os.unlink(usb)
        if subprocess.run(['cp', '-c', out, usb], capture_output=True).returncode: shutil.copyfile(out, usb)      # -c: the Mac only stores what's different
        make(usb, kd, live, 'live keep', now, False)
def make(out, kd, live, cmd, now, all=True):
    r = lambda f: open(os.path.join(kd, f), 'rb').read(); kern = r('kernel.bin')
    stamp = time.strftime('%Y%m%d%H%M%S00', now).encode() + b'\0'
    readme = b"ThunderOS\r\n\r\nWrite this file to a USB stick as it is (Etcher, dd, or Rufus in DD mode) and boot from it.\r\nCopying the files off it onto a stick won't boot.\r\n"
    if 'keep' in cmd: readme += b"\r\nThis is the USB edition: the stick is the computer. Start any PC from it, and your files, apps and settings are there.\r\n"
    blobs = [('README.TXT;1', readme), ('BIOS.IMG;1', bootarea.area(r('stage2.bin'), kern, cmd)), ('EFI.IMG;1', fat({'EFI/BOOT/BOOTX64.EFI': r('BOOTX64.EFI'), 'thunder/kernel.bin': kern, 'thunder/cmdline': (cmd + '\n').encode(), 'thunder/made': stamp[:14]})), ('LIVE.IMG;1', None)]
    lsz = os.path.getsize(live); at = 24; pos = {}; es = []
    for n, b in blobs:
        z = lsz if b is None else len(b)
        if b is None: at = (at + 511) // 512 * 512
        pos[n] = at; es.append(rec(n, at, z)); at += (z + S - 1) // S
    total = at + 150; lb, le, ll = pos['BIOS.IMG;1'], pos['EFI.IMG;1'], pos['LIVE.IMG;1']
    root = rec(b'\0', 22, S, 1); rootdir = root + rec(b'\1', 22, S, 1) + b''.join(sorted(es, key=lambda e: e[33:]))
    pvd = b'\1CD001\1\0' + b'THUNDEROS'.ljust(32) + b'THUNDEROS'.ljust(32) + bytes(8) + both(total, 'I') + bytes(32) + both(1, 'H') + both(1, 'H') + both(S, 'H') + both(10, 'I') + struct.pack('<II', 20, 0) + struct.pack('>II', 21, 0) + rec(b'\0', 22, S, 1) + b'THUNDEROS'.ljust(128) + b' ' * (128 * 3 + 37 * 3) + stamp + stamp + b'0' * 16 + b'\0' + b'0' * 16 + b'\0' + b'\1\0'
    ptl = bytes([1, 0]) + struct.pack('<IH', 22, 1) + b'\0\0'; ptb = bytes([1, 0]) + struct.pack('>IH', 22, 1) + b'\0\0'
    val = bytearray(struct.pack('<BBH24sHBB', 1, 0, 0, b'ThunderOS', 0, 0x55, 0xaa)); val[28:30] = struct.pack('<H', -sum(struct.unpack('<16H', val)) & 0xffff)
    cat = bytes(val) + struct.pack('<BBHBBHI20s', 0x88, 0, 0, 0, 0, 4, 18 + 1, b'') + struct.pack('<BBH28s', 0x91, 0xef, 1, b'') + struct.pack('<BBHBBHI20s', 0x88, 0, 0, 0, 0, 16384, le, b'')
    part = lambda a, t, lba, n: struct.pack('<B3sB3sII', a, b'\xfe\xff\xff', t, b'\xfe\xff\xff', lba, n)
    mbr = bytearray(bootarea.stage1(r('stage1.bin'), lb * 4)); mbr[440:444] = struct.pack('<I', 0x54484e44); mbr[446:510] = part(0x80, 0x83, ll * 4, (lsz + 511) // 512) + part(0, 0xef, le * 4, 16384) + bytes(32)
    with open(out, 'wb' if all else 'r+b') as f:
        def w(s, b): f.seek(s * S); f.write(b)
        w(0, bytes(mbr)); w(16, pvd.ljust(S, b'\0')); w(17, (b'\0CD001\1' + b'EL TORITO SPECIFICATION'.ljust(64, b'\0') + struct.pack('<I', 18 + 5)).ljust(S, b'\0')); w(18, b'\xffCD001\1'.ljust(S, b'\0')); w(19, bootarea.stage1(r('stagecd.bin'), lb * 4)); w(20, ptl.ljust(S, b'\0')); w(21, ptb.ljust(S, b'\0')); w(22, rootdir.ljust(S, b'\0')); w(23, cat.ljust(S, b'\0'))
        for n, b in blobs:
            if b is not None: w(pos[n], b)
        f.seek(ll * S)
        with open(live, 'rb') as l:
            while all and (x := l.read(1 << 22)): f.write(x)
        f.truncate(total * S)
    print(f'{out}: {total * S >> 20} MB')
if __name__ == '__main__': main(*sys.argv[1:5])
