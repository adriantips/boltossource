cd /tmp
t() { n=$1; shift; o=$(timeout 20 bash -c "$1" 2>&1); [ "$o" = "$2" ] && echo "ok   $n" || echo "FAIL $n: got <$o> want <$2>"; }
t procsub 'cat <(echo sub) | tr a-z A-Z' SUB
t fifo 'rm -f f; mkfifo f; echo x > f & cat f; wait; rm f' x
t pipe-big 'head -c 3000000 /dev/zero | cat | wc -c' 3000000
t sigpipe 'yes | head -2 | tr -d "\n"' yy
t trap 'trap "echo got" USR1; kill -USR1 $$; echo end' $'got\nend'
t bg 'sleep 0.2 & wait $!; echo $?' 0
t kill 'sleep 9 & kill $!; wait $! 2>/dev/null; echo $?' 143
t symlink 'ln -sf /etc/passwd l; readlink l; test -L l && echo L; rm l' $'/etc/passwd\nL'
t hardlink 'echo a > h1; ln h1 h2; stat -c %h h2; rm h1; cat h2; rm h2' $'2\na'
t rename 'mkdir -p d1/a; mv d1 d2; ls d2; rmdir d2/a d2; ls -d d2 2>/dev/null; echo done' $'a\ndone'
t perm 'touch p; chmod 640 p; stat -c %a p; rm p' 640
t append 'echo 1 > ap; echo 2 >> ap; cat ap; rm ap' $'1\n2'
t sparse 'truncate -s 1M sp; stat -c %s sp; md5sum < sp; rm sp' $'1048576\nb6d81b360a5672d80c27430f39153e2c  -'
t cwd 'cd /usr/share && pwd && cd .. && pwd' $'/usr/share\n/usr'
t awk 'seq 1 1000 | awk "{s+=\$1} END {print s}"' 500500
t find 'find /etc -maxdepth 1 -name passwd' /etc/passwd
t tar 'tar c /etc 2>/dev/null | tar t | grep -c "etc/passwd$"' 1
t py-thread 'python3 -c "
import threading
r=[]
def f(i): r.append(i*i)
ts=[threading.Thread(target=f,args=(i,)) for i in range(20)]
[x.start() for x in ts]; [x.join() for x in ts]; print(sum(r))"' 2470
t mincore 'python3 -c "
import mmap,os,ctypes as C
L=C.CDLL(None)
def core(m): n=len(m)//4096; v=(C.c_ubyte*n)(); r=L.mincore(C.c_void_p(C.addressof(C.c_char.from_buffer(m))),C.c_size_t(len(m)),v); return r,list(v)
m=mmap.mmap(-1,12288); print(*core(m)); m[4096]=1; print(core(m)[1][:2])
f=os.open(\"/var/tmp/mc\",os.O_RDWR|os.O_CREAT); os.write(f,b\"x\"*4096); os.fsync(f); m=mmap.mmap(f,4096); print(*core(m)); os.posix_fadvise(f,0,0,4); print(*core(m)); m[0]; print(*core(m)); os.unlink(\"/var/tmp/mc\")"' $'0 [0, 0, 0]\n[0, 1]\n0 [1]\n0 [0]\n0 [1]'
t py-sock 'python3 -c "
import socket,os
a,b=socket.socketpair(); a.sendall(b\"hey\"); print(b.recv(9).decode())
s=socket.socket(socket.AF_UNIX); s.bind(\"/tmp/u\"); s.listen(); c=socket.socket(socket.AF_UNIX); c.connect(\"/tmp/u\"); d,_=s.accept(); r,w=os.pipe()
socket.send_fds(c,[b\"x\"],[w]); m,f,_,_=socket.recv_fds(d,9,4); os.write(f[0],b\"fd\"); print(os.read(r,9).decode()); os.unlink(\"/tmp/u\")"' $'hey\nfd'
t py-mmap 'python3 -c "
import mmap
m=mmap.mmap(-1,1<<20); m[5]=7; print(m[5]); open(\"mm\",\"wb\").write(b\"a\"*8192); f=open(\"mm\",\"r+b\"); m=mmap.mmap(f.fileno(),0); m[4096]=66; m.flush(); print(open(\"mm\",\"rb\").read()[4095:4098])"; rm mm' $'7\nb'"'"'aBa'"'"
t py-fork 'python3 -c "
import os
p=os.fork()
if p==0: os._exit(7)
print(os.waitpid(p,0)[1]>>8)"' 7
t py-mp 'python3 -c "
import multiprocessing as m
def f(x): return x*x
if __name__==\"__main__\":
    with m.Pool(3) as p: print(sum(p.map(f,range(50))))"' 40425
t py-float 'python3 -c "import math;print(round(math.sin(1)*1e6), sum(i*.5 for i in range(1000)))"' '841471 249750.0'
t py-async 'python3 -c "
import asyncio
async def f(i): await asyncio.sleep(.01); return i
async def m(): print(sum(await asyncio.gather(*[f(i) for i in range(100)])))
asyncio.run(m())"' 4950
t py-subp 'python3 -c "import subprocess;print(subprocess.run([\"wc\",\"-c\"],input=b\"x\"*100000,capture_output=True).stdout.decode().strip())"' 100000
t py-sigalrm 'python3 -c "
import signal,time
signal.signal(signal.SIGALRM,lambda *a: print(\"alarm\")); signal.setitimer(signal.ITIMER_REAL,.1); time.sleep(.3)"' alarm
t py-epoll 'python3 -c "
import select,os
r,w=os.pipe(); e=select.epoll(); e.register(r,select.EPOLLIN); print(len(e.poll(.05))); os.write(w,b\"a\"); print(len(e.poll(1)))"' $'0\n1'
t py-pty 'python3 -c "
import pty,os
p,f=pty.fork()
if p==0: os.execvp(\"tty\",[\"tty\"])
print(os.read(f,99).decode().strip())"' /dev/pts/0
t segv '{ python3 -c "import ctypes; ctypes.string_at(0)" 2>/dev/null; } 2> /dev/null; echo $?' 139
t flock 'flock lk echo locked; rm lk' locked
t date 'date -d @0 +%Y' 1970
t dd 'dd if=/dev/urandom bs=4k count=16 2>/dev/null | wc -c' 65536
t proc 'ls /proc/self/fd | wc -l' 4
t gzip 'head -c 200000 /usr/bin/bash | gzip | gunzip | cmp - <(head -c 200000 /usr/bin/bash) && echo same' same
t tmpfile 'python3 -c "
import os
for d in (\"/tmp\", \"/dev/shm\", \"/root\"):
    f=os.open(d,os.O_TMPFILE|os.O_RDWR,0o640); os.write(f,b\"hi\"); n=os.fstat(f).st_nlink; p=d+\"/named\"; os.link(f\"/proc/self/fd/{f}\",p,src_dir_fd=f); os.close(f); s=os.stat(p); print(n,s.st_nlink,oct(s.st_mode)[-3:],open(p).read()); os.unlink(p)
a=os.statvfs(\"/root\").f_bfree; f=os.open(\"/root\",os.O_TMPFILE|os.O_RDWR); os.write(f,bytes(9000000)); os.fsync(f); m=os.statvfs(\"/root\").f_bfree; os.close(f); print(a-m>2000, a-os.statvfs(\"/root\").f_bfree<100)"' $'0 1 640 hi\n0 1 640 hi\n0 1 640 hi\nTrue True'
t chmod-link 'mkdir q; ln -s /nowhere q/l; tar c q | tar x -C /var/tmp; readlink /var/tmp/q/l; rm -r q /var/tmp/q' /nowhere
t sudo-ask 'python3 -c "
import pty,os,time
p,f=pty.fork()
if p==0: os.execvp(\"sudo\",[\"sudo\",\"sh\",\"-c\",\"echo well; read x; echo got=\$x\"])
b=b\"\"
while b\"well\" not in b: b+=os.read(f,99)
os.write(f,b\"y\\r\"); b=b\"\"
while b\"got=\" not in b or b[-1:]!=b\"\\n\": b+=os.read(f,99)
print(b.decode().split()[-1])"' got=y
echo finished
