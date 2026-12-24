# Handles for processes and for single threads: open, signal, wait, and borrow a file through one.
import ctypes, errno, os, select, signal, socket, sys, threading, time
c = ctypes.CDLL(None, use_errno=True); bad = 0; T = 0x80
def ok(n, t):
    global bad
    if not t: bad += 1; print('FAIL', n, flush=True)
def call(n, *a): r = c.syscall(n, *a); return r if r >= 0 else errno.errorcode[ctypes.get_errno()]
def pidfd(p, f=0): return call(434, p, f)
def send(fd, s, f=0): return call(424, fd, s, None, f)
def ready(fd, ms=0): p = select.poll(); p.register(fd, select.POLLIN); r = p.poll(ms); return r[0][1] if r else 0
def info(fd): return [l.split()[1] for l in open(f'/proc/self/fdinfo/{fd}') if l.startswith('Pid:')][0]
stop = threading.Event(); hit = []; name = {}
def worker(): name['w'] = threading.get_native_id(); stop.wait()
w = threading.Thread(target=worker); w.start()
while 'w' not in name: time.sleep(.01)
t = name['w']; me = os.getpid()
ok('a thread is no process', pidfd(t) == 'EINVAL'); f = pidfd(t, T); ok('thread', isinstance(f, int)); ok('its number', info(f) == str(t)); ok('odd flags', pidfd(me, 1) == 'EINVAL'); ok('nobody', pidfd(3999999, T) == 'ESRCH'); ok('zero', pidfd(0) == 'EINVAL')
ok('alive', not ready(f)); ok('nothing sent', send(f, 0) == 0); ok('odd send', send(f, 0, 3) == 'EINVAL')
signal.signal(signal.SIGUSR1, lambda *a: hit.append(1)); send(f, signal.SIGUSR1); time.sleep(.05); ok('signal to a thread', hit == [1]); send(f, signal.SIGUSR1, 2); time.sleep(.05); ok('signal to all of it', hit == [1, 1])
e = select.epoll(); e.register(f, select.EPOLLIN); g = pidfd(me); stop.set(); r = e.poll(2); w.join(); time.sleep(.05); ok('over', len(r) == 1 and ready(f, 500) & select.POLLIN); ok('process goes on', not ready(g)); ok('too late', send(f, 0) == 'ESRCH'); ok('no number', info(f) == '-1')
a, b = socket.socketpair(); p = os.fork()
if not p: a.close(); b.recv(1); b.send(b'child'); b.recv(1); os._exit(7)
b.close(); f = pidfd(p); m = pidfd(p, T); r, wr = os.pipe(); ok('not before', not ready(f)); k = call(438, f, 9999, 0); ok('no such file', k == 'EBADF'); k = call(438, f, b.fileno() if b.fileno() > 0 else 1, 1); ok('no flags', k == 'EINVAL')
k = call(438, f, 1, 0); ok('borrowed', isinstance(k, int) and os.path.sameopenfile(k, 1) and not os.get_inheritable(k))
n = pidfd(p, os.O_NONBLOCK)
try: os.waitid(os.P_PIDFD, n, os.WEXITED); ok('would wait', False)
except BlockingIOError: pass
a.send(b'x'); ok('child', a.recv(9) == b'child'); a.send(b'x'); ok('gone', ready(f, 2000) & select.POLLIN and ready(m, 2000) & select.POLLIN); s = os.waitid(os.P_PIDFD, f, os.WEXITED); ok('status', s.si_status == 7); ok('hung up', ready(f) & select.POLLHUP); ok('nobody left', send(f, 0) == 'ESRCH')
print('pidfd', 'ok' if not bad else f'{bad} bad')
