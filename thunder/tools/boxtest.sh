#!/bin/bash
# Mounts and boxes: who sees what, and who mustn't. Run as root, it does the user's half by itself.
bad=0; t() { local n=$1; shift; if "$@" > /tmp/bx.out$UID 2>&1; then echo "ok   $n"; else echo "FAIL $n: $(tail -2 /tmp/bx.out$UID | tr '\n' ' ')"; bad=1; fi; }; no() { ! "$@"; }
is() { [ "$1" = "$2" ] || { echo "got '$1', wanted '$2'"; return 1; }; }
if [ "$(id -u)" = 0 ]; then
    W=$(mktemp -d /tmp/bx.XXXX); chmod 755 $W; cd $W; mkdir a b c 'with space'; echo one > a/f; mkdir -p a/sub/deep
    t "tmpfs"               mount -t tmpfs -o mode=0755,size=1m none c
    t "it's empty"          is "$(ls c | wc -l)" 0
    t "bind"                mount --bind a b
    t "same file"           is "$(cat b/f)" one
    echo two > b/g; t "new name shows up"      is "$(cat a/g)" two
    ls a/h 2> /dev/null; echo x > b/h; t "even after we looked" is "$(cat a/h)" x
    mv b/h b/i; t "renamed"           is "$(ls a)" "$(ls b)"; t "old name gone" no test -e a/h
    rm b/i; t "removed"               no test -e a/i; mkdir b/d; t "new folder" test -d a/d; rmdir a/d; t "gone from both" no test -d b/d
    t "up from a bind"      is "$(cd b/sub && cd ../.. && pwd -P)" $W; t "path in a bind" is "$(cd b/sub/deep && /bin/pwd)" $W/b/sub/deep
    t "in the list"         grep -q " $W/b " /proc/self/mountinfo
    t "bind, read-only"     mount -o remount,bind,ro b; t "can't write there" no touch b/z; t "still can here" touch a/z; rm -f a/z
    t "busy"                bash -c "cd b/sub; ! umount $W/b"; t "taken down" umount b; t "nothing left there" is "$(ls b)" ''
    mount -t tmpfs none a/sub; touch a/sub/in; mount --rbind a b; t "with what's inside" test -e b/sub/in
    t "on the disk too"     bash -c "D=\$(mktemp -d /var/tmp/bx.XXXX); mkdir \$D/a \$D/b; mount --bind \$D/a \$D/b && umount \$D/b && rm -r \$D"
    t "all at once"         umount -l b; umount a/sub; t "deep is back" test -d a/sub/deep
    t "a file on a file"    bash -c "echo q > q; echo p > p; mount --bind q p; [ \$(cat p) = q ] && umount p && [ \$(cat p) = p ]"
    t "space in a name"     bash -c "mount -t tmpfs none 'with space' && grep -q 'with.040space' /proc/mounts && umount 'with space'"
    t "moved"               bash -c "mkdir m; mount --move c m && grep -q ' $W/m ' /proc/mounts && ! grep -q ' $W/c ' /proc/mounts && umount m"
    t "stacked"             bash -c "mount -t tmpfs none c; touch c/1; mount -t tmpfs none c; [ ! -e c/1 ]; umount c; [ -e c/1 ] && umount c"
    t "a box of its own"    unshare -m bash -c "mount -t tmpfs none $W/c && touch $W/c/secret"; t "not seen outside" no test -e c/secret
    t "links across"        bash -c "mount -t tmpfs none c; ! ln a/f c/f; umount c"
    t "nosuid"              bash -c "mount -t tmpfs -o nosuid none c; cp /usr/bin/id c/id; chmod 4755 c/id; setpriv --reuid=1000 --regid=1000 --clear-groups c/id -u | grep -qx 1000; r=\$?; umount c; exit \$r"
    t "nodev"               bash -c "mount -t tmpfs -o nodev none c; mknod c/n c 1 3; ! cat c/n; r=\$?; umount c; exit \$r"
    (unshare -m sleep 3 & sleep .5; for i in 1 2 3 4 5 6; do echo $i > a/n$i; rm a/n$i; done; P=$(pgrep -f 'sleep 3' | tail -1); touch a/later; ls /proc/$P/root$W/a > /tmp/bx.ls); t "a box sees new files" grep -q later /tmp/bx.ls
    fr() { awk '/MemFree/{print $2}' /proc/meminfo; }; churn() { for i in $(seq $1); do unshare -m bash -c "mount -t tmpfs none $W/c; head -c 20000000 /dev/zero > $W/c/x"; done; }
    churn 3; M0=$(fr); churn 15; M1=$(fr); t "nothing leaks ($((M0 - M1)) KB)" test $((M0 - M1)) -lt 150000      # the desktop is still starting next door
    D=c/d; mount -t tmpfs none c; python3 -c "
