#!/bin/bash
# Everything we can check without a PC, two emulators at a time. test.sh [NAME..] does just those, test.sh list names them.
# One line each, and the long story goes to build/thunder/test/NAME.txt.
cd "$(dirname "$0")/.."; export TH_OUT=${TH_OUT:-build/thunder}; O=$TH_OUT/test; mkdir -p "$O"; ISO=${ISO:-$TH_OUT/thunderos.iso}
ALL="speed cards oddcards wifis hid hda kernel8 kernel1 memory crash locks clock eject sticks screens cardrom cable rescue cuts usb bios-sata uefi-nvme bios-nvme uefi-sata windows"
g() { python3 thunder/tools/live.py --tag "test/$T" "$@"; }

tools() { tar --no-xattrs --no-mac-metadata -cf "$O/$T.tar" -C thunder/tools $(cd thunder/tools; ls *.c *.h *.sh *.py) && dd if=/dev/zero bs=1024k count=1 >> "$O/$T.tar" 2> /dev/null; }

# The tools, compiled and run by ThunderOS itself. TIMES stretches the ones that run for as long as you let them.
kernel() {
    local cpus=$1 s=$((${TIMES:-1} * 8)) bad=0 n secs c
    tools
    g up -n "$cpus" -m 4G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0 root=/dev/vdb" -q "-drive format=raw,file=$O/$T.tar,if=virtio,readonly=on" || return 1
    g sh 'mkdir -p /tmp/t; tar xf /dev/vda -C /tmp/t --no-same-owner 2>/dev/null; cd /tmp/t; F="-O2 -mavx2 -static -w"; for f in stress sandbox jumpstress codestress regstress; do gcc $F -pthread $f.c -o $f || echo "cc $f"; done; for f in mmstress filestress wakestress; do gcc $F -ffreestanding -fno-stack-protector -nostdlib $f.c -o $f || echo "cc $f"; done; chmod -R a+rX /tmp/t; ls *stress sandbox | wc -l' 240
    while IFS='|' read -r n secs c; do
        echo "--- $n"; if g sh "cd /tmp/t; $c" "$secs"; then echo "+++ $n ok"; else echo "+++ $n FAILED"; bad=1; fi < /dev/null
    done <<X
system calls|240|bash syscheck.sh > o; cat o; ! grep -q ^FAIL o && grep -q finished o
threads|240|./stress
memory|200|./mmstress $s | tee o; grep -q "mm ok" o
files|200|./filestress $s | tee o; grep -q "files ok" o
wakeups|200|./wakestress $s | tee o; grep -q "wake ok" o
registers|200|./regstress $s
jumps|200|./jumpstress $s
fresh code|200|./codestress $s
browser sandbox|120|setpriv --reuid=1000 --regid=1000 --clear-groups ./sandbox
network|240|python3 nettest.py | tee o; grep -q "net ok" o
boxes|240|python3 nstest.py | tee o; grep -q "boxes ok" o
mounts|240|bash \$PWD/boxtest.sh
handles on programs|60|python3 pidfd.py | tee o; grep -q "pidfd ok" o
held by a debugger|60|python3 ptstop.py | tee o; grep -q "ptstop ok" o
so are its threads|60|python3 ptstop.py threads | tee o; grep -q "ptstop ok" o
mounts at once|120|bash mntstress.sh $s | tee o; ! grep -q BAD o
watched folders|120|python3 inotest.py /tmp && python3 inotest.py /root && python3 inostress.py $s
nothing in the log|20|dmesg | grep -iE "stopped|BUG|error at sector|bad page" ; [ \$? = 1 ]
X
    g down; return $bad
}

