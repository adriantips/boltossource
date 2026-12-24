#!/bin/bash
# fsck.sh IMG: check an ext2 image, in the build VM (macOS has no e2fsck). Never changes it.
cd "$(dirname "$0")/../.."; E=$(ls build/.tools/env/bin/e2fsck build/.tools/env/sbin/e2fsck /opt/homebrew/opt/e2fsprogs/sbin/e2fsck 2>/dev/null | head -1)
[ -n "$E" ] && { "$E" -fn "$1"; exit; }
echo "no e2fsck here"; exit 1
