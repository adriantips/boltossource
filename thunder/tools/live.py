#!/usr/bin/env python3
# A guest that stays up, driven from outside.
#   live.py up [--iso usb|cd|none [--disk img] [--bus nvme]] [--uefi [--same]] [-r img] [-m 3G] [-n 4] [-c cmdline] [--rw] [--slow] [-s 1280x800] [--usbhid] [-q 'qemu args']     live.py down
#   --rw keeps what gets written, --slow makes the stick a cheap one, and live.py cut pulls the plug.
#   live.py sh 'command' [secs]    shot out.png    click x y [right|double]    move x y    drag x y x2 y2    key ctrl-alt-t    type 'text'    dump
# Several can be chained with a lone '+', and --tag NAME (first) picks which guest.
import json, os, re, socket, subprocess, sys, time
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..')); D = os.environ.get('TH_OUT', 'build/thunder')
a = sys.argv[1:]; tag = 'live'; W = H = 0
if a and a[0] == '--tag': tag = a[1]; a = a[2:]
P = f'{D}/{tag}'
def opt(l, k, d=None): return l[l.index(k) + 1] if k in l else d
def up(l):
    down(quiet=1); w, h = opt(l, '-s', '1280x800').split('x'); open(P + '.size', 'w').write(f'{w} {h}')
    q = [os.environ.get('QEMU', 'build/.tools/qemu/bin/qemu-system-x86_64'), '-L', 'build/.tools/qemu/share/qemu', '-machine', 'q35', '-cpu', 'max,la57=off,pks=off,pku=off', '-accel', 'tcg,thread=multi,tb-size=1024', '-m', opt(l, '-m', '3G'), '-smp', opt(l, '-n', '4'), '-display', 'none', '-no-reboot',
         '-chardev', f'socket,id=s,path={P}.ser,server=on,wait=off,logfile={P}.log', '-serial', 'chardev:s', '-monitor', f'unix:{P}.mon,server,nowait', '-qmp', f'unix:{P}.qmp,server,nowait', '-vga', 'none', '-device', f'{os.environ["GPU"]}' if 'GPU' in os.environ else f'VGA,xres={w},yres={h},vgamem_mb=32', *(['-device', os.environ.get('XHCI', 'qemu-xhci') + ',id=hid', '-device', 'usb-kbd,bus=hid.0', '-device', 'usb-mouse,bus=hid.0'] if '--usbhid' in l else ['-device', 'virtio-keyboard-pci', '-device', 'virtio-tablet-pci']), '-nic', os.environ.get('NIC', 'user,model=virtio-net-pci')] + opt(l, '-q', '').split()
    if '--uefi' in l: q += ['-drive', f'if=pflash,format=raw,readonly=on,file=build/.tools/qemu/share/qemu/edk2-x86_64-code.fd', '-drive', f'if=pflash,format=raw,file={P}.vars']; '--same' in l or __import__('shutil').copy('build/.tools/qemu/share/qemu/edk2-i386-vars.fd', P + '.vars')
    if '--iso' in l:          # how: usb, cd (SATA) or none; --disk FILE adds somewhere to install to
        how = opt(l, '--iso'); i = opt(l, '-i', D + '/thunderos.iso'); q += ['-fw_cfg', f'name=opt/thunder,string={opt(l, "-c", "shell=ttyS0")}']
        if how == 'usb': q += ['-device', 'qemu-xhci', '-drive', f'id=u,format=raw,file={i},if=none' + ('' if '--rw' in l else ',snapshot=on') + (',throttling.bps-read=60000000,throttling.bps-write=8000000,throttling.iops-read=1500,throttling.iops-write=60' if '--slow' in l else ''), '-device', 'usb-storage,drive=u,bootindex=0']
        if how == 'cd': q += ['-drive', f'id=u,format=raw,file={i},if=none,media=cdrom,readonly=on', '-device', 'ide-cd,drive=u,bootindex=0']
        if '--disk' in l: q += ['-drive', f'id=t,format=raw,file={opt(l, "--disk")},if=none,discard=unmap,detect-zeroes=unmap', '-device', opt(l, '--bus', 'ide-hd') + ',drive=t,bootindex=1' + (',serial=t1' if 'nvme' in l else '')]
    else: q += ['-drive', f'id=b,format=raw,file={D}/boot.img,if=none,snapshot=on', '-device', 'ide-hd,drive=b,bootindex=0', '-drive', f'format=raw,file={opt(l, "-r", D + "/root.img")},if=virtio' + ('' if '--rw' in l else ',snapshot=on'), '-fw_cfg', f'name=opt/thunder,string={opt(l, "-c", "shell=ttyS0")}']
    p = subprocess.Popen(q, stdout=subprocess.DEVNULL, stderr=open(P + '.err', 'wb'), start_new_session=True); open(P + '.pid', 'w').write(str(p.pid)); t = time.time()
    while time.time() - t < float(opt(l, '-w', '40')):
        time.sleep(.3)           # the kernel may have had something to say right behind the prompt
        if os.path.exists(P + '.log') and re.search(rb'root@[\w.-]+:[^\n]*# (\[[a-z][^\n]*\r?\n)*$', open(P + '.log', 'rb').read()): print(f'up in {time.time() - t:.0f}s'); return
    global rc; rc = 1; print('no prompt'); print(open(P + '.log', 'rb').read()[-1500:].decode('utf8', 'replace'))
