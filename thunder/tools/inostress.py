# makers, movers and killers in one folder, and watchers who come, listen for a moment and leave
import ctypes, os, random, struct, sys, time, select, shutil, signal
l = ctypes.CDLL(None, use_errno=True); D = '/tmp/is'; S = int(sys.argv[1]) if len(sys.argv) > 1 else 20
shutil.rmtree(D, ignore_errors=True); os.makedirs(D + '/a'); os.makedirs(D + '/b'); end = time.time() + S
def work(k):
    random.seed(k); n = 0
    while time.time() < end:
        p = f'{D}/{random.choice("ab")}/{random.randrange(20)}'; q = f'{D}/{random.choice("ab")}/{random.randrange(20)}'; n += 1
        try:
            c = random.randrange(8)
            if c < 2: open(p, 'w').write('x' * random.randrange(9000))
            elif c < 4: os.rename(p, q)
            elif c == 4: os.unlink(p)
            elif c == 5: os.link(p, q)
            elif c == 6: os.chmod(p, 0o600 | random.randrange(64))
            else: os.mkdir(p + 'd'); os.rename(p + 'd', q + 'e'); os.rmdir(q + 'e')
        except OSError: pass
    return n
def listen(k):
    random.seed(k); bad = seen = 0
    while time.time() < end:
        fd = l.inotify_init1(0o4000); w = {}
        for _ in range(random.randrange(1, 12)): p = random.choice([f'{D}/a', f'{D}/b', f'{D}/{random.choice("ab")}/{random.randrange(20)}']); x = l.inotify_add_watch(fd, p.encode(), 0xFFF); w[x] = 1
        till = time.time() + random.random() * .3; was = 0; pend = {}
        while time.time() < till:
            if not select.select([fd], [], [], .02)[0]: continue
            b = os.read(fd, 65536); i = 0
            while i < len(b):
                wd, m, c, n = struct.unpack_from('iIII', b, i); i += 16 + n; seen += 1
                if wd not in w: bad += 1
                if m & 0xC0 and not c: bad += 1
                if m & 0x40: pend[c] = pend.get(c, 0) + 1; bad += pend[c] > 1
                if m & 0x80 and c in pend: del pend[c]
            if i != len(b): bad += 1
            if random.randrange(9) == 0: l.inotify_rm_watch(fd, random.choice(list(w)))
        os.close(fd)
    return bad, seen
kids = []
for k in range(10):
    r, wr = os.pipe(); pid = os.fork()
    if not pid: v = work(k) if k < 6 else listen(k); os.write(wr, repr(v).encode()); os._exit(0)
    os.close(wr); kids.append((k, pid, r))
bad = 0
for k, pid, r in kids: v = eval(os.read(r, 99) or b'(1, "died")'); os.waitpid(pid, 0); print(k, v, end='  ')  ; bad += v[0] if isinstance(v, tuple) else 0
print('\nstress ok' if not bad else f'\nBAD {bad}'); shutil.rmtree(D, ignore_errors=True); sys.exit(bad > 0)