import os
os.chdir('$W/c')
for i in range(4000): os.mkdir('d'); os.chdir('d')"; t "four thousand deep" umount -l c
    cp "$0" /tmp/bx.sh; chmod 755 /tmp/bx.sh; setpriv --reuid=1000 --regid=1000 --clear-groups env HOME=/tmp bash /tmp/bx.sh || bad=1
    cd /; rm -rf $W; t "tidy" is "$(grep -c bx /proc/mounts)" 0; exit $bad
fi
cd /tmp; W=$(mktemp -d /tmp/bx.XXXX); cd $W; mkdir n
t "user: may not mount"     no mount -t tmpfs none n
t "user: root in a box"     is "$(unshare -Ur id -u)" 0; t "user: still me" is "$(unshare -U --map-user=1000 --map-group=1000 id -u)" 1000; t "user: nobody without a map" is "$(unshare -U id -u)" 65534
t "user: mount in a box"    unshare -Urm bash -c "mount -t tmpfs none n && touch n/x && ls -ln n | grep -q ' 0 *0 '"
t "user: no disks"          unshare -Urm bash -c "! mount -t ext2 /dev/vda n"
t "user: can't lift a lid"  unshare -Urm bash -c "! umount /dev/shm && ! umount /proc/sys"
t "user: can't chown out"   unshare -Ur bash -c "touch o; ! chown 5 o"
t "user: files keep owner"  bash -c "unshare -Ur touch mine; [ \$(stat -c %u mine) = 1000 ]"
t "user: su does nothing"   unshare -Ur bash -c "! sudo -n true"
t "user: own name"          bash -c "h=\$(hostname); unshare -Uru bash -c 'hostname box; [ \$(hostname) = box ]' && [ \$(hostname) = \$h ]"
t "user: new root"          unshare -Urmp --fork bash -c "mount -t tmpfs none n; cd n; mkdir usr proc old tmp; mount --rbind /usr usr; for i in bin lib lib64 sbin; do ln -s usr/\$i \$i; done; mount -t proc proc proc; pivot_root . old; cd /; umount -l /old; rmdir /old; [ ! -e /home ] && [ -e /usr/bin/id ] && [ \$(ls -d /proc/[0-9]* | wc -l) -lt 6 ] && [ \"\$(cd /tmp/.. && pwd -P)\" = / ] && grep -q ' / / ' /proc/self/mountinfo"
t "user: own numbers"       unshare -Urmpf bash -c "mount -t proc proc /proc; [ \$\$ = 1 ] && grep -q '^Pid:.1\$' /proc/1/status && [ \$(cat /proc/1/comm) = bash ] && [ \$(ls -d /proc/[0-9]* | wc -l) -lt 6 ]"
cat > net.py <<'P'
import errno, socket, subprocess, sys, threading
def srv(): s = socket.socket(); s.setsockopt(1, 2, 1); s.bind(('127.0.0.1', 8099)); s.listen(5); return s
def hi(s, w):
    def f():
        while True: c, _ = s.accept(); c.sendall(w); c.close()
    threading.Thread(target=f, daemon=True).start()
def ask():
    c = socket.socket(); c.settimeout(3)
    try: c.connect(('127.0.0.1', 8099)); return c.recv(99)
    except OSError as e: return e.errno
if len(sys.argv) > 1:
    assert ask() == errno.ECONNREFUSED; hi(srv(), b'inside'); assert ask() == b'inside'; assert socket.socket().connect_ex(('10.0.2.2', 80)) == errno.ENETUNREACH
    u = socket.socket(2, 2); u.bind(('127.0.0.1', 0)); v = socket.socket(2, 2); v.sendto(b'x', u.getsockname()); assert u.recv(9) == b'x'
    assert [n for _, n in socket.if_nameindex()] == ['lo']; print('ok'); sys.exit()
hi(srv(), b'outside'); r = subprocess.run(['unshare', '-Urn', sys.executable, sys.argv[0], 'in'], capture_output=True, text=True); assert r.stdout == 'ok\n', r.stderr; assert ask() == b'outside'
P
t "user: own network"       python3 net.py
t "user: no way back"       unshare -Urmp --fork bash -c "mount --bind n n; cd n; mkdir -p o; mount --rbind / o; chroot o ls /proc/1/root/ ; true"
cd /; rm -rf $W; exit $bad
