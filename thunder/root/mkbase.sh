#!/bin/bash
# Runs in the build VM: the Debian half of the root. Slow, so it's kept in ~/w/base and reused.
set -e
export PATH=$PATH:/usr/sbin:/sbin; mkdir -p ~/w; cd ~/w
P=$(grep -v '^#' /tmp/packages.txt | tr -s ' \n' ',,' | sed 's/^,//;s/,$//')
sudo rm -rf base.new
sudo mmdebstrap --arch=amd64 --variant=minbase --components=main,contrib,non-free,non-free-firmware --aptopt='APT::Install-Recommends "false"' \
   --dpkgopt='path-exclude=/usr/share/doc/*' --dpkgopt='path-exclude=/usr/share/locale/*' --dpkgopt='path-include=/usr/share/locale/en*' --dpkgopt='path-exclude=/usr/share/man/*' \
   --include="$P" trixie base.new http://deb.debian.org/debian
sudo rm -rf base; sudo mv base.new base; sudo du -sh base
