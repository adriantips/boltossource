#!/bin/bash
# Lives on the stick as "update". Brings the ThunderOS on this PC up to date, everything of yours stays:
#   sudo bash /media/THUNDEROS/update
say() { printf '\n  %s\n' "$@"; echo; }
[ "$(id -u)" = 0 ] || exec sudo bash "$0"
D=$(cd "$(dirname "$0")" && pwd)/update-files; S=/etc/thunder/server
[ ! -e /etc/thunder/live ] || { say "You're in the ThunderOS on the stick right now." "Start the installed one, then run this again."; exit 1; }
[ ! -e /etc/thunder/usb ] || { say "This is the USB edition. It gets updated by writing the newer image to its stick."; exit 1; }
[ -s "$D/update.json" ] || { say "The folder update-files is missing next to this script."; exit 1; }
getent hosts deb.debian.org > /dev/null || { say "Connect to the internet first. A few small packages come from Debian."; exit 1; }
# For a moment the update server is this folder. The signature gets checked all the same
was=$(cat $S 2> /dev/null); back() { if [ -n "$was" ]; then echo "$was" > $S; else rm -f $S; fi; }; trap back EXIT; trap 'exit 1' INT TERM
echo "file://$D" > $S; echo
/usr/lib/thunder/update get | while read -r p m; do [ "$p" = fail ] && say "That didn't work: $m" "Nothing has changed." || printf '\r\033[K  %3s%%  %s' "$p" "$m"; done
[ "${PIPESTATUS[0]}" = 0 ] || exit 1
echo; [ "$(cut -d' ' -f1 /var/lib/thunder/update 2> /dev/null)" = ready ] && say "Now restart. The first start takes a little longer, and then it's the new version." || true
