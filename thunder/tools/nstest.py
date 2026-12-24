# Boxes as files: hold one, pin one, step into one, and don't step into the wrong one. Run as root, it tries both sides.
import ctypes, os, sys, errno, tempfile, subprocess, socket, fcntl
c = ctypes.CDLL(None, use_errno=True); bad = 0; U, P, N, M, H, I = 0x10000000, 0x20000000, 0x40000000, 0x20000, 0x4000000, 0x8000000
def ok(n, t):
    global bad
    if not t: bad += 1; print('FAIL', n, flush=True)
def e(r): return 0 if r >= 0 else errno.errorcode[ctypes.get_errno()]
def setns(fd, t=0): return e(c.setns(fd, t))
def unshare(f): return e(c.unshare(f))
def ns(k, p='self'): return os.open(f'/proc/{p}/ns/{k}', os.O_RDONLY)
def child(f):          # in a process of its own, says how many went wrong
    global bad
    sys.stdout.flush(); p = os.fork()
    if not p:
        bad = 0
        try: f()
        except BaseException as x: bad += 1; print('FAIL', f.__name__, repr(x))
        sys.stdout.flush(); os._exit(min(bad, 99))
    bad += os.waitstatus_to_exitcode(os.waitpid(p, 0)[1]) & 255
def held():
    h = ns('uts'); name = socket.gethostname(); ok('unshare', not unshare(H)); socket.sethostname('boxed'); new = ns('uts'); ok('back out', not setns(h) and socket.gethostname() == name); ok('back in', not setns(new, H) and socket.gethostname() == 'boxed'); ok('wrong kind', setns(new, N) == 'EINVAL'); ok('kind', fcntl.ioctl(new, 0xB703) == H)
def same(): a, b = os.stat('/proc/self/ns/user'), os.stat('/proc/self/ns/user'); ok('same file', (a.st_dev, a.st_ino) == (b.st_dev, b.st_ino)); ok('name', os.readlink(f"/proc/self/fd/{ns('user')}") == os.readlink('/proc/self/ns/user'))
def pinned():
    ok('unshare m', not unshare(M)); w = tempfile.mkdtemp(); f = w + '/net'; open(f, 'w').close(); p = os.fork()
    if not p: unshare(N); ok('pin', not e(c.mount(b'/proc/self/ns/net', f.encode(), None, 4096, None))); os._exit(bad)
    ok('pinner', not os.waitpid(p, 0)[1]); ok('in the list', any(' nsfs ' in l and f in l for l in open('/proc/mounts'))); d = os.open(f, os.O_RDONLY); mine = os.stat('/proc/self/ns/net').st_ino; ok('enter', not setns(d, N)); ok('moved', os.stat('/proc/self/ns/net').st_ino != mine and os.stat('/proc/self/ns/net').st_ino == os.stat(f).st_ino); ok('lo only', [n for _, n in socket.if_nameindex()] == ['lo']); os.close(d); ok('unpin', not e(c.umount2(f.encode(), 0))); ok('no loop', e(c.mount(b'/proc/self/ns/mnt', f.encode(), None, 4096, None)) == 'EINVAL')
def user():
    os.setgid(1000); os.setuid(1000); out = {k: ns(k) for k in ('net', 'uts', 'mnt', 'pid', 'user')}; r, w = os.pipe(); r2, w2 = os.pipe(); p = os.fork()
    if not p: unshare(U | N | H | M | I); open('/proc/self/uid_map', 'w').write('0 1000 1'); os.write(w, b'x'); os.read(r2, 1); os._exit(0)
    os.read(r, 1); inn = {k: ns(k, p) for k in ('net', 'uts', 'mnt', 'user')}; ok('not yet', setns(inn['net']) == 'EPERM'); ok('own box', not setns(inn['user'], U)); ok('root there', os.getuid() == 0); ok('net', not setns(inn['net'])); ok('uts', not setns(inn['uts'])); ok('mnt', not setns(inn['mnt'])); ok('no way out net', setns(out['net']) == 'EPERM'); ok('no way out uts', setns(out['uts']) == 'EPERM'); ok('no way out mnt', setns(out['mnt']) == 'EPERM'); ok('no way out', setns(out['user']) == 'EPERM')
    try: ns('net', 1); ok('init is private', False)
    except OSError: pass
    os.write(w2, b'x'); os.waitpid(p, 0)
def pid():
    r, w = os.pipe(); h = ns('pid'); ok('unshare p', not unshare(P)); p = os.fork()
    if not p: os.read(r, 1); os._exit(0)
    d = ns('pid', p); ok('same later', not setns(h, P)); ok('into', not setns(d, P)); q = os.fork()
    if not q: os._exit(os.getpid())
    n = os.waitstatus_to_exitcode(os.waitpid(q, 0)[1]); ok(f'number {n}', n == 2); os.write(w, b'x'); os.waitpid(p, 0)
def byfd():
    r, w = os.pipe(); r2, w2 = os.pipe(); p = os.fork()
    if not p: unshare(H | N); socket.sethostname('far'); os.write(w, b'x'); os.read(r2, 1); os._exit(0)
    os.read(r, 1); f = os.pidfd_open(p); ok('pidfd', not setns(f, H | N)); ok('there', socket.gethostname() == 'far' and len(socket.if_nameindex()) == 1); ok('needs a kind', setns(f) == 'EINVAL'); os.write(w2, b'x'); os.waitpid(p, 0)
def clock():
    t = os.readlink('/proc/self/ns/time'); ok('one clock', t.startswith('time:[') and t == os.readlink('/proc/1/ns/time') == os.readlink('/proc/self/ns/time_for_children')); ok('step into now', not setns(ns('time'), 0x80)); ok('no second clock', unshare(0x80) == 'EINVAL')
    ok('same kids', os.readlink('/proc/self/ns/pid') == os.readlink('/proc/self/ns/pid_for_children')); unshare(P); ok('listed', len(os.listdir('/proc/self/ns')) == 10); os.fork() or os._exit(0); os.wait(); ok('other kids', os.readlink('/proc/self/ns/pid') != os.readlink('/proc/self/ns/pid_for_children'))
def limit():
    os.setgid(1000); os.setuid(1000); ok('one', not unshare(U)); open('/proc/sys/user/max_user_namespaces', 'w').write('1\n'); ok('reads', open('/proc/sys/user/max_user_namespaces').read() == '1\n'); ok('two', not unshare(U)); ok('no three', unshare(U) == 'ENOSPC')
    try: open('/proc/sys/user/max_user_namespaces', 'w').write('9\n'); ok('only its own', unshare(U) == 'ENOSPC')
    except OSError: pass
for f in (held, same, pinned, user, pid, byfd, clock, limit): child(f)
print('boxes', 'ok' if not bad else f'{bad} bad')
