#!/bin/bash
# Runs on ThunderOS, as root: debs.sh ROOT. Debian packages that joined since the base was made, and the languages we speak.
set -e
R=$1; cd "$(dirname "$0")"; have() { grep -A2 "^Package: $1\$" $R/var/lib/dpkg/status | grep -q "^Status: install ok installed"; }
inside() { chroot $R /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LC_ALL=C.UTF-8 DEBIAN_FRONTEND=noninteractive "$@"; }
want=""; for p in $(grep -v '^#' more.txt); do have $p || want="$want $p"; done; L=$(cut -d' ' -f1 langs.txt | grep -v en)
# Debian leaves out every translation but English here. Ours stay, in the programs people see
C=$R/etc/dpkg/dpkg.cfg.d/thunderos; { echo 'path-exclude=/usr/share/doc/*'; echo 'path-exclude=/usr/share/man/*'; echo 'path-exclude=/usr/share/locale/*'; echo 'path-include=/usr/share/locale/en*'; for l in $L; do for n in ${l%_*} $l; do echo "path-include=/usr/share/locale/$n"; echo "path-include=/usr/share/locale/$n/LC_MESSAGES/*"; done; done
    for n in iso_* xkeyboard-config apt* dpkg* bash coreutils diffutils findutils grep sed tar wget nano gnupg2 util-linux psmisc sudo shadow e2fsprogs gettext* libc libgpg-error popt procps-ng Linux-PAM pulseaudio p11-kit cups* elfutils gstreamer* flatpak gtk30-properties libexif* mit-krb5 newt sysstat; do echo "path-exclude=/usr/share/locale/*/LC_MESSAGES/$n.mo"; done
    # gvfs would ask udisks about every disk. It isn't here, and the list of mounts says enough
    for f in share/gvfs/remote-volume-monitors/udisks2.monitor libexec/gvfs-udisks2-volume-monitor share/dbus-1/services/org.gtk.vfs.UDisks2VolumeMonitor.service; do echo "path-exclude=/usr/$f"; rm -f $R/usr/$f; done
    # Every dictionary twice, once more for Debian's Chromium
    echo 'path-exclude=/usr/share/hunspell-bdic/*'; rm -rf $R/usr/share/hunspell-bdic
    # One Korean font is plenty
    echo 'path-exclude=/usr/share/fonts/truetype/nanum/*'; echo 'path-include=/usr/share/fonts/truetype/nanum/NanumGothic.ttf'; } > $C.new
old=$(grep -ls 'path-exclude=/usr/share/locale' $R/etc/dpkg/dpkg.cfg.d/* | grep -v thunderos || true); [ -z "$old" ] || rm -f $old
fresh=""; [ -f $C ] && cmp -s $C $C.new || fresh=yes; mv $C.new $C
for l in $L; do n=$(echo ${l%_*} | sed 's/^zh$/zh-cn/; s/^pt$/pt-br/'); p=firefox-esr-l10n-$n; [ $n = es ] && p=firefox-esr-l10n-es-es; have $p || want="$want $p"; done
if [ -n "$want$fresh" ] || ! grep -A8 '^Package: thunderos-base$' $R/var/lib/dpkg/status | grep -q '^Version: 1.1$'; then
    mount -t proc proc $R/proc 2>/dev/null || true; mount --bind /dev $R/dev 2>/dev/null || true; mkdir -p $R/run; cp /run/resolv.conf $R/run/ 2>/dev/null || cp /etc/resolv.conf $R/run/
    bash base.sh $R/tmp/base.deb; inside dpkg -i /tmp/base.deb; inside apt-get update -o APT::Update::Error-Mode=any
    [ -z "$want" ] || inside apt-get install -y --no-install-recommends $want
    # the ones that were here before get another go, for their translations
    [ -z "$fresh" ] || { r=$(for p in libglib2.0-0t64 libglib2.0-data libgtk-3-common libgtk-3-0t64 thunar-data thunar mousepad libmousepad0 ristretto libxfce4ui-common libxfce4util-common libexo-common exo-utils xdg-user-dirs libgtksourceview-4-common gvfs-common tumbler-common xarchiver; do have $p && echo $p; done); inside apt-get install -y --reinstall --no-install-recommends $r; }
    inside dpkg-query -W -f '${Package}\n' | sort > $R/usr/share/thunder/base-packages; inside apt-mark manual $(cat $R/usr/share/thunder/base-packages) > /dev/null
    umount $R/dev $R/proc 2>/dev/null || true
fi
# These were here once and nothing needs them any more
for p in swaylock swaybg; do ! have $p || { inside dpkg --purge $p; sed -i "/^$p\$/d" $R/usr/share/thunder/base-packages; }; done
# One archive with every locale we offer. The rest can still be made with localedef
k=$(cksum < langs.txt | cut -d' ' -f1); [ "$(cat $R/usr/lib/locale/.thunder 2>/dev/null)" = "$k" ] || { rm -f $R/usr/lib/locale/locale-archive; while read -r l _; do inside localedef -i $l -f UTF-8 $l.UTF-8 || [ $? = 1 ]; done < langs.txt; echo $k > $R/usr/lib/locale/.thunder; }
echo done
