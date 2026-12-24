#!/bin/bash
# The empty package that holds the place of what ThunderOS does itself, so nothing from Debian drags it in on top. base.sh OUT.deb
set -e
B=$(mktemp -d); mkdir -p $B/DEBIAN; V=257.13-1~deb13u1; P=""; for p in systemd systemd-sysv libpam-systemd init logind default-logind udev; do P="$P$p (= $V), "; done
# Sticks are init's job, there's no FUSE in the kernel, and nobody here asks which files are open
printf 'Package: thunderos-base\nVersion: 1.1\nArchitecture: all\nMaintainer: ThunderOS\nEssential: yes\nPriority: required\nSection: admin\nProvides: %sdbus-user-session (= 1.16.2-2), dbus-session-bus, default-dbus-session-bus, udisks2 (= 2.10.1-12), fuse3 (= 3.17.2-3), lsof (= 4.99.4)\nConflicts: sysvinit-core\nDescription: What ThunderOS has where Debian has systemd\n The init, the logins and the session are ThunderOS programs.\n' "$P" > $B/DEBIAN/control
dpkg-deb --root-owner-group -b $B "$1" > /dev/null; rm -rf $B
