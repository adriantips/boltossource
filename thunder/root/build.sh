#!/bin/bash
# The desktop and its programs, built by ThunderOS: it boots with the new root image as a second disk, compiles, and puts everything in its place.
# Needs root/dev.sh to have run once. TH_OUT is where it works, TH_K whose kernel goes in, TH_CPUS how many cores it may use. In and out: build/thunder/root.img, which is only replaced when all of it worked.
set -e
cd "$(dirname "$0")/../.."; O=${TH_OUT:-build/thunder}; K=${TH_K:-$O/k}; DEV=${TH_DEV:-build/thunder/dev.img}; L="python3 thunder/tools/live.py --tag mkroot"; [ -f $DEV ] || { echo "run thunder/root/dev.sh first"; exit 1; }
rm -rf $O/ship; mkdir -p $O/ship/k $O/ship/ids; for i in pci usb; do gzip -9nc $i.ids > $O/ship/ids/$i.ids.gz; done; cp $K/{stage1.bin,stage2.bin,kernel.bin,BOOTX64.EFI,nv/nvidia.mod} $O/ship/k/; date +%Y%m%d%H%M > $O/ship/DATE
COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata --exclude __pycache__ --exclude .DS_Store -cf $O/src.tar -C thunder user shell kernel/letters.h -C root files extras lang comp.sh upd.sh debs.sh base.sh mktheme.py lang.py more.txt later.txt langs.txt VERSION $([ ! -f thunder/root/after.sh ] || echo after.sh) -C ../../$O/ship k ids DATE; truncate -s %1M $O/src.tar 2>/dev/null || dd if=/dev/zero bs=1m count=1 >> $O/src.tar 2>/dev/null
cp -c $O/root.img $O/root.new; rm -f $O/update.new; truncate -s 200M $O/update.new
$L up -n ${TH_CPUS:-8} -m 4G -r $DEV -c "single shell=ttyS0 root=/dev/vdd" -q "-drive format=raw,file=$O/root.new,if=virtio -drive format=raw,file=$O/src.tar,if=virtio,readonly=on -drive format=raw,file=$O/update.new,if=virtio"
$L sh 'mkdir -p /root/b; tar xf /dev/vdb -C /root/b --no-same-owner 2>/dev/null; bash /root/b/upd.sh /dev/vda /dev/vdc 2>&1 | tail -15' 1800 | tee $O/root.log; $L down; rm -f $O/src.tar
grep -q "^root image ready" $O/root.log || { rm -f $O/root.new $O/update.new; echo "root.img is what it was"; exit 1; }
python3 thunder/root/blank.py $O/root.new; mv $O/root.new $O/root.img; rm -rf $O/update; mkdir $O/update; tar -xf $O/update.new -C $O/update; rm $O/update.new; ls -ls $O/root.img $O/update/update.tar.xz
