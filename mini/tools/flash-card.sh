#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BOOT_ONLY=0
if [ "${1:-}" = --boot-only ]; then BOOT_ONLY=1; shift; fi
DISK="${1:-}"
IMG="${2:-$ROOT/build/mini/sdcard.img}"
[ "$BOOT_ONLY" = 1 ] && IMG="${2:-$ROOT/build/mini/boltboot.bin}"

if [ -z "$DISK" ]; then
    echo "usage: bash mini/tools/flash-card.sh [--boot-only] diskN [image]"
    echo; diskutil list external; exit 1
fi
DISK="${DISK#/dev/}"
[ -f "$IMG" ] || { echo "ERROR: $IMG not found -- run: bash build-mini.sh"; exit 1; }

LIST="$(diskutil list external)"
HEAD="$(echo "$LIST" | grep -E "^/dev/$DISK \\(external, physical\\):" || true)"
[ -n "$HEAD" ] || { echo "ERROR: $DISK is not an external physical disk:"; echo "$LIST"; exit 1; }
case "$DISK" in disk0|disk1|disk2|disk3) echo "ERROR: $DISK is a system disk. Refusing."; exit 1;; esac

if [ "$BOOT_ONLY" = 1 ]; then
    if [ "$(head -c 12 "$IMG" | tail -c 8)" = "eGON.BT0" ]; then SKIP=0
    elif [ "$(dd if="$IMG" bs=512 skip=16 count=1 2>/dev/null | head -c 12 | tail -c 8)" = "eGON.BT0" ]; then SKIP=16
    else echo "ERROR: $IMG has no eGON boot header"; exit 1; fi
    if [ "$SKIP" = 16 ]; then   # a whole card image: just the part before its first partition
        SECS=$(( $(od -An -tu4 -j454 -N4 "$IMG" | tr -d ' ') - 16 ))
    else SECS=$(( ($(wc -c < "$IMG") + 511) / 512 )); fi
    # the card's own files start here, and the 4 Pro's U-Boot is bigger than the Zero3's
    ROOM=$(diskutil info "/dev/${DISK}s1" 2>/dev/null | awk '/Partition Offset/ {print int($3 / 512) - 16; exit}')
    [ -n "$ROOM" ] || { echo "ERROR: /dev/$DISK has no first partition, so its layout is unknown. Flash the whole image."; exit 1; }
    [ "$SECS" -gt 0 ] && [ "$SECS" -le "$ROOM" ] \
        || { echo "ERROR: the boot area needs $SECS sectors and /dev/$DISK has room for $ROOM. Flash the whole image."; exit 1; }
    echo "About to write the boot area (8 KiB in, $SECS sectors) of /dev/$DISK; its files stay:"
    echo "$LIST" | sed -n "/^\/dev\/$DISK /,/^$/p" | sed "s/^/    /"
    echo "    from: $IMG"
    if [ "${BOLTOS_YES:-}" != "1" ]; then
        read -r -p "Type yes to continue: " ok
        [ "$ok" = "yes" ] || { echo "Stopped; nothing was written."; exit 1; }
    fi
    diskutil unmountDisk "/dev/$DISK" >/dev/null
    echo "Writing (your Mac password is for sudo, to write the raw disk)..."
    TMP="$(mktemp)"
    dd if="$IMG" of="$TMP" bs=512 skip="$SKIP" count="$SECS" conv=sync 2>/dev/null
    sudo dd if="$TMP" of="/dev/r$DISK" bs=512 seek=16 conv=notrunc
    rm -f "$TMP"
    sync
    diskutil eject "/dev/$DISK" >/dev/null && echo "Done. The card is ejected: put it in the Pi."
    exit 0
fi

echo "About to ERASE /dev/$DISK and write BoltOS Mini to it:"
echo "$LIST" | sed -n "/^\/dev\/$DISK /,/^$/p" | sed "s/^/    /"
echo "    image: $IMG ($(( $(wc -c < "$IMG") >> 20 )) MiB)"
if [ "${BOLTOS_YES:-}" != "1" ]; then
    read -r -p "Type yes to continue: " ok
    [ "$ok" = "yes" ] || { echo "Stopped; nothing was written."; exit 1; }
fi

diskutil unmountDisk "/dev/$DISK" >/dev/null
echo "Writing (your Mac password is for sudo, to write the raw disk)..."
sudo dd if="$IMG" of="/dev/r$DISK" bs=4m
sync
diskutil eject "/dev/$DISK" >/dev/null && echo "Done. The card is ejected: put it in the Pi."
