#!/bin/bash
# Only for starting over from a bare Debian base, in the old build VM. Day to day it's root/build.sh, on ThunderOS.
# Runs in the build VM: Debian base + our files -> the disk called rootout. ~/w/base is never written to.
set -e
export PATH=$PATH:/usr/sbin:/sbin; cd ~/w; OUT=/dev/disk/by-id/virtio-rootout
sudo umount mnt/proc mnt 2>/dev/null || true
sudo rm -rf up wk mnt; mkdir -p up wk mnt; LOW=base; for l in $(ls -d layer-* 2>/dev/null | sort -r); do LOW=$l:$LOW; done
sudo mount -t overlay overlay -o lowerdir=$LOW,upperdir=up,workdir=wk mnt; R=mnt
bash /tmp/th/apps.sh > /tmp/th/apps.log 2>&1 || { cat /tmp/th/apps.log; exit 1; }
python3 /tmp/th/mktheme.py /tmp/th/files; (cd /tmp/th/files/usr/share/backgrounds/thunder; for f in *.svg; do rsvg-convert $f -o ${f%.svg}.png & done; wait; rm *.svg)
for n in shell settings games store installer greeter secrets calc calendar clock notes todo weather music paint pdf recorder money monitor; do [ -x /tmp/th/bin/thunder-$n ] || { echo "thunder-$n didn't compile"; exit 1; }; done
sudo cp -a /tmp/th/files/. $R/; sudo install -m 755 /tmp/th/bin/* $R/usr/bin/; (cd /tmp/th/files; find . -mindepth 1 -print0) | (cd $R; sudo xargs -0 chown -h root:root)
CC="x86_64-linux-gnu-gcc --sysroot=$HOME/w/sdk"; export PKG_CONFIG_SYSROOT_DIR=$HOME/w/sdk PKG_CONFIG_LIBDIR=$HOME/w/sdk/usr/lib/x86_64-linux-gnu/pkgconfig:$HOME/w/sdk/usr/share/pkgconfig
$CC -O2 -s -Wall -o /tmp/th/thunder-init /tmp/th/user/thunder-init.c -lcrypt 2>/tmp/th/cc.log || { cat /tmp/th/cc.log; exit 1; }
sudo install -m 4755 -o root -g root /tmp/th/thunder-init $R/usr/sbin/thunder-init
sudo mkdir -p $R/usr/lib/thunder/boot; sudo install -m 644 /tmp/th/k/* $R/usr/lib/thunder/boot/; sudo chmod 440 $R/etc/sudoers.d/thunder
# systemd's place, held by an empty package, so nothing from the store ever drags the real one in on top of our init.
mkdir -p debs
[ "$(ls debs/systemd-standalone-*.deb 2>/dev/null | wc -l)" = 2 ] || (cd debs; apt-get download systemd-standalone-sysusers:amd64 systemd-standalone-tmpfiles:amd64)
bash /tmp/th/base.sh /tmp/th/thunderos-base.deb; sudo cp /tmp/th/thunderos-base.deb debs/systemd-standalone-*.deb $R/tmp/
sudo tee $R/tmp/setup > /dev/null <<'X'
set -e
echo thunder > /etc/hostname; printf '127.0.0.1\tlocalhost thunder\n' > /etc/hosts; ln -sfn /run/resolv.conf /etc/resolv.conf; : > /etc/machine-id; : > /etc/fstab
printf 'PRETTY_NAME="ThunderOS 1.0"\nNAME="ThunderOS"\nID=thunderos\nID_LIKE=debian\nVERSION_ID="1.0"\nVERSION_CODENAME=trixie\nDEBIAN_CODENAME=trixie\n' > /usr/lib/os-release
printf 'ThunderOS 1.0 \\l\n\n' > /etc/issue
sed -i '/pam_systemd/d' /etc/pam.d/common-session
for g in video audio input render sudo netdev plugdev; do getent group $g > /dev/null || groupadd -r $g; done
for n in Desktop Documents Downloads Music Pictures Videos; do mkdir -p /etc/skel/$n; done
id user > /dev/null 2>&1 || useradd -m -u 1000 -s /bin/bash -G video,audio,input,render,sudo,plugdev user
id greeter > /dev/null 2>&1 || useradd -r -d /var/lib/greeter -m -s /usr/sbin/nologin -G video,input,render greeter
passwd -d user > /dev/null; echo user > /etc/thunder/autologin; printf 'user ALL=(ALL) NOPASSWD: ALL\n' > /etc/sudoers.d/live; chmod 440 /etc/sudoers.d/live
[ -d /usr/share/glib-2.0/schemas ] && glib-compile-schemas /usr/share/glib-2.0/schemas
# Nothing here runs systemd or loads modules, and there are no manual pages for man to read. dbus-x11 does dbus-user-session's job.
export DEBIAN_FRONTEND=noninteractive; dpkg --force-remove-protected --purge dbus-user-session libpam-systemd systemd-sysv systemd libsystemd-shared alsa-utils kmod man-db groff-base mesa-utils mesa-utils-bin > /tmp/purge.log 2>&1 || { cat /tmp/purge.log; exit 1; }
dpkg -i /tmp/*.deb > /tmp/purge.log 2>&1 || { cat /tmp/purge.log; exit 1; }; rm -f /tmp/*.deb
rm -rf /tmp/purge.log /etc/systemd /usr/lib/systemd /var/lib/systemd /etc/modprobe.d /etc/modules /etc/modules-load.d
# App icons in every size are 200 MB. GTK scales: 16, 32 and 48 will do.
cd /usr/share/icons; for t in Papirus Papirus-Dark Papirus-Light; do for z in 22x22 24x24 64x64 84x84 96x96 128x128; do rm -rf $t/$z/apps; done; done
for i in 1 2 3; do find Papirus* -xtype l -delete; done; for t in Papirus Papirus-Dark Papirus-Light; do gtk-update-icon-cache -q -f $t || true; done; cd /
fc-cache -f > /dev/null 2>&1 || true
update-desktop-database -q 2> /dev/null || true
gtk-update-icon-cache -q -f /usr/share/icons/hicolor 2>/dev/null || true
for d in foot-server footclient org.freedesktop.Xwayland python3.13 thunar-bulk-rename thunar-settings org.xfce.mousepad-settings htop; do f=/usr/share/applications/$d.desktop; [ -f $f ] && { grep -q NoDisplay $f || sed -i '/^\[Desktop Entry\]/a NoDisplay=true' $f; }; done
sed -i 's/^Name=.*Firefox.*/Name=Firefox/; /^Name\[/d; /^X-GNOME-FullName/d' /usr/share/applications/firefox-esr.desktop
# Updates may not bring systemd or a Linux kernel, our name stays our name, and what's here now is what the desktop stands on.
printf 'Package: systemd systemd-sysv libpam-systemd systemd-resolved systemd-timesyncd udev dbus-user-session sysvinit-core elogind linux-image-* grub-*\nPin: release *\nPin-Priority: -1\n' > /etc/apt/preferences.d/thunderos
dpkg-divert --quiet --local --rename --divert /usr/lib/os-release.debian --add /usr/lib/os-release 2> /dev/null; cp -n /usr/lib/os-release.debian /usr/lib/os-release
printf '#!/bin/sh\n# Nothing gets started just because it was installed\nexit 101\n' > /usr/sbin/policy-rc.d; chmod 755 /usr/sbin/policy-rc.d
dpkg-query -W -f '${Package}\n' | sort > /usr/share/thunder/base-packages; apt-mark manual $(cat /usr/share/thunder/base-packages) > /dev/null
echo firefox-esr mousepad ristretto xarchiver mpv htop nano wget p7zip-full openssh-client > /usr/share/thunder/base-leaves
rm -f /tmp/setup
X
sudo chroot $R /bin/sh /tmp/setup
# After the setup, because purging systemd takes these names with it
for n in init poweroff reboot halt shutdown; do sudo ln -sfn thunder-init $R/usr/sbin/$n; done; sudo rm -f $R/usr/sbin/telinit
# Everything the desktop starts by name had better be there
for c in $(cat /tmp/th/shell/*.c /tmp/th/user/*.c | grep -oE '"/(usr|s?bin|etc)/[A-Za-z0-9_./-]+' | tr -d '"' | sort -u | grep -vxE '/etc/thunder/(live|usb|ssh|opsec|i2p|i2pd\.conf|trackers\.txt|vpn/\.on|vpn/\.lock)|/usr/sbin/(sshd|thunder-veil)|/usr/bin/i2pd'); do sudo chroot $R /bin/sh -c "[ -e $c ]" || { echo "not in the image: $c"; exit 1; }; done
# Vulkan on the CPU is the only kind there is here, so the graphics cards' drivers can stay home
for v in gfxstream intel intel_hasvk nouveau radeon virtio; do sudo rm -f $R/usr/lib/x86_64-linux-gnu/libvulkan_$v.so $R/usr/share/vulkan/icd.d/${v}_icd*.json; done
sudo rm -rf $R/var/cache/apt/archives/*.deb $R/var/cache/apt/*.bin $R/var/lib/apt/lists/*
sudo mke2fs -q -t ext2 -b 4096 -i 16384 -O ^resize_inode,^dir_index -L THUNDER -d $R $OUT
sudo umount mnt; sync; sudo blockdev --flushbufs $OUT
