#!/bin/bash
# stick.sh: finds the plugged-in stick that has ThunderOS next to something else, and lets you (not just root) write to it until it's pulled out.
# Asks for your password. Doesn't write anything by itself, tools/stick.py does that.
D=$(ioreg -c IOMedia -l -w0 | awk '/\+-o /{ours = /\+-o ThunderOS boot@/} ours && /"BSD Name"/{gsub(/.*= "|"/, ""); print; ours = 0}' | head -1); D=${D%s[0-9]*}
[ -n "$D" ] || { echo "No stick with ThunderOS on it. Is it plugged in?"; exit 1; }
diskutil info "$D" | grep -q "Protocol: *USB" || { echo "$D isn't a USB stick, so I'm not touching it."; exit 1; }
echo "The stick is $D: $(diskutil info "$D" | sed -n 's/.*Media Name: *//p'), $(diskutil info "$D" | sed -n 's/.*Disk Size: *\([0-9.]* GB\).*/\1/p')"
while :; do
    read -r -p "Press Enter, then type your Mac password. It opens up this stick for writing, nothing else. " || exit 1
    sudo -k -p "Password: " chown "$(id -un)" /dev/$D /dev/r$D /dev/${D}s* /dev/r${D}s* && break
done
ls -l /dev/r$D; echo "Thanks. Leave it plugged in, the rest happens by itself."
