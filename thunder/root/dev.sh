#!/bin/bash
# A ThunderOS disk with a compiler on it: that's what builds ThunderOS. Needs a root.img to start from. Out: build/thunder/dev.img
set -e
cd "$(dirname "$0")/../.."; O=build/thunder; L="python3 thunder/tools/live.py --tag mkdev"
thunder/tools/grow.sh $O/dev.new 9
$L up --rw -n 8 -m 4G -r $O/dev.new -c "single shell=ttyS0"
$L sh 'printf "export DEBIAN_FRONTEND=noninteractive\napt-get update && apt-get install -y --no-install-recommends gcc libc6-dev pkgconf libgtk-3-dev libgtk-layer-shell-dev libwayland-dev libwayland-bin libpoppler-glib-dev libcrypt-dev libvulkan-dev librsvg2-bin && touch /root/ready\napt-get clean; sync; echo over > /root/over\n" > /root/get; (nohup bash /root/get > /root/get.log 2>&1 &)' 10
for i in $(seq 90); do sleep 4; $L sh 'cat /root/over 2>/dev/null' 10 | grep -q over && break; done
$L sh 'tail -2 /root/get.log; ls /root/ready' 10 | tee $O/dev.log; $L sh 'poweroff' 3 > /dev/null; sleep 3; $L down
grep -q "^/root/ready" $O/dev.log; mv $O/dev.new $O/dev.img; ls -ls $O/dev.img