# Install from the stick, start from the disk, look around, shut down, and see that the disk was left tidy.
install() {
    local fw=$1 bus=$2 d=$O/$T.img u= m=2500M list=; [ "$fw" = uefi ] && { u=--uefi; list="grep -q ThunderOS /sys/kernel/thunder/bootlist;"; }; [ -n "$3" ] && m=5G; rm -f "$d"; [ -n "$3" ] && python3 thunder/tools/windisk.py "$d" || truncate -s 14G "$d" 2>/dev/null || python3 -c "open('$d','wb').truncate(14<<30)"
    g up --iso usb -i "$ISO" $u --disk "$d" --bus "$bus" -m $m -n 4 -w 120 || return 1
    g sh "n=\$(cd /sys/block; ls | grep -E '^(sd|nvme)' | head -1); echo '{\"disk\":\"'\$n'\",\"how\":\"$3\",\"user\":\"tester\",\"name\":\"Test Er\",\"password\":\"thunder-test\",\"host\":\"testbox\",\"auto\":true,\"zone\":\"Europe/Berlin\",\"keyboard\":\"de\"}' > /tmp/q; /usr/lib/thunder/install run < /tmp/q" 900 || return 1
    g sh poweroff 5; sleep 8; g down
    [ -z "$3" ] || python3 thunder/tools/windisk.py "$d" check || return 1
    [ -z "$3" ] || { g up --iso none $u --same --disk "$d" --bus "$bus" -m 1G -n 2 -w 1 > /dev/null; g until 262a31 5000 60; g shot "$O/$T.menu.png"; g key down; sleep .5; g key ret; for i in $(seq 40); do grep -q "WINDOWS STARTED" "$O/$T.log" && break; sleep .5; done; grep -q "WINDOWS STARTED" "$O/$T.log" || { echo "FAIL the menu didn't start Windows"; return 1; }; g down; }
    g up --iso none $u --same --disk "$d" --bus "$bus" -m $m -n 4 -w 120 || return 1
    g sh "set -e; $list "'id tester; [ "$(cat /etc/hostname)" = testbox ]; date +%Z | grep -q CE; mount | grep " / "; for i in $(seq 60); do pgrep -u tester labwc > /dev/null && pgrep -u tester thunder-shell > /dev/null && break; sleep 1; done; pgrep -u tester thunder-shell; ! dmesg | grep -i "cleanly\|stopped"; echo kept > /home/tester/note' 90 || return 1
    g shot "$O/$T.png"; g sh poweroff 5; sleep 8; g down
    g up --iso none $u --same --disk "$d" --bus "$bus" -m $m -n 4 -w 120 || return 1
    g sh 'grep kept /home/tester/note && ! dmesg | grep -i "cleanly"' 20; local r=$?; g sh poweroff 5; sleep 6; g down; rm -f "$d"; return $r
}

# A PC with 1 GB and programs that want much more. Honest ones get it, greedy ones get closed, and the desktop keeps answering. Then once more with everything squeezed all the time.
memory() {
    local b=0 w s=$((${TIMES:-1} * 20)) q="-drive format=raw,file=$O/$T.tar,if=virtio,readonly=on"; tools
    g up -n 4 -m 1G -r "${TH_DEV:-build/thunder/dev.img}" -c "single shell=ttyS0 root=/dev/vdb" -q "$q" -w 60 || return 1
    g sh "mkdir -p /tmp/t; tar xf /dev/vda -C /tmp/t --no-same-owner 2>/dev/null; cd /tmp/t; gcc -O2 -w memfull.c -o memfull; chmod -R a+rX /tmp/t; sleep 5; ./memfull 1500 $s | tee o; ./memfull 1400 $s 4 | tee -a o; [ \$(grep -c 'memfull ok' o) = 2 ] && grep closed=0 /sys/kernel/thunder/memory" 300 || { echo "FAIL big programs"; b=1; }
    g sh 'cd /tmp/t; python3 memhog.py $PWD/memfull 3 | tee o; grep -q "hog ok" o && ! dmesg | grep -iE "stopped|bad page|broken"' 280 || { echo "FAIL greedy programs"; b=1; }
    g sh 'cd /tmp/t; p=$(pgrep -x thunder-shell); [ -n "$p" ] || exit 1; for i in 1 2 3 4; do ./memfull 1 1 1 grow & done; wait; dmesg | grep "full. Closing" | tail -6; [ "$(pgrep -x thunder-shell)" = "$p" ] && pgrep -x labwc && ! dmesg | grep "Closing thunder"' 200 || { echo "FAIL greedy programs of root, and the desktop had to go"; b=1; }
    g down; g up -n 4 -m 1G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0 squeeze root=/dev/vdb" -q "$q" || return 1
    g sh "mkdir -p /tmp/t; tar xf /dev/vda -C /tmp/t --no-same-owner 2>/dev/null; cd /tmp/t; F='-O2 -mavx2 -static -w'; gcc \$F -pthread stress.c -o stress; gcc \$F -pthread regstress.c -o regstress; gcc \$F memfull.c -o memfull; gcc \$F -ffreestanding -fno-stack-protector -nostdlib mmstress.c -o mmstress; (./mmstress 8; ./stress; ./regstress 8; ./memfull 900 $s 2) | tee o; grep -q 'mm ok' o && grep -q 'registers ok' o && grep -q '^0 bad' o && grep -q 'memfull ok' o && ! dmesg | grep -iE 'stopped|bad page|broken'" 400 || { echo "FAIL always squeezing"; b=1; }
    g down; return $b
}

