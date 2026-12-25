#!/usr/bin/env python3
# Every network card the emulator can be: an address, 24 MB each way without a scratch, and the cable out and back in. nics.py [NAME.. or own, pretend, usb]
import hashlib, http.server, os, re, subprocess, sys, threading, time
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..')); OUT = os.environ.get('TH_OUT', 'build/thunder'); os.makedirs(OUT + '/test', exist_ok=True)
CARDS = {'e1000': 'intel', 'e1000-82544gc': 'intel', 'e1000-82545em': 'intel', 'e1000e': 'intel', 'igb': 'intel', 'i82550': 'e100', 'i82557b': 'e100', 'i82559c': 'e100', 'i82801': 'e100', 'tulip': 'tulip', 'rtl8139': 'rtl8139', 'pcnet': 'pcnet', 'ne2k_pci': 'ne2k', 'virtio-net-pci': 'virtio-net'}
PRETEND = {'rtl8169': 'realtek', 'rtl8168c': 'realtek', 'rtl8168h': 'realtek', 'rtl8125b': 'realtek', 'ar8151': 'atheros', 'e2200': 'atheros', 'bcm5755': 'broadcom', 'bcm57765': 'broadcom', '88e8053': 'marvell', '88e8056': 'marvell', 'rhine100': 'via', 'dp83815-100': 'natsemi', 'sis900-100': 'natsemi', '3c900-100': '3com', '3c905-100': '3com', '3c905c-100': '3com', 'bcm4401': 'b44', '88e8001': 'yukon', 'vt6122': 'velocity', 'ip100a': 'icplus'}          # from pretend/pci.c
BLOB = os.urandom(24 << 20); SUM = hashlib.sha256(BLOB).hexdigest()
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s): b = CODE if s.path == '/go' else BLOB; s.send_response(200); s.send_header('Content-Length', str(len(b))); s.end_headers(); s.wfile.write(b)
    def do_POST(s):
        n = int(s.headers['Content-Length']); h = hashlib.sha256()
        while n: b = s.rfile.read(min(n, 1 << 20)); n -= len(b); h.update(b)
        s.send_response(200); s.end_headers(); s.wfile.write(h.hexdigest().encode())
    def log_message(s, *a): pass
srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H); threading.Thread(target=srv.serve_forever, daemon=True).start(); PORT = srv.server_address[1]
def live(t, *a, env={}): return subprocess.run([sys.executable, 'thunder/tools/live.py', '--tag', 'test/' + t, *a], capture_output=True, text=True, env={**os.environ, **env})
CODE = f'''import hashlib, time, urllib.request as u
t = time.time(); b = u.urlopen('http://10.0.2.2:{PORT}/', timeout=60).read(); d = time.time() - t; h = hashlib.sha256(b).hexdigest()
t = time.time(); r = u.urlopen(u.Request('http://10.0.2.2:{PORT}/', data=b), timeout=60).read().decode(); e = time.time() - t
print('in', h == '{SUM}', 'out', r == '{SUM}', '%.0f %.0f MB/s' % (len(b) / d / 1e6, len(b) / e / 1e6))'''.encode()
GO = f'python3 -c "import urllib.request as u; exec(u.urlopen(\\"http://10.0.2.2:{PORT}/go\\", timeout=20).read())"'
WAIT = 'for i in $(seq 60); do ip -4 addr | grep -q 10.0.2.1 && break; sleep .5; done; ip -4 addr | grep -c 10.0.2.1'
# USB ones by the language they speak. The first two are the emulator's own, the rest come from pretend/usb.c
USB = {'usb-ecm': 'usb-net', 'usb-rndis': 'usb-net', **{'usb-p' + k: 'usb-pretend,chip=' + k for k in ('ncm', 'eem', 'rndis', 'ax772', 'ax179', 'smsc', 'dm')}}
MUTE = ('ne2k_pci', 'virtio-net-pci', 'tulip', 'usb-ecm', 'usb-rndis', 'usb-peem')          # no way to tell that the cable's out
def card(m):
    t = 'nic-' + m; bad = []; usb = m in USB; tag = 'usbnet' if usb else {**CARDS, **PRETEND}[m]; name = 'eth0'; mac = 'mac=52:54:00:12:34:56'
    env = {'NIC': 'none' if usb or m in PRETEND else f'user,model={m},id=net'}; more = []
    if usb or m in PRETEND: env['QEMU'] = 'build/.tools/qemu/bin/qemu-pretend'
    if m == 'usb-rndis': env['USBNET_RNDIS'] = '1'
    if usb: more = ['-q', f'-device qemu-xhci,id=x -netdev user,id=n1 -device {USB[m]},netdev=n1,id=net,bus=x.0,{mac}']
    if m in PRETEND: more = ['-q', f'-netdev user,id=n1 -device nic-pretend,chip={m},netdev=n1,id=net']
    live(t, 'up', '-n', '4', '-m', '2G', '-r', os.environ.get('TH_DEV', 'build/thunder/dev.img'), '-c', 'nodesktop shell=ttyS0 root=/dev/vda ' + os.environ.get('ARGS', ''), *more, env=env)
    here = lambda: re.search(r'^1', live(t, 'sh', WAIT, '45').stdout, re.M); mon = lambda c: subprocess.run(['nc', '-U', '-w1', f'{OUT}/test/{t}.mon'], input=c + '\n', text=True, capture_output=True)
    if not here(): bad.append('no address')
    r = live(t, 'sh', GO, '150').stdout; g = re.search(r'in (\w+) out (\w+) (.*)', r); sp = g[3] if g else ''
    if not g or g[1] != 'True' or g[2] != 'True': bad.append('copies differ' if g else 'no copy')
    if m not in MUTE and not m.startswith('i82'):
        mon('set_link net off'); time.sleep(9); r = live(t, 'sh', f'ip -4 addr | grep -c 10.0.2.1; cat /sys/class/net/{name}/operstate').stdout
        if 'down' not in r: bad.append("didn't notice the cable")
        mon('set_link net on')
        if not here(): bad.append("didn't come back")
    if usb:                     # pull it out and stick it back in, twice
        for _ in range(2):
            mon('device_del net'); time.sleep(3); r = live(t, 'sh', 'ls /sys/class/net; ip -4 addr | grep -c 10.0.2.1').stdout
            if 'eth0' in r or not re.search(r'^0', r, re.M): bad.append('still there after pulling it')
            mon(f'device_add {USB[m]},netdev=n1,id=net,bus=x.0,{mac}'); time.sleep(1)
            if not here(): bad.append('not back after plugging it in')
    log = live(t, 'sh', f'dmesg | grep -E "[[]({tag})[]]" | tail -12; cat /sys/class/net/{name}/speed; dmesg | grep -iE "stopped|starting it over|aren.t getting|BUG"; grep -A4 "^## Network" /sys/kernel/thunder/report', '20').stdout
    if tag not in log: bad.append('another driver took it')
    if re.search("stopped|starting it over|aren.t getting|BUG", log): bad.append('trouble in the log')
    e = open(f'{OUT}/test/{t}.err').read().strip() if os.path.exists(f'{OUT}/test/{t}.err') else ''; e = '\n'.join(l for l in e.split('\n') if l.startswith('pretend'))
    if e: bad.append('the card complained'); log += e
    live(t, 'down'); print(f'{"FAIL" if bad else "ok  "} {m:15} {sp:14} {", ".join(bad)}', flush=True)
    if bad or 'V' in os.environ: print('   ' + log.replace('\n', '\n   '))
    return not bad
if __name__ == '__main__': sys.exit(0 if all([card(m) for a in sys.argv[1:] or ['own', 'pretend', 'usb'] for m in {'own': CARDS, 'pretend': PRETEND, 'usb': USB}.get(a, [a])]) else 1)
