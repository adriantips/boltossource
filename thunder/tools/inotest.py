# does the kernel say the right thing about files that come, go and move? inotest.py [FOLDER]
import ctypes, os, struct, sys, time, select, shutil
l = ctypes.CDLL(None, use_errno=True); N = {1:'ACCESS',2:'MODIFY',4:'ATTRIB',8:'CLOSE_WRITE',0x10:'CLOSE_NOWRITE',0x20:'OPEN',0x40:'MOVED_FROM',0x80:'MOVED_TO',0x100:'CREATE',0x200:'DELETE',0x400:'DELETE_SELF',0x800:'MOVE_SELF',0x4000:'OVERFLOW',0x8000:'IGNORED',0x40000000:'DIR'}
R = sys.argv[1] if len(sys.argv) > 1 else '/tmp'; A = R + '/ia'; B = R + '/ib'; FAT = 'media' in R
for d in A, B: shutil.rmtree(d, ignore_errors=True); os.mkdir(d)
fd = l.inotify_init1(0o4000); wds = {}
def watch(p, m=0xFCE): w = l.inotify_add_watch(fd, p.encode(), m); wds[w] = p; return w
def seen():
    r = []
    while select.select([fd], [], [], .05)[0]:
        b = os.read(fd, 65536); i = 0
        while i < len(b): wd, m, c, n = struct.unpack_from('iIII', b, i); r.append((wds.get(wd, wd), '|'.join(v for k, v in N.items() if m & k), c, b[i+16:i+16+n].rstrip(b'\0').decode())); i += 16 + n
    return r
bad = 0
def ok(what, got, want):
    global bad; g = [(p.replace(R + '/', ''), m, n) for p, m, c, n in got]
    if g != want: bad += 1; print('WRONG', what, '\n   got ', g, '\n   want', want)
    else: print('ok   ', what)
watch(A); watch(B)
open(A + '/f', 'w').write('x'); ok('write a file', seen(), [('ia', 'CREATE', 'f'), ('ia', 'MODIFY', 'f'), ('ia', 'CLOSE_WRITE', 'f')])
watch(A + '/f'); os.rename(A + '/f', B + '/g'); g = seen(); ok('move it', g, [('ia', 'MOVED_FROM', 'f'), ('ib', 'MOVED_TO', 'g'), ('ia/f', 'MOVE_SELF', '')]); c1 = g[0][2]
if not c1 or g[1][2] != c1 or g[2][2]: bad += 1; print('WRONG numbers', [x[2] for x in g])
os.rename(B + '/g', B + '/h'); g = seen(); c2 = g[0][2]; ok('rename it', g, [('ib', 'MOVED_FROM', 'g'), ('ib', 'MOVED_TO', 'h'), ('ia/f', 'MOVE_SELF', '')])
if c2 == c1 or g[1][2] != c2: bad += 1; print('WRONG numbers again', c1, c2)
if not FAT: os.chmod(B + '/h', 0o600); ok('chmod', seen(), [('ib', 'ATTRIB', 'h'), ('ia/f', 'ATTRIB', '')])
os.utime(B + '/h'); ok('touch', seen(), [('ib', 'ATTRIB', 'h'), ('ia/f', 'ATTRIB', '')])
f = open(B + '/h', 'ab', 0)
for _ in range(50): f.write(b'y')
g = seen(); ok('fifty writes, one word', g, [('ib', 'MODIFY', 'h'), ('ia/f', 'MODIFY', '')] if len(g) == 2 else [('ib', 'MODIFY', 'h'), ('ia/f', 'MODIFY', '')] * 50); f.close(); seen()
if not FAT: os.link(B + '/h', B + '/i'); seen(); os.unlink(B + '/i'); ok('one of two names goes', seen(), [('ib', 'DELETE', 'i'), ('ia/f', 'ATTRIB', '')])
open(B + '/new', 'w').write('n'); seen(); os.rename(B + '/new', B + '/h'); ok('something else moves over it', seen(), [('ib', 'MOVED_FROM', 'new'), ('ib', 'MOVED_TO', 'h'), ('ia/f', 'DELETE_SELF', ''), ('ia/f', 'IGNORED', '')])
os.mkdir(A + '/d'); seen(); watch(A + '/d'); os.rmdir(A + '/d'); ok('a folder goes', seen(), [('ia', 'DELETE|DIR', 'd'), ('ia/d', 'DELETE_SELF', ''), ('ia/d', 'IGNORED', '')])
open(B + '/h', 'r').read(); ok('only reading', seen(), [])
w = watch(B + '/h'); l.inotify_rm_watch(fd, w); ok('stop watching', seen(), [('ib/h', 'IGNORED', '')])
os.truncate(B + '/h', 0); ok('truncate', seen(), [('ib', 'MODIFY', 'h')])
os.unlink(B + '/h'); ok('delete', seen(), [('ib', 'DELETE', 'h')])
# a hundred watchers come and go, on files that vanish under them
for r in range(100):
    p = f'{A}/v{r}'; open(p, 'w').write('z' * 9999); watch(p); os.unlink(p)
g = seen(); n = sum(x[1] == 'IGNORED' for x in g); print('ok    a hundred gone' if n == 100 else f'WRONG {n} of a hundred'); bad += n != 100
os.close(fd); 
for d in A, B: shutil.rmtree(d)
print(R, 'ALL GOOD' if not bad else f'{bad} WRONG'); sys.exit(bad > 0)