# Every network card there's something to try it on: the emulator's own, then the pretend ones and everything that plugs into USB.
cards() { python3 thunder/test/nics.py own; }
wifis() { [ -x build/.tools/qemu/bin/qemu-pretend ] && [ -d build/wsrc/intel-fw ] || return 77; python3 thunder/test/wifis.py; }
oddcards() { [ -x build/.tools/qemu/bin/qemu-pretend ] || return 77; python3 thunder/test/nics.py pretend usb; }

# Breaks on purpose, four ways. It has to say why, come back by itself, and still know what happened.
crash() {
    local w b=0; g up -n 4 -m 2G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0 again" || return 1
    for w in now:10 hang:28 circle:42; do
        g sh "echo ${w%:*} > /sys/kernel/thunder/crash" ${w#*:} > /dev/null 2>&1; w=${w%:*}; if g sh 'cat /sys/kernel/thunder/crash /var/log/thunder/crash* 2>/dev/null | grep -A3 "ThunderOS stopped" | tail -4; [ $(cut -d. -f1 /proc/uptime) -lt 30 ] && cat /sys/kernel/thunder/crash /var/log/thunder/crash* 2>/dev/null | grep -q "ThunderOS stopped"' 30; then echo "+++ $w: came back"; else echo "+++ $w FAILED"; b=1; fi
        g sh 'rm -f /var/log/thunder/crash*; echo clear > /sys/kernel/thunder/crash' 10
    done; g down; return $b
}

# The screen for bad days, all of it by keyboard: check the disk, make a new password, save a report, then start as if nothing happened.
rescue() {
    [ -f "$TH_OUT/root.img" ] || return 77
    k() { local x; for x in "$@"; do g key "$x"; sleep .25; done; }
    g up -n 4 -m 2G -r "$TH_OUT/root.img" -c "rescue shell=ttyS0" -w 6 > /dev/null; g shot "$O/$T.1.png"
    k down ret; sleep 15; g shot "$O/$T.2.png"; k ret down down down ret ret; sleep 4; g shot "$O/$T.3.png"; k ret down ret; sleep 45; g shot "$O/$T.4.png"; k ret up up up up up ret; sleep 12
    g sh 'for i in $(seq 40); do pgrep labwc > /dev/null && break; sleep 1; done; pgrep labwc && mount | grep " on / " | grep -q "(rw" && ls /var/log/thunder | grep "start.txt" && [ $(($(date +%s) - $(stat -c %Y /etc/shadow))) -lt 300 ] && ! dmesg | grep -i "stopped"' 60; local r=$?; g down; return $r
}

# What the kernel must never be able to do: each of these has to stop it. And what a program may still ask.
locks() {
    local w b=0; for w in peek run write write2 data smash; do
        g up -n 2 -m 1G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0" > /dev/null || return 1
        g sh "echo $w > /sys/kernel/thunder/crash" 3 > /dev/null; if grep -aq "ThunderOS stopped" "$O/$T.log" && ! grep -aq "should have stopped" "$O/$T.log"; then echo "+++ $w: $(grep -a 'ThunderOS stopped' "$O/$T.log" | cut -c1-90)"; else echo "+++ $w FAILED"; b=1; fi; g down
    done; return $b
}

# The board says 2031, the internet knows better. Then the board has to know as well, unless Windows is around.
clock() {
    [ -f "$TH_OUT/root.img" ] || return 77; local w b=0; for w in utc local; do
        g up -n 4 -m 2G -r "$TH_OUT/root.img" -c "nodesktop shell=ttyS0" -q "-rtc base=2031-05-04T03:02:01" > /dev/null || return 1
        g sh "date +%Y; printf 'auto\nrtc=$w\n' > /etc/thunder/clock; ln -sf /usr/share/zoneinfo/Asia/Tokyo /etc/localtime; for i in \$(seq 60); do [ \$(date +%Y) = 2031 ] || break; sleep 1; done; cat /run/log/clock.log; date -u +%s" 90 | tee "$O/$T.o"; local t=$(tail -1 "$O/$T.o" | tr -dc 0-9); [ $(($(date +%s) - ${t:-0})) -lt 5 ] && [ $((${t:-0} - $(date +%s))) -lt 5 ] || { echo "$w FAILED: ${t:-nothing}"; b=1; }; g down
    done; return $b
}

# In, copy, "may I pull it out?", no while a file is open, yes after, out, in again, and everything is still on it.
eject() { eject1 && return; [ -e "$O/$T.dead" ] && { echo 'QEMU hung, not ThunderOS. Once more'; eject1; }; }
eject1() {
    local d=$O/$T.img; rm -f "$d"; python3 -c "import struct; f = open('$d', 'wb'); f.truncate(200 << 20); f.seek(446); f.write(struct.pack('<B3sB3sII', 0, b'\xfe\xff\xff', 12, b'\xfe\xff\xff', 2048, 407552)); f.seek(510); f.write(b'\x55\xaa')"
    mon() { printf "$1\n" | nc -U -w1 "$O/$T.mon" > /dev/null; }; tools
    rm -f "$O/$T.dead"; awake() { printf 'info status\n' | nc -U -w5 "$O/$T.mon" | grep -q running || touch "$O/$T.dead"; }        # on a Mac, QEMU sometimes goes deaf when a drive is taken away
    g up -n 4 -m 2G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0 root=/dev/vdb" -q "-drive format=raw,file=$O/$T.tar,if=virtio,readonly=on -device qemu-xhci,id=x -drive if=none,id=s,format=raw,file=$d -device usb-storage,drive=s,bus=x.0,id=stk,removable=on" || return 1
    g sh 'mkfs.vfat -n HOLIDAY /dev/usb0p1; sleep 4; K=/sys/kernel/thunder/eject; grep "^usb0=.*/media/HOLIDAY$" $K && dd if=/dev/urandom of=/media/HOLIDAY/a bs=1M count=20 && md5sum /media/HOLIDAY/a > /root/sum && tar xf /dev/vda -C /tmp --no-same-owner inotest.py && python3 /tmp/inotest.py /media/HOLIDAY && ! (cd /media/HOLIDAY && echo usb0 > $K) && echo usb0 > $K && ! grep usb0 $K && ! mount | grep HOLIDAY' 60 || return 1
    mon 'device_del stk'; sleep 2; mon "drive_add 0 if=none,id=s2,format=raw,file=$d"; mon 'device_add usb-storage,drive=s2,bus=x.0,id=stk2,removable=on'; sleep 4; g sh 'md5sum -c /root/sum' 20 || { awake; g down; return 1; }
    # and once without asking, in the middle of a copy. The program doing it still has its file open when the stick comes back
    g sh '(head -c 400000000 /dev/zero | tee /media/HOLIDAY/b | (sleep 25; cat > /dev/null); true) 2> /tmp/err & sleep 2' 20; mon 'device_del stk2'; sleep 7; mon "drive_add 0 if=none,id=s3,format=raw,file=$d"; mon 'device_add usb-storage,drive=s3,bus=x.0,id=stk3,removable=on'; sleep 5
    g sh 'md5sum -c /root/sum && echo two > /media/HOLIDAY/two && sync && grep two /media/HOLIDAY/two && [ $(ls /media | wc -l) = 1 ]' 30; local r=$?; [ $r = 0 ] || awake; g down; rm -f "$d"; return $r
}

# A camera card and a stick of every kind, all of them plugged in and busy at once. What's copied has to be the same after coming back in, and Debian's fsck has to like it.
sticks() {
    local d=$O/$T.img q="-device qemu-xhci,id=x" k b=0; python3 thunder/tools/exfat.py "$d.0" && sed 's|  |  /media/CAMERA/|' "$d.0.sum" > "$O/$T.sum" && tar --no-xattrs --no-mac-metadata -cf "$O/$T.tar" -C "$O" "$T.sum" && dd if=/dev/zero bs=1024k count=1 >> "$O/$T.tar" 2> /dev/null
    for k in 0 1 2 3; do [ $k = 0 ] || { rm -f "$d.$k"; python3 -c "open('$d.$k', 'wb').truncate(40 << 20)"; }; q="$q -drive if=none,id=s$k,format=raw,file=$d.$k -device usb-storage,drive=s$k,bus=x.0,port=$((k + 1)),serial=S$k"; done
    g up -n 4 -m 2G -r "${TH_DEV:-build/thunder/dev.img}" -c "nodesktop shell=ttyS0 root=/dev/vdb" -q "-drive format=raw,file=$O/$T.tar,if=virtio,readonly=on $q" || return 1
    is() { if g sh "$2" ${3:-60}; then echo "+++ $1 ok"; else echo "+++ $1 FAILED"; b=1; fi; }
    is "the card shows up" "for i in \$(seq 20); do [ -d /media/CAMERA/DCIM ] && break; sleep 1; done; tar xf /dev/vda -C /root --no-same-owner; sha256sum -c --quiet /root/$T.sum && [ \$(find /media/CAMERA -type f | wc -l) = \$(wc -l < /root/$T.sum) ] && ! touch /media/CAMERA/x"
    is "three kinds of FAT" 'set -- "12 -s 32" "16 -s 4" "32 -s 8"; k=0; for u in usb0 usb1 usb2 usb3; do grep -q "^/dev/$u /media/CAMERA" /proc/mounts && continue; k=$((k + 1)); eval "o=\$$k"; mkfs.vfat -F $o -n FAT${o%% *} /dev/$u > /dev/null || exit 1; done; sleep 5; ls -d /media/FAT12 /media/FAT16 /media/FAT32'
    is "copied to all three at once" 'cp -r /media/CAMERA/. /media/FAT12 & cp -r /media/CAMERA/. /media/FAT16 & cp -r /media/CAMERA/. /media/FAT32 & (for i in $(seq 40); do ls -R /media/CAMERA | md5sum; done | sort -u | wc -l > /tmp/n) & wait; sync; [ "$(cat /tmp/n)" = 1 ]' 200
    is "names stay apart" 'for d in CAMERA FAT12 FAT16 FAT32; do (for i in $(seq 30); do (cd /media/$d; find . | LC_ALL=C sort | md5sum); done | sort -u > /tmp/$d) & done; wait; cat /tmp/CAMERA /tmp/FAT* | sort -u; [ $(cat /tmp/CAMERA /tmp/FAT* | sort -u | wc -l) = 1 ]' 120
    is "still the same after coming back" "for d in FAT12 FAT16 FAT32; do u=\$(grep \" /media/\$d \" /proc/mounts | cut -d' ' -f1); umount /media/\$d || exit 1; fsck.vfat -n \$u > /tmp/f || { cat /tmp/f; exit 1; }; mkdir -p /mnt/\$d; mount \$u /mnt/\$d || exit 1; sed \"s|/media/CAMERA|/mnt/\$d|\" /root/$T.sum | sha256sum -c --quiet || exit 1; done" 120
    is "deleted, and nothing left over" 'for d in FAT12 FAT16 FAT32; do u=$(grep " /mnt/$d " /proc/mounts | cut -d" " -f1); rm -rf /mnt/$d/* && umount /mnt/$d && fsck.vfat -nv $u > /tmp/f || { cat /tmp/f; exit 1; }; tail -1 /tmp/f; done; ! dmesg | grep -iE "stopped|odd"' 120
    g down; [ $b = 0 ] && rm -f "$d".*; return $b
}

# Two monitors. Once with nothing but the firmware's pictures, which is how a PC without a driver for its card does it, and once with a card we can drive.
# Neither monitor says how big it is, so both have to end up at 1920x1080. And the keyboard hangs off a hub that hangs off a hub.
screens() {
    local e=$O/$T.efi b=0; is() { if g sh "$2" ${3:-60}; then echo "+++ $1 ok"; else echo "+++ $1 FAILED"; b=1; fi; }
    mkdir -p "$e/EFI/BOOT" "$e/thunder"; cp "$TH_OUT/k/BOOTX64.EFI" "$e/EFI/BOOT/"; cp "$TH_OUT/k/kernel.bin" "$e/thunder/"; printf 'root=/dev/vda shell=ttyS0 heads=2 gpu=none' > "$e/thunder/cmdline"
    GPU=VGA,xres=1280,yres=800,vgamem_mb=32,id=one g up -n 4 -m 3G --uefi -c "heads=2 gpu=none" -w 90 -q "-drive id=esp,if=none,format=raw,file=fat:rw:$e -device ide-hd,bus=ide.2,drive=esp,bootindex=1 -device bochs-display,id=two,xres=1600,yres=900 -device qemu-xhci,id=x -device usb-hub,bus=x.0,port=1 -device usb-hub,bus=x.0,port=1.2 -device usb-kbd,bus=x.0,port=1.2.3" || return 1
    is "1920x1080 on both when nobody says" 'cat /sys/kernel/thunder/display | grep -v mode=; grep -qx now=1920x1080 /sys/kernel/thunder/display && grep -qx screen2=1920x1080 /sys/kernel/thunder/display'
    is "a keyboard behind two hubs" 'dmesg | grep "keyboard armed"'
    g until any 40 60 one 0 && g until any 40 60 two 0 && echo "+++ a desktop on both ok" || { echo "+++ a desktop on both FAILED"; b=1; }; g shot "$O/$T-1.png" one 0; g shot "$O/$T-2.png" two 0; g down
    GPU=virtio-gpu-pci,max_outputs=2,xres=1280,yres=800,id=card g up -n 4 -m 3G -c "shell=ttyS0 heads=2" || return 1; echo "3200 1080" > "$O/$T.size"
    is "two plugs on one card" 'cat /sys/kernel/thunder/display | grep -v mode=; grep -qx screens=2 /sys/kernel/thunder/display'
    g until any 40 60 card 0 && g until any 40 60 card 1 && echo "+++ a desktop on both of those ok" || { echo "+++ a desktop on both of those FAILED"; b=1; }; g shot "$O/$T-3.png" card 0; g shot "$O/$T-4.png" card 1
    is "and nothing odd in the log" '! dmesg | grep -iE "stopped|odd|BUG|refused"'
    g down; return $b
}

# A PC whose graphics card has its own picture driver, and firmware that never runs it. The loader may try it once, and has to find its way back from a bad one.
cardrom() {
    local e=$O/$T.efi b=0; mkdir -p "$e/EFI/BOOT" "$e/thunder"; cp "$TH_OUT/k/BOOTX64.EFI" "$e/EFI/BOOT/"; cp "$TH_OUT/k/kernel.bin" "$e/thunder/"; printf 'root=/dev/vda shell=ttyS0 gpu=none' > "$e/thunder/cmdline"
    for k in good useless:-DUSELESS stuck:-DUSELESS:-DSTUCK hang:-DHANG; do thunder/test/romgop.sh "$O/$T-${k%%:*}.rom" $(echo "$k" | cut -s -d: -f2- | tr : ' ') 2> /dev/null || return 1; done
    # what the loader is told, the card, what it says about it, how wide the picture is, and what it leaves for the next time
    while read -r c k says w left; do
        printf $c > "$e/thunder/cardrom"; [ $k != hang ] || (sleep 100; g down) &
        GPU=VGA,vgamem_mb=4,id=one,romfile=$O/$T-$k.rom g up -n 2 -m 2G --uefi -c "nodesktop gpu=none" -w 90 -q "-drive id=esp,if=none,format=raw,file=fat:rw:$e -device ide-hd,bus=ide.2,drive=esp,bootindex=1" < /dev/null > /dev/null 2>&1
        if [ $says = restarts ]; then [ "$(cat "$e/thunder/cardrom")" = $left ]; else g sh "grep -qw cardrom=$says /proc/cmdline && grep -q ^now=${w}x /sys/kernel/thunder/display" 20 < /dev/null && [ "$(cat "$e/thunder/cardrom")" = $left ]; fi && echo "+++ $c $k ok" || { echo "+++ $c $k FAILED"; b=1; }; g down 2> /dev/null
    done <<X
t good ok 1856 x
k good kept 1856 k
x good failed 1360 n
n good none 1360 n
t useless none 1360 n
t stuck restarts 0 x
t hang restarts 0 x
X
    [ $b = 0 ] && rm -rf "$O/$T"-*.rom* "$e"; return $b
}

# The network goes away for a second. Nobody should notice. If it stays away, the address goes, and comes back with the cable.
cable() {
    local b=0; mon() { printf "$1\n" | nc -U -w1 "$O/$T.mon" > /dev/null; }; is() { if g sh "$2" ${3:-60}; then echo "+++ $1 ok"; else echo "+++ $1 FAILED"; b=1; fi; }
    NIC=user,model=e1000,id=net g up -n 2 -m 2G -c "nodesktop shell=ttyS0" || return 1; is "an address" 'for i in $(seq 20); do ip -4 addr | grep -q 10.0.2.15 && break; sleep 1; done; ip -4 addr | grep 10.0.2.15'
    g sh '(while :; do ip -4 addr | grep -c 10.0.2.15; sleep .1; done > /tmp/there) & echo' 5; sleep 1; mon 'set_link net off'; sleep 1; mon 'set_link net on'; sleep 3; is "a second without changes nothing" '! grep -qx 0 /tmp/there && [ $(wc -l < /tmp/there) -gt 20 ]'
    mon 'set_link net off'; sleep 9; is "longer than that and it's gone" '! ip -4 addr | grep 10.0.2.15'; mon 'set_link net on'; is "and back again" 'for i in $(seq 20); do ip -4 addr | grep -q 10.0.2.15 && break; sleep 1; done; ip -4 addr | grep 10.0.2.15'; g down; return $b
}

# The USB edition. Somebody moves in, the power goes, the stick goes to another PC, a new system comes, a guest borrows it. Their things have to survive all of that.
usb() {
    local s=$O/$T.img i=${ISO%.iso}-usb.iso b=0; [ -f "$i" ] || return 77; rm -f "$s"; cp -c "$i" "$s" 2> /dev/null || cp "$i" "$s"; python3 -c "open('$s', 'r+b').truncate(15500000000)"
    on() { local n=$1 w=$2; shift 2; echo "--- $n"; g up --iso usb -i "$s" --rw -w 150 -c "shell=ttyS0 $w" "$@"; }
    is() { if g sh "$2" ${3:-60}; then echo "+++ $1 ok"; else echo "+++ $1 FAILED"; b=1; fi; }
    off() { g sh poweroff 5 > /dev/null; sleep ${1:-14}; g down; }
    local there='for i in $(seq 40); do pgrep labwc > /dev/null && break; sleep 1; done; K=/sys/kernel/thunder/keep; grep -q ^ok=3 $K && [ -e /etc/thunder/usb ] && [ ! -e /etc/thunder/live ] && mount | grep "keep1 on /home" && pgrep labwc && ! dmesg | grep -iE "stopped|disk needs|odd"'
    local hers='[ "$(cat /etc/hostname)" = lent ] && grep "^anna:x:1001:" /etc/passwd && grep -q "^anna:.y" /etc/shadow && id anna | grep -q sudo && [ "$(cat /etc/thunder/mine)" = blue ] && cd /home/anna && sha256sum -c sum'
    on "first start, UEFI" "" --uefi -n 4 -m 2G; is "moved in" "$there && grep -q ^news=6 \$K"
    is "her things" 'useradd -m -u 1001 -G sudo,audio -s /bin/bash anna && echo anna:thunder-test | chpasswd && echo lent > /etc/hostname && echo blue > /etc/thunder/mine && cd /home/anna && head -c 40000000 /dev/urandom > big && echo dear diary > diary && sha256sum big diary > sum && chown anna:anna * && mkdir -p /opt/thunder/game && echo hi > /opt/thunder/game/run && echo x > /etc/onlyhere && for i in $(seq 20); do [ -d /media/THUNDEROS ] && break; sleep 1; done; echo photo > /media/THUNDEROS/photo'; off
    on "another PC, BIOS, two cores, 1 GB" "" -n 2 -m 1G; is "all there" "$there && $hers && [ -e /etc/onlyhere ] && grep -q ^news=0 \$K && grep photo /media/THUNDEROS/photo"
    is "saved right before the power goes" 'cd /home/anna && echo last words > last && sync && (for i in $(seq 500); do head -c 900000 /dev/urandom > junk$i; echo $i > /etc/junk$i; done) > /dev/null 2>&1 & sleep 4'; g cut
    on "after the power cut, 5 GB, no network" "" --uefi -n 4 -m 5G -q "-nic none"; is "nothing lost" "$there && $hers && grep last last && grep -q ^news=1 \$K && mount | grep mozilla && ls -ld /home/user/.cache/mozilla | grep -q 'user user'"
    is "a new system next time" 'rm -f /home/anna/junk*; echo reset > /sys/kernel/thunder/keep'; off
    on "a new system" "" -n 4 -m 2G; is "it knows her" "$there && $hers && grep last last && [ ! -e /etc/onlyhere ] && [ -e /opt/thunder/game/run ] && grep -q ^news=2 \$K && cat /run/thunder/news/* && grep photo /media/THUNDEROS/photo"; off
    on "a guest" "guest" --uefi -n 4 -m 2G; is "nothing of hers to see" 'grep -q ^state=off /sys/kernel/thunder/keep && [ ! -e /home/anna ] && [ -e /etc/thunder/live ] && echo hello > /home/user/hello'
    is "and both disks are tidy" 'echo open usb0p4 > /sys/kernel/thunder/keep; for i in 0 1; do e2fsck -fn /dev/keep$i || exit 1; done' 120; g down; [ $b = 0 ] && rm -f "$s"; return $b
}

# The CPU driver only does something on a real Intel, so it gets a pretend one.
speed() { clang -w -o "$O/speed" thunder/test/speed.c && "$O/speed"; }

one() {
    case $T in
    speed) speed;; rescue) rescue;; locks) locks;; clock) clock;; eject) eject;; sticks) sticks;; screens) screens;; cardrom) cardrom;; cable) cable;;
    hid) python3 test/t_hid.py;; hda) python3 test/t_hda.py;;
    cards) cards;; oddcards) oddcards;; wifis) wifis;;
    kernel8) kernel 8;; kernel1) kernel 1;;
    crash) crash;; memory) memory;; cuts) thunder/tools/cut/run.sh -n $((${TIMES:-1} * 40)) -k 20 -j 3 && thunder/tools/cut/run.sh -u -s 500 -n $((${TIMES:-1} * 40)) -k 20 -j 3 && thunder/tools/cut/run.sh -l 60 -s 900 -n $((${TIMES:-1} * 40)) -j 3;;
    usb) usb;;
    bios-sata) install bios ide-hd;; bios-nvme) install bios nvme;; uefi-sata) install uefi ide-hd;; uefi-nvme) install uefi nvme;;
    windows) install uefi nvme beside;;
    *) echo "no test called $T"; return 1;;
    esac
}
if [ "$1" = --one ]; then
    T=$2; t=$SECONDS; one > "$O/$T.txt" 2>&1; r=$?; [ ! -e "$O/$T.pid" ] || g down; case $r in 0) w="ok  ";; 77) w="skip";; *) w=FAIL;; esac
    printf '%s  %-12s %4ds  %s\n' "$w" "$T" $((SECONDS - t)) "$([ $r = 0 ] || { grep -E 'FAILED|FAIL |BAD|fail |no prompt|no answer|yet$' "$O/$T.txt" | head -3 | tr '\n' ' ' | cut -c1-200; })" | tee -a "$O/result"; [ $r = 0 ] || [ $r = 77 ]; exit
fi
[ "$1" = list ] && { echo $ALL; exit; }
: > "$O/result"; printf '%s\n' ${@:-$ALL} | xargs -P "${LANES:-2}" -I{} "$0" --one {}
echo "$(grep -c '^ok' "$O/result") ok, $(grep -c '^FAIL' "$O/result") failed"; ! grep -q '^FAIL' "$O/result"
