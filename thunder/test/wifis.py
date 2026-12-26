#!/usr/bin/env python3
# Every Wi-Fi card there's a pretend one for: first without its firmware, then with it. Joins both pretend access points, copies 24 MB each way, comes back after being off. wpa2 is the odd one out: no card, but networks with passwords made up inside the kernel. wifis.py [NAME..]
import hashlib, http.server, os, re, subprocess, sys, threading, time
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..')); OUT = os.environ.get('TH_OUT', 'build/thunder'); os.makedirs(OUT + '/test', exist_ok=True); FW = os.environ.setdefault('PRETEND_FW', os.path.abspath('build/wsrc/intel-fw'))
CARDS = {'7260': ['7260-17.ucode'], '7265d': ['7265D-29.ucode'], '3168': ['3168-29.ucode'], '8260': ['8000C-36.ucode'], '8265': ['8265-36.ucode'], '9260': ['9260-th-b0-jf-b0-46.ucode'], '9560': ['9000-pu-b0-jf-b0-46.ucode'], 'ax200': ['cc-a0-77.ucode'],
         'ax201': ['QuZ-a0-hr-b0-77.ucode'], 'ax201c': ['Qu-c0-hr-b0-77.ucode'], 'ax211': ['so-a0-gf-a0-89.ucode', 'so-a0-gf-a0.pnvm'], 'ax201so': ['so-a0-hr-b0-89.ucode'],
         '9485': [], '9462': [], '9462b': [], '9565': [], '9380': [], '9580': [], **{k: ['rtw88/rtw8821c_fw.bin'] for k in ('8811cu', '8821cu', '8821cu4', '8811cd', '8811cu+')}}; ONLY24 = ('9485', '9565'); STICKS = ('8811cu', '8821cu', '8821cu4', '8811cd', '8811cu+')      # +: next to a built-in card that has no firmware
os.environ.setdefault('PRETEND_RTW', os.path.abspath('thunder/root/files/usr/lib/firmware/rtw88/rtw8821c_fw.bin'))
BLOB = os.urandom(24 << 20); SUM = hashlib.sha256(BLOB).hexdigest()
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s): b = CODE if s.path == '/go' else open(os.environ['PRETEND_RTW'] if 'rtw88' in s.path else FW + '/' + os.path.basename(s.path), 'rb').read() if s.path.startswith('/fw/') else BLOB; s.send_response(200); s.send_header('Content-Length', str(len(b))); s.end_headers(); s.wfile.write(b)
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
GO = f'python3 -c "import urllib.request as u; exec(u.urlopen(\\"http://10.0.9.2:{PORT}/go\\", timeout=20).read())"'
W = '/sys/kernel/thunder/wifi'; ON = 'for i in $(seq 60); do grep -q ^state=on ' + W + ' && ip -4 addr | grep -q 10.0.2.1 && break; sleep .5; done; grep -E "^(state|ssid|width|bundles|why|more|speed)=" ' + W + '; ip -4 addr | grep -c 10.0.2.1'
def card(m):
    t = 'wifi-' + m; bad = []; sp = []; env = {'NIC': 'user,model=e1000e,net=10.0.9.0/24', 'QEMU': 'build/.tools/qemu/bin/qemu-pretend'}; dev = f'stick-pretend,chip={m.strip("+")},netdev=n1,id=net,bus=x.0'; mon = lambda c: subprocess.run(['nc', '-U', '-w1', f'{OUT}/test/{t}.mon'], input=c + '\n', text=True, capture_output=True)
    live(t, 'up', '-n', '4', '-m', '2G', '-r', os.environ.get('TH_DEV', 'build/thunder/dev.img'), '-c', 'nodesktop shell=ttyS0 root=/dev/vda ' + os.environ.get('ARGS', ''), '-q', f'-device qemu-xhci,id=x -netdev user,id=n1 -device {dev}' + ' -netdev user,id=n2 -device nic-pretend,chip=ax200,netdev=n2' * ('+' in m) if m in STICKS else f'-netdev user,id=n1 -device nic-pretend,chip={m},netdev=n1,id=net', env=env)
    r = live(t, 'sh', 'dmesg | grep wifi', '15').stdout
    if CARDS[m] and "isn't here" not in r and 'no /usr/lib/firmware' not in r and 'no-fw' not in os.environ.get('ARGS', ''): bad.append("didn't miss its firmware")
    if CARDS[m]: live(t, 'sh', 'mkdir -p /usr/lib/firmware/rtw88; for i in $(seq 40); do ip -4 addr | grep -q 10.0.9 && break; sleep .5; done; ' + '; '.join(f'python3 -c "import urllib.request as u; open(\\"/usr/lib/firmware/{f}\\", \\"wb\\").write(u.urlopen(\\"http://10.0.9.2:{PORT}/fw/{f}\\").read())"' for f in (x if '/' in x else 'iwlwifi-' + x for x in CARDS[m])), '60')
    live(t, 'sh', f'echo off > {W}; sleep 1; echo on > {W}; sleep 4', '20')
    for name in ('Pretend 5', 'Pretend 2')[m in ONLY24:]:
        r = live(t, 'sh', f"printf 'join\\nssid={name}\\n' > {W}; sleep 1; {ON}", '45').stdout
        if 'state=on' not in r or f'ssid={name}' not in r or not re.search('^1', r, re.M): bad.append(f'{name}: not on'); continue
        r = live(t, 'sh', GO, '150').stdout; g = re.search(r'in (\w+) out (\w+) (.*)', r); sp.append(g[3] if g else '-')
        if not g or g[1] != 'True' or g[2] != 'True': bad.append('copies differ' if g else f'{name}: no copy')
    r = live(t, 'sh', f'echo scan > {W}; sleep 6; echo off > {W}; sleep 2; grep ^state {W}; echo on > {W}; sleep 1; {ON}', '60').stdout
    if 'state=off' not in r or 'state=on' not in r: bad.append("didn't come back after being off")
    for _ in range(2 * (m in STICKS)):        # out, and in again
        mon('device_del net'); time.sleep(3); r = live(t, 'sh', f'cat {W}; ip -4 addr | grep -c 10.0.2.1').stdout
        if ('card=Realtek' if '+' in m else 'driver=1') in r or not re.search('^0', r, re.M): bad.append('still there after pulling it')
        mon(f'device_add {dev}'); time.sleep(1)
        if 'state=on' not in live(t, 'sh', ON, '45').stdout: bad.append('not back after plugging it in')
    log = live(t, 'sh', f'dmesg | grep -E "[[]wifi[]]|BUG" | tail -40; cat {W}', '20').stdout
    if '+' in m and 'trying the stick instead' not in log: bad.append('the stick never got its chance')
    if re.search('stuck at|crashed|too many|says no|came back with|too hot|BUG|lost it', log): bad.append('trouble in the log')
    e = open(f'{OUT}/test/{t}.err').read().strip() if os.path.exists(f'{OUT}/test/{t}.err') else ''; e = '\n'.join(l for l in e.split('\n') if l.startswith('pretend'))
    if e: bad.append('the card complained'); log += e
    live(t, 'down'); print(f'{"FAIL" if bad else "ok  "} {m:9} {" | ".join(sp):28} {", ".join(bad)}', flush=True)
    if bad or 'V' in os.environ: print('   ' + log.replace('\n', '\n   '))
    return not bad
