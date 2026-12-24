# Runs once, right after an update moved in and before there's a desktop.
# Up to 1.1's first build, updates left the loader alone. The new one knows more about screens
[ -d /sys/firmware/efi ] || [ -e /sys/kernel/thunder/bootlist ] || exit 0
/usr/lib/thunder/update loader
