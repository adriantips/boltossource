#!/bin/bash
# Runs inside the build VM: a small Debian root to test the kernel with. Out: /tmp/m.img
set -e
export PATH=$PATH:/usr/sbin:/sbin
mkdir -p ~/w; cd ~/w
sudo rm -rf base-min min.img
sudo mmdebstrap --quiet --arch=amd64 --variant=minbase \
    --include=busybox-static,bash,coreutils,procps,file,python3-minimal,strace,less,nano,ca-certificates,curl,iproute2,e2fsprogs \
    trixie base-min http://deb.debian.org/debian
sudo mke2fs -q -t ext2 -b 4096 -O ^resize_inode,^dir_index -L thunder -d base-min min.img 700M
sudo install -m 644 min.img /tmp/m.img
sudo du -sh base-min
