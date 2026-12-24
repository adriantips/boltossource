#!/bin/bash
# Wine for the image, from WineHQ's own packages. Runs in the build VM; out: ~/w/layer-wine
# Its i386 package only gives the 32-bit Windows DLLs: the kernel runs 64-bit Linux code only, and new-style WoW64 needs no more.
set -e
V=11.0.0.0~trixie-1; B=https://dl.winehq.org/wine-builds/debian/pool/main/w/wine; O=$HOME/w/layer-wine; mkdir -p ~/src/wine; cd ~/src/wine
get() { [ -f $1 ] || curl -sfLO $B/$1; echo "$2  $1" | sha256sum -c --quiet; }
get wine-stable-amd64_${V}_amd64.deb 5e12c8ed66d3e070fdfe20cd671e8fee7dbb16c40803d607052350c78b9ab589
get wine-stable-i386_${V}_i386.deb e35945ec82884b1f420bcf6e7e60410d3c826375464f559b76dc47b27fcf8da6
get wine-stable_${V}_amd64.deb b44710c2a6ff960e218a7fac7503860e04db0ef838996ea856336efb505f9898
for p in libunwind8 libxkbregistry0; do ls ${p}_*amd64.deb > /dev/null 2>&1 || apt-get -qq download $p:amd64; done
sudo rm -rf $O; mkdir $O; for f in *.deb; do dpkg -x $f $O; done; W=$O/opt/wine-stable
rm -rf $W/lib/wine/i386-unix $W/lib/wine/*/*.a $W/lib/wine/*/*.def $W/include $W/share/man $O/usr/share/{man,doc-base,lintian,applications,menu}
(cd $W/bin; rm -f function_grep.pl widl winebuild winecpp winedump wineg++ winegcc winemaker wmc wrc)
find $W/lib/wine/*-windows -type f | xargs -P4 -n40 x86_64-linux-gnu-strip --strip-debug 2> /dev/null || true
mkdir -p $O/usr/bin; for f in $W/bin/*; do ln -sf /opt/wine-stable/bin/$(basename $f) $O/usr/bin/; done
sudo chown -R root:root $O; du -sh $O; ls $O/usr/bin | tr '\n' ' '