def down(quiet=0, how=15):
    try: os.kill(int(open(P + '.pid').read()), how); time.sleep(.6)
    except (OSError, ValueError): pass
    for x in ('ser', 'mon', 'qmp', 'log', 'pid'):
        if os.path.exists(f'{P}.{x}'): os.unlink(f'{P}.{x}')
def ser(): s = socket.socket(socket.AF_UNIX); s.connect(P + '.ser'); s.settimeout(.2); return s
rc = 0
def sh(c, secs=30):
    global rc
    s = ser(); m = f'@{int(time.time() * 1000) % 1000000}@'; s.sendall((c + f"; echo '{m[:-1]}''@' $?\n").encode()); b = b''; t = time.time()
    while time.time() - t < secs:
        try: b += s.recv(65536)
        except socket.timeout: pass
        g = re.search(re.escape(m).encode() + rb' (\d+)', b)
        if g: x = b[:g.start()].decode('utf8', 'replace').replace('\r', ''); x = re.sub(r'\x1b\[[?0-9;]*[a-zA-Z]', '', x); print(x.split('\n', 1)[-1].rstrip()); rc = int(g.group(1)); return
    print(b.decode('utf8', 'replace').replace('\r', '')[-1500:], f'\n[no answer in {secs}s]'); rc = 124
qs = None
def qmp(ev):
    global qs
    if not qs:
        qs = socket.socket(socket.AF_UNIX); qs.connect(P + '.qmp'); qs.settimeout(5); qs.recv(4096); qs.sendall(b'{"execute":"qmp_capabilities"}\n'); qs.recv(4096)
    qs.sendall(json.dumps({'execute': 'input-send-event', 'arguments': {'events': ev}}).encode() + b'\n'); r = qs.recv(4096)
    if b'error' in r: print(r)
