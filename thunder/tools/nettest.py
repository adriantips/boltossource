# The network against itself: checked bytes both ways, half-closes, resets, full backlogs, big and broken-up datagrams, multicast, epoll.
import socket, threading, os, hashlib, time, struct, select, sys, errno
bad = []
def ok(n, c, why=''):
    print('ok  ' if c else 'BAD ', n, why, flush=True)
    if not c: bad.append(n)
def srv(fn, backlog=64):
    l = socket.socket(); l.setsockopt(1, 2, 1); l.bind(('127.0.0.1', 0)); l.listen(backlog)
    def run():
        while 1:
            try: c, a = l.accept()
            except OSError: return
            threading.Thread(target=fn, args=(c,), daemon=True).start()
    threading.Thread(target=run, daemon=True).start(); return l
def rd(c):
    h = hashlib.md5(); n = 0
    while 1:
        b = c.recv(65536)
        if not b: return n, h.hexdigest()
        h.update(b); n += len(b)
def sink(c): n, h = rd(c); c.sendall(f'{n} {h}'.encode()); c.close()
def echo(c):
    while 1:
        b = c.recv(65536)
        if not b: break
        c.sendall(b)
    c.close()
big = os.urandom(1 << 20); N = int(sys.argv[1]) if len(sys.argv) > 1 else 24
s = srv(sink); e = srv(echo)
c = socket.create_connection(s.getsockname()); c.settimeout(40); t = time.time(); h = hashlib.md5()
for i in range(N): c.sendall(big); h.update(big)
c.shutdown(1); r = c.recv(100).decode(); t = time.time() - t; ok('one stream, then half-close', r == f'{N << 20} {h.hexdigest()}', f'{N / t:.0f} MB/s')
res = []
def many(i):
    try:
        c = socket.create_connection(e.getsockname()); c.settimeout(40); d = big[i * 1000:i * 1000 + 100000 + i * 777]; got = b''
        threading.Thread(target=lambda: (c.sendall(d), c.shutdown(1)), daemon=True).start()
        while 1:
            b = c.recv(5000)
            if not b: break
            got += b
        res.append(got == d)
    except Exception as x: res.append(repr(x))
T = [threading.Thread(target=many, args=(i,)) for i in range(30)]; [x.start() for x in T]; [x.join(50) for x in T]; ok('30 echoes at once', res == [True] * 30, str([x for x in res if x is not True][:3]))
c = socket.create_connection(e.getsockname()); c.setsockopt(6, 1, 1); c.settimeout(20); t = time.time(); good = 1
for i in range(300): c.sendall(b'x%d' % i); good &= c.recv(50) == b'x%d' % i
ok('300 small round trips', good, f'{(time.time() - t) / 300 * 1e6:.0f} us each'); c.close()
try: socket.create_connection(('127.0.0.1', 9)); ok('refused', 0)
except ConnectionRefusedError: ok('refused', 1)
l = socket.socket(); l.bind(('127.0.0.1', 0)); l.listen(5); c = socket.create_connection(l.getsockname()); a, _ = l.accept(); c.sendall(b'hello'); time.sleep(.3); a.setsockopt(1, 13, struct.pack('ii', 1, 0)); a.close(); time.sleep(.3)
try: c.settimeout(5); c.recv(10); ok('reset', 0)
except ConnectionResetError: ok('reset', 1)
c = socket.create_connection(l.getsockname()); a, _ = l.accept(); a.close(); time.sleep(.1); r = c.recv(5); 
try: c.send(b'1'); time.sleep(.3); c.send(b'2'); p = 0
except (BrokenPipeError, ConnectionResetError): p = 1
ok('writing to someone who left', r == b'' and p)
c = socket.socket(); c.setblocking(0); r = c.connect_ex(e.getsockname()); p = select.epoll(); p.register(c, select.EPOLLOUT); ev = p.poll(5); ok('connect without waiting', r in (0, errno.EINPROGRESS) and ev and c.getsockopt(1, 4) == 0)
c.send(b'q'); p.modify(c, select.EPOLLIN); ok('epoll sees the answer', p.poll(5) and c.recv(5) == b'q'); full = 0
try:
    while full < 1 << 26: full += c.send(big)
except BlockingIOError: pass
ok('a full pipe says so', 0 < full < 1 << 26, f'{full >> 10} KB'); c.close()
a = socket.socket(2, 2); a.bind(('127.0.0.1', 0)); a.settimeout(5); b = socket.socket(2, 2); b.connect(a.getsockname())
for n in (0, 1, 1472, 1473, 9000, 65507): b.send(big[:n]); d, f = a.recvfrom(70000); ok(f'datagram of {n}', d == big[:n] and f == b.getsockname())
try: b.send(big[:65508]); ok('one too big', 0)
except OSError as x: ok('one too big', x.errno == errno.EMSGSIZE)
a.close(); b.send(b'anyone?'); time.sleep(.2)
try: b.settimeout(2); b.recv(5); ok('nobody there', 0)
except ConnectionRefusedError: ok('nobody there', 1)
m = socket.socket(2, 2); m.setsockopt(1, 2, 1); m.bind(('', 5399)); m.setsockopt(0, 35, socket.inet_aton('239.1.2.3') + socket.inet_aton('0.0.0.0')); m.settimeout(3); x = socket.socket(2, 2)
try: x.sendto(b'all', ('239.1.2.3', 5399)); ok('multicast', m.recv(10) == b'all')
except OSError as y: ok('multicast', 0, str(y))
a = socket.socket(); a.bind(('127.0.0.1', 0)); a.listen(1); b = socket.socket()
try: b.bind(a.getsockname()); ok('port taken', 0)
except OSError as y: ok('port taken', y.errno == errno.EADDRINUSE)
c = socket.create_connection(e.getsockname()); c.setsockopt(1, 9, 1); i = c.getsockopt(6, 11, 104); ok('tcp info', i[0] == 1, f'mss {struct.unpack_from("I", i, 16)[0]}')
print('net BAD ' + ', '.join(bad) if bad else 'net ok')
