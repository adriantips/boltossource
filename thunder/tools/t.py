#!/usr/bin/env python3
# Boot ThunderOS in QEMU, type commands at its serial console, print what comes back.
# t.py [-r root.img] [-c cmdline] [-t secs per command] [-T boot secs] [-m mem] [-n cpus] [--net] [--gui] [--keep] [--shot f.png] cmd...
import argparse, os, re, socket, subprocess, sys, time
a = argparse.ArgumentParser(); A = a.add_argument
A('-r', default='build/thunder/min.img'); A('-c', default='verbose init=/bin/bash'); A('-t', type=float, default=20); A('-T', type=float, default=30); A('-m', default='2G'); A('-n', default='2')
A('--net', action='store_true'); A('--rw', action='store_true'); A('--tag', default='t'); A('--boot', default=os.environ.get('TH_OUT', 'build/thunder') + '/boot.img'); A('--shot'); A('-q', action='append', default=[]); A('--raw', action='store_true'); A('--push', action='append', default=[]); A('cmd', nargs='*')
o = a.parse_args(); os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..'))
d = os.environ.get('TH_OUT', 'build/thunder'); ss = f'{d}/{o.tag}.ser'; ms = f'{d}/{o.tag}.mon'; log = f'{d}/{o.tag}.log'
for f in (ss, ms, log):
    if os.path.exists(f): os.unlink(f)
snap = '' if o.rw else ',snapshot=on'
q = ['build/.tools/qemu/bin/qemu-system-x86_64', '-L', 'build/.tools/qemu/share/qemu', '-machine', 'q35', '-cpu', os.environ.get('CPU', 'max,la57=off,pks=off,pku=off'), '-accel', 'tcg,thread=multi', '-m', o.m, '-smp', o.n, '-display', 'none', '-no-reboot',
     '-drive', f'id=b,format=raw,file={o.boot},if=none,snapshot=on', '-device', 'ide-hd,drive=b,bootindex=0', '-drive', f'format=raw,file={o.r},if=virtio{snap}', '-fw_cfg', f'name=opt/thunder,string={o.c}',
     '-chardev', f'socket,id=s,path={ss},server=on,wait=off,logfile={log}', '-serial', 'chardev:s', '-monitor', f'unix:{ms},server,nowait'] + (['-nic', 'user,model=virtio-net-pci'] if o.net else ['-nic', 'none']) + [x for y in o.q for x in y.split()]
p = subprocess.Popen(q, stderr=open(f'{d}/{o.tag}.err', 'wb'))
import atexit; atexit.register(p.kill)
buf = b''
def rd(s, until, secs):
    global buf; end = time.time() + secs; st = len(buf)
    while time.time() < end:
        try:
            x = s.recv(65536)
            if not x: return False
            buf += x
        except socket.timeout: pass
        if re.search(until, buf[st:]): return True
        if b'ThunderOS stopped' in buf[st:] or b'KERNEL PANIC' in buf[st:]: time.sleep(.4); s.settimeout(.3); 
        if b'ThunderOS stopped' in buf[st:] or b'KERNEL PANIC' in buf[st:]:
            try: buf += s.recv(65536)
            except socket.timeout: pass
            return None
    return False
def regs():
    n = socket.socket(socket.AF_UNIX); n.connect(ms); n.settimeout(.5); time.sleep(.1); n.sendall(b'info registers -a\n'); time.sleep(.3)
    x = n.recv(200000).decode('utf8', 'replace'); print('\n'.join(l for l in x.split('\n') if re.match(r'CPU#|RIP|RSP|CR0|CS|RAX|RSI|R8|R12', l)))
s = socket.socket(socket.AF_UNIX)
for i in range(100):
    try: s.connect(ss); break
    except OSError: time.sleep(.05)
s.settimeout(.1); t0 = time.time(); ok = rd(s, rb'(# |\$ |bash-[\d.]+# )$|root@thunder:[^\n]*# ', o.T)
print(f'[boot {time.time()-t0:.1f}s {"ok" if ok else "NO PROMPT"}]')
if ok:
    import base64
    for f in o.push:
        src, dst = f.split(':'); b = base64.b64encode(open(src, 'rb').read()).decode(); L = [b[i:i+3000] for i in range(0, len(b), 3000)]
        s.sendall(b'stty -echo\n'); rd(s, rb'# $', 5); s.sendall(f'base64 -d > {dst} <<E\n'.encode())
        for x in L: s.sendall(x.encode() + b'\n'); rd(s, rb'> $', 3)
        s.sendall(b'E\nstty echo\n'); rd(s, rb'# $', 5)
    for i, c in enumerate(o.cmd):
        st = len(buf); t0 = time.time(); s.sendall(c.encode() + f'; echo "=={i}""== $?"\n'.encode()); r = rd(s, f'=={i}== (\\d+)'.encode(), o.t)
        m = re.search(f'=={i}== (\\d+)'.encode(), buf[st:]); t = time.time() - t0; time.sleep(.05)
        body = re.sub(rb"\x1b\[\?2004[hl]", b"", buf[st:st + m.start() if m else None]).decode('utf8', 'replace').replace('\r', ''); body = body.split('\n', 1)[1] if '\n' in body else body
        print(f'$ {c}\n{body.rstrip()}\n  -> {m.group(1).decode() if m else "TIMEOUT" if r is False else "CRASH"} ({t:.1f}s)')
        if not m:
            if r is False:
                k = len(buf); s.sendall(b'\x1f'); rd(s, rb'\0never', 2); print(buf[k:].decode('utf8', 'replace').replace('\r', '')[-9000:])
                if b'[tasks]' not in buf[k:]: regs()
            break
else:
    print(buf.decode('utf8', 'replace').replace('\r', '')[-3500:]); regs()
if o.shot:
    f = os.path.abspath(o.shot) + '.ppm'; n = socket.socket(socket.AF_UNIX); n.connect(ms); n.sendall(f'screendump {f}\n'.encode()); was = -1
    for i in range(40):
        time.sleep(.1); z = os.path.getsize(f) if os.path.exists(f) else 0
        if z and z == was: break
        was = z
p.terminate(); p.wait()