def mv(x, y): w, h = map(int, open(P + '.size').read().split()); qmp([{'type': 'abs', 'data': {'axis': k, 'value': int((v + .5) * 32767 / m)}} for k, v, m in (('x', float(x), w), ('y', float(y), h))]); time.sleep(.12)
def btn(d, b='left'): qmp([{'type': 'btn', 'data': {'down': d, 'button': b}}]); time.sleep(.08)
def key(k, d): qmp([{'type': 'key', 'data': {'down': d, 'key': {'type': 'qcode', 'data': k}}}]); time.sleep(.03)
SY = {' ': 'spc', '\n': 'ret', '.': 'dot', ',': 'comma', '/': 'slash', '-': 'minus', '=': 'equal', ';': 'semicolon', "'": 'apostrophe', '\\': 'backslash', '`': 'grave_accent', '[': 'bracket_left', ']': 'bracket_right', '\t': 'tab'}
SH = dict(zip('!@#$%^&*()_+:"<>?~|{}', ['1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 'minus', 'equal', 'semicolon', 'apostrophe', 'comma', 'dot', 'slash', 'grave_accent', 'backslash', 'bracket_left', 'bracket_right']))
def shot(f, *which):          # which: DEVICE HEAD, for a second screen
    f = os.path.abspath(f); t = f + '.ppm'; s = socket.socket(socket.AF_UNIX); s.connect(P + '.mon'); s.sendall(f'screendump {t} {" ".join(which)}\n'.encode()); was = -1
    for _ in range(50):
        time.sleep(.1); z = os.path.getsize(t) if os.path.exists(t) else 0
        if z and z == was: break
        was = z
    subprocess.run(['sips', '-s', 'format', 'png', t, '--out', f], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); os.path.exists(t) and os.unlink(t)
# until RRGGBB HOWMANY SECONDS [DEVICE HEAD]: wait for something to be on the screen, by its colour, or 'any' for that many different ones. Counting seconds goes wrong on a busy Mac
def until(rgb, n, secs, *which):
    t = os.path.abspath(P + '.look'); c = b'' if rgb == 'any' else bytes.fromhex(rgb); end = time.time() + secs
    while time.time() < end:
        s = socket.socket(socket.AF_UNIX); s.connect(P + '.mon'); s.sendall(f'screendump {t} {" ".join(which)}\n'.encode()); time.sleep(.5); s.close()
        if os.path.exists(t):
            b = open(t, 'rb').read(); os.unlink(t); h = b.split(b'\n', 3)
            if len(h) == 4 and not c and len({h[3][i:i + 3] for i in range(0, len(h[3]) - 2, 21)}) >= n: return
            if len(h) == 4 and c and sum(h[3][i:i + 3] == c for i in range(0, len(h[3]) - 2, 3)) >= n: return
    print(f'[never saw {rgb}]'); sys.exit(1)
def one(l):
    c, r = l[0], l[1:]
    if c == 'up': up(r)
    elif c == 'down': down()
    elif c == 'cut': down(how=9)
    elif c == 'sh': sh(r[0], float(r[1]) if len(r) > 1 else 30)
    elif c == 'shot': shot(*r)
    elif c == 'wait': time.sleep(float(r[0]))
    elif c == 'until': until(r[0], int(r[1]), float(r[2]), *r[3:])
    elif c == 'move': mv(*r[:2])
    elif c == 'click':
        mv(*r[:2]); k = r[2] if len(r) > 2 else 'left'; b = 'right' if k == 'right' else 'middle' if k == 'middle' else 'left'
        for _ in range(2 if k == 'double' else 1): btn(True, b); btn(False, b)
    elif c == 'drag': mv(*r[:2]); btn(True); [mv(float(r[0]) + (float(r[2]) - float(r[0])) * i / 6, float(r[1]) + (float(r[3]) - float(r[1])) * i / 6) for i in range(1, 7)]; btn(False)
    elif c == 'key':
        for combo in r: ks = combo.split('-'); [key(k, True) for k in ks]; [key(k, False) for k in reversed(ks)]
    elif c == 'type':
        for ch in r[0]:
            s = ch in SH or ch.isupper(); k = SH.get(ch) or SY.get(ch) or ch.lower()
            if s: key('shift', True)
            key(k, True); key(k, False)
            if s: key('shift', False)
    elif c == 'dump':
        s = ser(); s.sendall(b'\x1f'); b = b''; t = time.time()
        while time.time() - t < 2:
            try: b += s.recv(65536)
            except socket.timeout: pass
        print(b.decode('utf8', 'replace').replace('\r', ''))
    else: sys.exit(f'what is {c}?')
cur = []
for x in a + ['+']:
    if x == '+': cur and one(cur); cur = []
    else: cur.append(x)
sys.exit(rc)
