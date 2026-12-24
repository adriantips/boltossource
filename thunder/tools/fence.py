# openat2: does a path stay where it was told to?
import ctypes, os, struct, tempfile, errno
c = ctypes.CDLL(None, use_errno=True)
def o(d, p, how, fl=os.O_PATH, mode=0, tail=b''):
    b = struct.pack('QQQ', fl, mode, how) + tail; r = c.syscall(437, d, p.encode(), b, len(b))
    if r < 0: return errno.errorcode[ctypes.get_errno()]
    s = os.readlink(f'/proc/self/fd/{r}'); os.close(r); return s
w = tempfile.mkdtemp(); os.makedirs(w + '/in/usr/bin'); open(w + '/in/f', 'w').close(); d = os.open(w + '/in', os.O_PATH); u = os.open(w + '/in/usr', os.O_PATH)
os.symlink('/usr', w + '/in/abs'); os.symlink('../../..', w + '/in/up'); os.symlink('f', w + '/in/l'); os.symlink('/proc/self/exe', w + '/in/m')
I, B, X, M, L = 16, 8, 1, 2, 4; i = w + '/in'; bad = 0
for n, got, want in [('root', o(d, '/usr', I), i + '/usr'), ('root itself', o(d, '/', I), i), ('dots stop', o(d, '../../../usr', I), i + '/usr'), ('link in root', o(d, 'abs/bin', I), i + '/usr/bin'), ('link up', o(d, 'up/usr', I), i + '/usr'),
    ('beneath', o(d, 'usr/bin', B), i + '/usr/bin'), ('beneath abs', o(d, '/usr', B), 'EXDEV'), ('beneath up', o(d, 'usr/../..', B), 'EXDEV'), ('beneath back', o(d, 'usr/../f', B), i + '/f'), ('beneath link', o(d, 'abs', B), 'EXDEV'), ('beneath ok link', o(d, 'l', B), i + '/f'),
    ('no links', o(d, 'l', L), 'ELOOP'), ('no links but look', o(d, 'l', L, os.O_PATH | os.O_NOFOLLOW), i + '/l'), ('no links plain', o(d, 'usr/bin', L), i + '/usr/bin'), ('magic', o(-100, '/proc/self/exe', M), 'ELOOP'), ('magic fine', o(-100, '/proc/self/exe', 0)[:4], '/usr'), ('not magic', o(d, 'l', M), i + '/f'),
    ('one mount', o(-100, '/proc/self', X), 'EXDEV'), ('one mount ok', o(-100, '/usr/bin', X), '/usr/bin'), ('new file', o(d, '/usr/new', I, os.O_CREAT | os.O_WRONLY, 0o600), i + '/usr/new'), ('both', o(d, 'f', I | B), 'EINVAL'), ('unknown', o(d, 'f', 64), 'EINVAL'), ('mode', o(d, 'f', 0, 0, 0o600), 'EINVAL'), ('longer', o(d, 'f', 0, 0, 0, bytes(8)), i + '/f'), ('longer still', o(d, 'f', 0, 0, 0, b'1' * 8), 'E2BIG'), ('not a folder', o(os.open(i + '/f', 0), 'x', I), 'ENOTDIR'), ('no fd', o(99, 'x', I), 'EBADF')]:
    if got != want: bad += 1; print('FAIL', n, got, 'not', want)
print('fence', 'ok' if not bad else 'bad')
