#!/bin/bash
# Runs on ThunderOS: compile everything of ours that runs on top of the kernel. comp.sh SRC OUT, with user/ and shell/ in SRC
set -e
cd "$1/shell"; O=$2; mkdir -p "$O"; W="-O2 -Wall -Wextra -Wno-deprecated-declarations -Wno-misleading-indentation"
for p in wlr-foreign-toplevel-management-unstable-v1:toplevel ext-idle-notify-v1:idle; do wayland-scanner client-header proto/${p%:*}.xml ${p#*:}.h; wayland-scanner private-code proto/${p%:*}.xml ${p#*:}.c; done
F="$W -I. $(pkg-config --cflags gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0 wayland-client)"; L="$(pkg-config --libs gtk+-3.0 gtk-layer-shell-0 gio-unix-2.0 wayland-client) -lm"; T=libth.a
for x in th.c toplevel.c idle.c common/*.c; do gcc $F -c $x -o $(basename $x .c).o || touch bad & done; wait; [ ! -f bad ] || exit 1; rm -f $T; ar rcs $T *.o
# A program is NAME.c, or a folder of them
one() { local s=$1.c; [ ! -d $1 ] || s="$1/*.c"; case $1 in
    pdf) gcc $F $(pkg-config --cflags poppler-glib) -s -o "$O/thunder-pdf" pdf.c $T $L -lpoppler-glib ;;
    secrets) gcc $F -s -o "$O/thunder-secrets" secrets.c $(pkg-config --libs gio-2.0) -lcrypt ;;
    sharing) gcc $F -s -o "$O/thunder-sharing" sharing.c $(pkg-config --libs gio-2.0) ;;
    lock) gcc $W $(pkg-config --cflags pangocairo gdk-pixbuf-2.0 wayland-client xkbcommon) -s -o "$O/thunder-lock" lock.c $(pkg-config --libs pangocairo gdk-pixbuf-2.0 wayland-client xkbcommon) -lm ;;
    init) gcc -O2 -s -Wall -o "$O/thunder-init" ../user/thunder-init.c -lcrypt ;;
    check) gcc -O2 -s -Wall -Wextra -o "$O/thunder-check" ../user/check.c -lm -lpthread ;;
    rescue) gcc -O2 -s -Wall -Wextra -o "$O/thunder-rescue" ../user/rescue.c ;;
    veil) gcc -O2 -s -Wall -o "$O/thunder-veil" ../user/thunder-veil.c ;;
    present) mkdir -p "$O/present"; gcc $W -shared -fPIC -fvisibility=hidden -Wl,-z,defs -s -o "$O/present/libthunder-present.so" present/*.c $(pkg-config --libs wayland-client) -lxcb -lxcb-shm && gcc $W -s -o "$O/present/spin" ../user/spin.c ;;
    xrandr) gcc -O2 -s -Wall -Wextra -Wno-misleading-indentation -o "$O/xrandr" ../user/xrandr.c -lXrandr -lX11 -lm ;;
    *) gcc $F -s -o "$O/thunder-$1" $s $T $L ;; esac || echo "thunder-$1" >> "$O/failed"; }
rm -f "$O/failed"; A=${ONLY:-shell settings welcome greeter offer store calc calendar clock monitor pdf secrets sharing lock init veil check rescue xrandr present $(ls ../extras 2>/dev/null)}
for x in $A; do one $x & while [ "$(jobs -rp | wc -l)" -ge "$(nproc)" ]; do wait -n; done; done; wait
[ ! -f "$O/failed" ] || { echo "didn't compile: $(tr '\n' ' ' < "$O/failed")"; exit 1; }
echo compiled
