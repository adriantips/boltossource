#!/usr/bin/env python3
# Press every key on a guest started by live.py and check which code comes out.  keys.py [tag]
import json, os, re, socket, subprocess, sys, time
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../..')); tag = sys.argv[1] if len(sys.argv) > 1 else 'live'
K = dict(esc=1, tab=15, backspace=14, ret=28, spc=57, minus=12, equal=13, bracket_left=26, bracket_right=27, backslash=43, semicolon=39, apostrophe=40, grave_accent=41, comma=51, dot=52, slash=53, caps_lock=58, shift=42, shift_r=54, ctrl=29, ctrl_r=97, alt=56, alt_r=100, meta_l=125, meta_r=126, compose=127, less=86,
         f11=87, f12=88, print=99, scroll_lock=70, pause=119, insert=110, delete=111, home=102, end=107, pgup=104, pgdn=109, up=103, down=108, left=105, right=106, num_lock=69, kp_divide=98, kp_multiply=55, kp_subtract=74, kp_add=78, kp_enter=96, kp_decimal=83)
K.update({str((i + 1) % 10): i + 2 for i in range(10)}); K.update({f'f{i + 1}': 59 + i for i in range(10)}); K.update(zip('qwertyuiopasdfghjklzxcvbnm', [*range(16, 26), *range(30, 39), *range(44, 51)])); K.update({f'kp_{n}': c for n, c in zip([7, 8, 9, 4, 5, 6, 1, 2, 3, 0], [71, 72, 73, 75, 76, 77, 79, 80, 81, 82])})
sh = lambda c, t=20: subprocess.run(['thunder/tools/live.py', '--tag', tag, 'sh', c, str(t)], capture_output=True, text=True).stdout
sh("curl -so /tmp/ev.py http://10.0.2.2:8099/ev.py; (python3 /tmp/ev.py 14 > /tmp/keys.out 2>&1 &); sleep 1.5")
s = socket.socket(socket.AF_UNIX); s.connect(f'build/thunder/{tag}.qmp'); f = s.makefile('rw'); f.readline()
def q(c, **a):
    f.write(json.dumps({'execute': c, 'arguments': a}) + '\n'); f.flush()
    while True:
        r = json.loads(f.readline())
        if 'event' not in r: return r
q('qmp_capabilities')
for k in K:
    for d in (True, False): q('input-send-event', events=[{'type': 'key', 'data': {'down': d, 'key': {'type': 'qcode', 'data': k}}}]); time.sleep(.04)
time.sleep(5); o = sh('sleep 1; cat /tmp/keys.out'); got = [int(x) for x in re.findall(r'\d 1 (\d+) 1 ', o)]; miss = [k for k in K if K[k] not in got]
print(f'{len(K) - len(miss)} of {len(K)} keys', 'missing: ' + ' '.join(miss) if miss else '', 'unexpected: ' + str([g for g in got if g not in K.values()])); print(sh('dmesg | grep -iE "first key|keyboard"'))
