#!/bin/bash
# Mounting, unmounting, writing and boxing all at once, for a while. It either finishes or it doesn't.
T=${1:-15}; ONLY=${2:-bind write box tmpfs names}; on() { case " $ONLY " in *" $1 "*) return 0;; esac; return 1; }; W=$(mktemp -d /var/tmp/ms.XXXX); cd $W; mkdir a b c d; echo one > a/f; mkdir a/sub; E=$((SECONDS + T)); n() { echo "$1 $2" >> $W/count; }
on bind && (k=0; while [ $SECONDS -lt $E ]; do mount --bind a b && (cd b/sub && umount $W/b 2> /dev/null && echo "BAD: unmounted while busy"); umount b || echo "BAD: b"; k=$((k + 1)); done; n bind $k) &
on write && (k=0; while [ $SECONDS -lt $E ]; do head -c 3000000 /dev/zero > a/big$((k % 7)); [ $((k % 5)) = 0 ] && sync; k=$((k + 1)); done; n write $k) &
on box && (k=0; while [ $SECONDS -lt $E ]; do unshare -m bash -c "mount --rbind / $W/c && cat $W/c$W/a/f" | grep -qx one || echo "BAD: box"; k=$((k + 1)); done; n box $k) &
on tmpfs && (k=0; while [ $SECONDS -lt $E ]; do mount -t tmpfs none d; echo $k > d/x; [ "$(cat d/x)" = $k ] || echo "BAD: tmpfs"; umount d; k=$((k + 1)); done; n tmpfs $k) &
on names && (k=0; while [ $SECONDS -lt $E ]; do touch a/n$k; mv a/n$k a/m$k; [ -e a/n$k ] && echo "BAD: name"; rm a/m$k; k=$((k + 1)); done; n names $k) &
wait; cat count | tr '\n' ' '; cd /; [ "$(grep -c $W /proc/mounts)" = 0 ] || echo "BAD: left mounted"; rm -rf $W; echo done