def wpa2():
    t = 'wifi-wpa2'; bad = []; env = {'NIC': 'user,model=e1000', 'TH_OUT': OUT + '/sim', 'TH_SIM': '1'}; os.makedirs(OUT + '/sim/test', exist_ok=True); b = subprocess.run(['bash', 'thunder/build.sh'], capture_output=True, text=True, env={**os.environ, **env})
    if b.returncode: print('FAIL wpa2      no kernel\n' + b.stdout[-600:] + b.stderr[-600:]); return False
    L = lambda *a: live(t, *a, env=env).stdout; L('up', '-n', '4', '-m', '2G', '-r', os.environ.get('TH_DEV', 'build/thunder/dev.img'), '-c', 'nodesktop shell=ttyS0 root=/dev/vda wifisim')
    r = L('sh', f"printf 'join\\nssid=ThunderTest\\nkey=not the password\\n' > {W}; for i in $(seq 40); do grep -q ^why= {W} && break; sleep .5; done; cat {W}", '40')
    if 'why=password' not in r: bad.append("didn't notice the wrong password")
    r = L('sh', f"printf 'join\\nssid=ThunderTest\\nkey=hunter2 hunter2\\n' > {W}; sleep 1; {ON}", '60')
    if 'state=on' not in r or not re.search('^1', r, re.M): bad.append('not on')
    go = lambda: re.search(r'in (\w+) out (\w+) (.*)', L('sh', GO.replace('10.0.9.2', '10.0.2.2'), '300')); g = go(); sp = g[3] if g else '-'
    if not g or g[1] != 'True' or g[2] != 'True': bad.append('copies differ' if g else 'no copy')
    for w in ('kick', 'mute 9'):              # thrown out, then an access point that goes quiet
        r = L('sh', f'echo {w} > /sys/kernel/thunder/wlsim; sleep 14; {ON}', '80')
        if 'state=on' not in r or not re.search('^1', r, re.M): bad.append(f'not back after {w}')
    log = L('sh', f'dmesg | grep -E "[[](wifi|sim)[]]|BUG" | tail -40; cat {W}', '20')
    if 'BUG' in log: bad.append('trouble in the log')
    L('down'); print(f'{"FAIL" if bad else "ok  "} {"wpa2":9} {sp:28} {", ".join(bad)}', flush=True)
    if bad or 'V' in os.environ: print('   ' + log.replace('\n', '\n   '))
    return not bad
if __name__ == '__main__': sys.exit(0 if all([wpa2() if m == 'wpa2' else card(m) for m in sys.argv[1:] or ['wpa2', *CARDS]]) else 1)
