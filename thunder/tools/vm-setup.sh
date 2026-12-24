#!/bin/bash
# Runs inside the build VM once: DNS that works behind QEMU, then the tools.
set -e
sudo mkdir -p /etc/systemd/resolved.conf.d
printf '[Resolve]\nDNS=1.1.1.1 9.9.9.9\nDomains=~.\n' | sudo tee /etc/systemd/resolved.conf.d/thunder.conf >/dev/null
sudo systemctl restart systemd-resolved
for _ in $(seq 10); do getent hosts deb.debian.org >/dev/null && break; sleep 1; done
getent hosts deb.debian.org >/dev/null || { echo "still no DNS"; exit 1; }
sudo dpkg --add-architecture amd64
sudo apt-get update -qq
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
    crossbuild-essential-amd64 mmdebstrap arch-test qemu-user-static binfmt-support e2fsprogs dosfstools mtools \
    xorriso lz4 zstd git meson ninja-build pkg-config python3 file rsync curl squashfs-tools >/tmp/apt.log 2>&1 || { tail -5 /tmp/apt.log; exit 1; }
for t in x86_64-linux-gnu-gcc mmdebstrap xorriso lz4 mcopy meson rsync; do command -v $t >/dev/null || { echo "missing $t"; exit 1; }; done
echo tools ready
