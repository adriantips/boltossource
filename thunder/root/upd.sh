#!/bin/bash
# Runs on ThunderOS, as root: upd.sh DISK [DISK FOR THE UPDATE]. Everything of ours, onto the root image on that disk.
set -e
cd "$(dirname "$0")"; B=$PWD; R=/mnt/new; mkdir -p $R; e2fsck -fp "$1" > /dev/null || [ $? -lt 4 ]; mount "$1" $R; trap 'cd /; umount $R/dev $R/proc $R 2>/dev/null' EXIT
bash comp.sh $B $B/bin > comp.log 2>&1 || { grep -E "error|didn" comp.log | head; exit 1; }
V=$(cat VERSION); D=$(cat DATE)
python3 mktheme.py $B/files; (cd files/usr/share/backgrounds/thunder; for f in *.svg; do rsvg-convert $f -o ${f%.svg}.png & done; wait; rm *.svg); rsvg-convert -f pdf files/usr/share/thunder/testpage.svg -o files/usr/share/thunder/testpage.pdf; rm files/usr/share/thunder/testpage.svg
mkdir -p files/usr/bin files/usr/sbin files/usr/lib/thunder/boot files/usr/share/misc; mv bin/thunder-init bin/thunder-veil files/usr/sbin/; mv bin/thunder-check files/usr/lib/thunder/check; mv bin/thunder-rescue files/usr/lib/thunder/rescue; for i in $(ls extras); do mkdir -p extras/$i/usr/bin; mv bin/thunder-$i extras/$i/usr/bin/; done; mv bin/thunder-* files/usr/bin/; mkdir -p files/usr/games; mv bin/xrandr files/usr/games/
cp k/* files/usr/lib/thunder/boot/; mv files/usr/lib/thunder/boot/nvidia.mod files/usr/lib/thunder/; mv bin/present files/usr/lib/thunder/; cp shell/present/layer.json files/usr/lib/thunder/present/; cp ids/* files/usr/share/misc/; [ ! -d lang ] || python3 lang.py build lang files extras
# Our other programs wait in one small file until somebody ticks them
python3 - <<'P'
import lzma, os, tarfile
def own(m): m.uid = m.gid = 0; m.uname = m.gname = 'root'; m.mtime = 0; m.mode = 0o755 if m.isdir() or m.mode & 0o111 else 0o644; return m
with lzma.open('files/usr/share/thunder/extras.tar.xz', 'wb', preset=9) as x, tarfile.open(fileobj=x, mode='w') as t:
    for i in sorted(os.listdir('extras')): t.add('extras/' + i, i, filter=own)
P
printf 'PRETTY_NAME="ThunderOS %s"\nNAME="ThunderOS"\nID=thunderos\nID_LIKE=debian\nVERSION_ID="%s"\nBUILD_ID=%s\nVERSION_CODENAME=trixie\nDEBIAN_CODENAME=trixie\nHOME_URL="https://boltos.dev/thunder"\n' $V $V $D > files/usr/lib/os-release; mkdir -p files/etc; printf 'ThunderOS %s \\l\n\n' $V > files/etc/issue
chmod 755 files/usr/bin/thunder-* files/usr/sbin/*; [ ! -d files/etc/claude-code ] || { chmod 755 files/etc/claude-code; chmod 644 files/etc/claude-code/*; }; chmod 440 files/etc/sudoers.d/*; chown -hR root:root files; chmod 4755 files/usr/sbin/thunder-init; for n in init poweroff reboot halt shutdown; do ln -sfn thunder-init files/usr/sbin/$n; done
(cd files; find etc -type f -exec sha256sum {} + > usr/share/thunder/etc.sums; : > usr/share/thunder/ours; find . ! -type d | sort > ../ours; cp ../ours usr/share/thunder/ours)
# What we put there last time and don't have any more goes
O=$R/usr/share/thunder/ours; [ ! -f $O ] || comm -23 $O ours | while read -r f; do case $f in ./usr/*) rm -f "$R/$f";; esac; done
rm -rf $R/usr/lib/thunder/games $R/opt/wine-stable; find $R/usr/bin -xtype l -lname '/opt/wine-stable/*' -delete
for f in libunwind libunwind-coredump libunwind-ptrace libunwind-x86_64 libxkbregistry; do grep -qs "/$f.so" $R/var/lib/dpkg/info/*.list || rm -f $R/usr/lib/x86_64-linux-gnu/$f.so.*; done
cp -a files/. $R/; rmdir $R/etc/skel/Games $R/home/user/Games 2>/dev/null || true; sed -i '/^::1/d' $R/etc/hosts; grep -q thunder/bashrc $R/etc/bash.bashrc || echo '. /usr/share/thunder/bashrc' >> $R/etc/bash.bashrc
bash debs.sh $R > debs.log 2>&1 || { tail -12 debs.log; exit 1; }
chroot $R gtk-update-icon-cache -q -f /usr/share/icons/hicolor 2>/dev/null || true; chroot $R fc-cache -s -f; for d in /usr/share /usr/local/share; do chroot $R update-desktop-database -q $d/applications 2>/dev/null || true; done
chroot $R su user -s /bin/sh -c 'LANG=en_US.UTF-8 LANGUAGE=en_US /usr/lib/thunder/folders'
# Everything the desktop starts by name had better be there. These come later, or only when somebody wants them
for c in $(find shell user -name '*.c' | xargs cat | grep -oE '"/(usr|s?bin|etc)/[A-Za-z0-9_./-]+' | tr -d '"' | sort -u | grep -vxE "$(grep -v '^#' later.txt | paste -sd'|')"); do [ -e "$R$c" ] || [ -L "$R$c" ] || { echo "not in the image: $c"; exit 1; }; done
rm -rf $R/var/cache/apt/archives/*.deb $R/var/cache/apt/*.bin $R/var/lib/apt/lists/* $R/tmp/* $R/root/.bash_history $R/run/*
# The same files once more, for the ones who already have ThunderOS: root/release.sh signs that
if [ -b "$2" ]; then mkdir -p up; mv files up/; cp $R/usr/share/thunder/base-packages up/debs; [ ! -f after.sh ] || cp after.sh up/; tar -C up -cf - . | xz -7 -T4 > update.tar.xz; echo "$V $D $(du -sb up | cut -f1)" > info; tar -cf "$2" info update.tar.xz; fi
sync; umount $R; trap - EXIT; e2fsck -fn "$1" > fsck.log 2>&1 || { tail -3 fsck.log; exit 1; }
echo "root image ready"
