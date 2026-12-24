#!/bin/bash
# The Debian VM that builds ThunderOS's userland (arm64 host, amd64 packages).
#   vm.sh start | stop | ssh CMD... | put SRC DST | get SRC DST
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
D="$ROOT/build/thunder/vm"; W="$ROOT/build/webengine"
Q="$ROOT/build/.tools/qemu/bin"; S="$ROOT/build/.tools/qemu/share/qemu"
PORT=2242
mkdir -p "$D"
O=(-i "$D/key" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5)
up() { [ -f "$D/pid" ] && kill -0 "$(cat "$D/pid")" 2>/dev/null; }
go() { ssh "${O[@]}" -p $PORT bolt@127.0.0.1 "$@"; }
start() {
    up && return 0
    if [ ! -f "$D/disk.qcow2" ]; then
        [ -f "$D/key" ] || ssh-keygen -q -t ed25519 -N "" -C thunder -f "$D/key"
        "$Q/qemu-img" create -q -f qcow2 -b "$W/debian-13-arm64.qcow2" -F qcow2 "$D/disk.qcow2" 100G
        cp "$S/edk2-arm-vars.fd" "$D/vars.fd"
        mkdir -p "$D/seed"
        printf 'instance-id: thunder-1\nlocal-hostname: thunder\n' > "$D/seed/meta-data"
        printf '#cloud-config\nusers:\n  - name: bolt\n    shell: /bin/bash\n    sudo: ALL=(ALL) NOPASSWD:ALL\n    ssh_authorized_keys:\n      - %s\ngrowpart: { mode: auto, devices: ["/"] }\n' "$(cat "$D/key.pub")" > "$D/seed/user-data"
        hdiutil makehybrid -quiet -iso -joliet -default-volume-name cidata -o "$D/seed.iso" "$D/seed"
    fi
    [ -f "$D/out.img" ] || truncate -s 4G "$D/out.img"      # the root image is made right here, on the VM's third disk
    "$Q/qemu-system-aarch64" -M virt -accel hvf -cpu host -smp 6 -m 5G \
        -drive if=pflash,format=raw,readonly=on,file="$S/edk2-aarch64-code.fd" \
        -drive if=pflash,format=raw,file="$D/vars.fd" \
        -drive if=virtio,file="$D/disk.qcow2",format=qcow2,discard=unmap \
        -drive if=virtio,file="$D/seed.iso",format=raw,readonly=on \
        -drive if=none,id=out,file="$D/out.img",format=raw,discard=unmap,detect-zeroes=unmap -device virtio-blk-pci,drive=out,serial=rootout \
        -netdev user,id=n0,hostfwd=tcp:127.0.0.1:$PORT-:22 -device virtio-net-pci,netdev=n0 \
        -device virtio-rng-pci -display none -serial file:"$D/console.log" -daemonize -pidfile "$D/pid"
    for _ in $(seq 60); do go true 2>/dev/null && return 0; sleep 2; done
    echo "the VM never came up, see $D/console.log"; exit 1
}
case "$1" in
start) start; echo up ;;
stop)  up && go "sudo poweroff" || true ;;
ssh)   shift; start; go "$@" ;;
put)   start; scp -q -r "${O[@]}" -P $PORT "$2" "bolt@127.0.0.1:$3" ;;
get)   start; scp -q -r "${O[@]}" -P $PORT "bolt@127.0.0.1:$2" "$3" ;;
*)     sed -n 2,3p "$0" ;;
esac
