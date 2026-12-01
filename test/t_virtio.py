#!/usr/bin/env python3
"""virtio 1.0 devices: a virtio-blk disk reads back byte-exact and takes writes,
a virtio keyboard types into the shell, and lspci names them from pci.ids."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, ROOT

OUT = os.path.join(ROOT, "test", "out")


def fnv1a64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def main():
    os.makedirs(OUT, exist_ok=True)
    img = os.path.join(OUT, "virtio-blk.img")
    data = os.urandom(4 * 1024 * 1024)
    with open(img, "wb") as f:
        f.write(data)
    extra = ["-vga", "none",
             "-drive", "file=%s,format=raw,if=none,id=vb" % img, "-device", "virtio-blk-pci,drive=vb",
             "-device", "virtio-tablet-pci", "-device", "virtio-keyboard-pci"]
    with BoltVM(name="virtio", disks=False, extra=extra) as vm:
        log = vm.reach_shell(180, "1")
        assert "[virtio-blk]" in log and "-> vda, 4 MB" in log, "virtio-blk did not bind\n" + log[-1500:]
        assert "Virtio Keyboard" in log and "(absolute)" in log, "virtio-input did not bind\n" + log[-1500:]
        print("  ok: virtio-blk, virtio keyboard and tablet bound")

        assert "first key from QEMU Virtio Keyboard" in log, "keys never came through virtio\n" + log[-1500:]
        print("  ok: shell driven through the virtio keyboard")

        for lba, n in ((0, 1), (1000, 64), (8191, 1)):
            vm.clear()
            vm.type("diskhash vda %d %d\n" % (lba, n))
            vm.expect("fnv1a64", timeout=20)
            time.sleep(0.4)
            m = re.search(r"fnv1a64\s+([0-9a-f]+)\s+vda", vm.serial())
            want = fnv1a64(data[lba * 512:(lba + n) * 512])
            assert m and int(m.group(1), 16) == want, "vda lba %d: %s, want %x" % (lba, m and m.group(1), want)
        print("  ok: raw reads match the image byte for byte")

        vm.clear()
        vm.type("diskhash vda 77 -w\n")
        vm.expect("write test:", timeout=20)
        time.sleep(0.4)
        assert "write test: ok" in vm.serial(), vm.serial()[-600:]
        print("  ok: a written sector reads back, and the original is put back")

        vm.clear()
        vm.type("lspci -v\n")
        vm.expect("names from pci.ids", timeout=20)
        out = vm.serial()
        assert re.search(r"Virtio .*block device", out, re.I), out[-2000:]
        assert "Driver: virtio-blk" in out and "Driver: virtio-input" in out, out[-2000:]
        print("  ok: lspci names them and shows the bound drivers")
        vm.expect_absent("KERNEL PANIC")

    with open(img, "rb") as f:
        assert f.read() == data, "the disk changed: the write test did not restore lba 77"
    print("PASS virtio")
    return 0


if __name__ == "__main__":
    sys.exit(main())
