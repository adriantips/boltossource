# A program stopped by its tracer stays stopped, however many signals rain on it, and nobody may say it's gone.
import ctypes, errno, os, signal, sys, threading, time
c = ctypes.CDLL(None, use_errno=True); c.ptrace.argtypes = [ctypes.c_long, ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p]; c.ptrace.restype = ctypes.c_long
bad = {}; R = ctypes.create_string_buffer(512)
def pt(op, pid, a=0, d=0):
    ctypes.set_errno(0); r = c.ptrace(op, pid, a, d); e = ctypes.get_errno()
    if r < 0 and e: bad[errno.errorcode[e]] = bad.get(errno.errorcode[e], 0) + 1
    return r
def kid():
    signal.signal(signal.SIGUSR1, lambda *a: None); signal.signal(signal.SIGWINCH, lambda *a: None)
    if len(sys.argv) > 1:                                        # threads that come and go, each one stops for the tracer
        while 1:
            t = [threading.Thread(target=time.sleep, args=(.0005,)) for _ in range(4)]; [x.start() for x in t]; [x.join() for x in t]
    while 1: time.sleep(.001)
p = os.fork()
if not p: kid()
time.sleep(.2); pt(0x4206, p, 0, 8 | 0x100000); rain = os.fork()
if not rain:
    while 1:
        for s in (signal.SIGUSR1, signal.SIGWINCH, signal.SIGCONT):
            try: os.kill(p, s)
            except OSError: os._exit(0)
pt(0x4207, p); stops = 0; end = time.time() + 6; seen = set()
while time.time() < end:
    w, s = os.waitpid(-1, 0x40000000)
    if not os.WIFSTOPPED(s): continue
    stops += 1; seen.add(w)
    for _ in range(20): pt(12, w, 0, ctypes.addressof(R))
    sig = os.WSTOPSIG(s); pt(7, w, 0, 0 if s >> 16 or sig == signal.SIGTRAP else sig)
os.kill(rain, 9); os.kill(p, 9)
print('ptstop', 'ok' if not bad and stops > 200 else f'FAIL {bad}', stops, 'stops', len(seen), 'threads')
