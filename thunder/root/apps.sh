#!/bin/bash
# Runs in the build VM: compile the shell's programs for amd64. Out: /tmp/th/bin
set -e
cd /tmp/th/shell; mkdir -p ../bin; S=$HOME/w/sdk
export PKG_CONFIG_SYSROOT_DIR=$S PKG_CONFIG_LIBDIR=$S/usr/lib/x86_64-linux-gnu/pkgconfig:$S/usr/share/pkgconfig
P=proto/wlr-foreign-toplevel-management-unstable-v1.xml; wayland-scanner client-header $P toplevel.h; wayland-scanner private-code $P toplevel.c
F="--sysroot=$S -O2 -Wall -Wextra -Wno-deprecated-declarations -Wno-misleading-indentation $(pkg-config --cflags gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0 wayland-client) -Wl,-rpath-link,$S/usr/lib/x86_64-linux-gnu"
L="$(pkg-config --libs gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0 wayland-client) -lm"
x86_64-linux-gnu-gcc $F -c th.c -o th.o; x86_64-linux-gnu-gcc $F -c toplevel.c -o toplevel.o
for a in shell settings installer greeter games store calc calendar clock notes todo weather music paint recorder money monitor; do [ -f $a.c ] || continue; x86_64-linux-gnu-gcc $F -s -o ../bin/thunder-$a $a.c th.o toplevel.o $L & done; for j in $(jobs -p); do wait $j; done
x86_64-linux-gnu-gcc $F -I$S/usr/include/poppler/glib -I$S/usr/include/poppler -s -o ../bin/thunder-pdf pdf.c th.o toplevel.o $L -lpoppler-glib -Wl,--unresolved-symbols=ignore-in-shared-libs
x86_64-linux-gnu-gcc $F -s -o ../bin/thunder-secrets secrets.c $(pkg-config --libs gio-2.0)
ls -l ../bin
