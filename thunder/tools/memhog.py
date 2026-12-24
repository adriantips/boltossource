# Everyone eats at once while we count how long a click would have had to wait. memhog.py MEMFULL [HOW MANY]
import os, subprocess, sys, time
def pids(n): return subprocess.run(['pgrep', '-x', n], capture_output=True, text=True).stdout.split()
def look(): return dict(l.split('=', 1) for l in open('/sys/kernel/thunder/memory').read().split())
was = pids('labwc') + pids('thunder-shell'); before = look()
kids = [subprocess.Popen(['setpriv', '--reuid=1000', '--regid=1000', '--clear-groups', sys.argv[1], '1', '1', '1', 'grow']) for _ in range(int(sys.argv[2]) if len(sys.argv) > 2 else 3)]
t0 = time.monotonic(); gaps = []; env = dict(os.environ, WAYLAND_DISPLAY='wayland-0', XDG_RUNTIME_DIR='/run/user/1000')
while any(k.poll() is None for k in kids) and time.monotonic() - t0 < 240:
    a = time.monotonic(); r = subprocess.run(['setpriv', '--reuid=1000', '--regid=1000', '--clear-groups', 'wlr-randr'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    d = time.monotonic() - a; gaps.append(d)
    if r or d > 2: print('  at %.0f s: %.0f ms, said %d, free %d MB, squeezed %d into %d MB' % ((a - t0, d * 1000, r) + tuple(int(look()[k]) >> 20 for k in ('free', 'squeezed', 'into'))), flush=True)
    time.sleep(.2)
gaps.sort(); print('asked the desktop %d times: usually %.0f ms, the slowest %.0f ms' % (len(gaps), gaps[len(gaps) // 2] * 1000, gaps[-1] * 1000))
now = pids('labwc') + pids('thunder-shell'); m = look(); ok = was == now and len(was) >= 2 and all(k.poll() == -9 for k in kids) and int(m['closed']) - int(before['closed']) == len(kids)
print('all of it took %.0f s, closed %s, the last one was %s' % (time.monotonic() - t0, m['closed'], m.get('last')))
print('hog ok' if ok else 'hog FAIL: desktop %s, then %s, eaters %s' % (was, now, [k.poll() for k in kids]))
