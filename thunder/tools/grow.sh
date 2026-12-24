#!/bin/bash
# grow.sh OUT.img [GB]: a roomier copy of the root image, for trying out big apps. ThunderOS grows it itself, macOS can't.
set -e
cd "$(dirname "$0")/../.."; O=$1; cp -c build/thunder/root.img "$O.new"; truncate -s "${2:-12}G" "$O.new"
L="thunder/tools/live.py --tag grow"; $L up -m 1G -n 2 -c "shell=ttyS0 nodesktop root=/dev/vdb" -q "-drive format=raw,file=$O.new,if=virtio"
$L sh 'e2fsck -fy /dev/vda > /dev/null 2>&1; resize2fs /dev/vda 2>&1 | grep now; sync; e2fsck -fn /dev/vda | tail -1' 90; $L down; mv "$O.new" "$O"
