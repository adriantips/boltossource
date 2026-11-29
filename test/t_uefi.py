#!/usr/bin/env python3
"""UEFI boot reaches the desktop. Skips if there's no OVMF."""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, find_ovmf


def main():
    if not find_ovmf()[0]:
        print("SKIP uefi: no OVMF firmware found")
        return 0

    with BoltVM(name="uefi", uefi=True) as vm:
        vm.expect("BoltOS kernel", timeout=120)
        vm.expect("[ok] boot mode: normal", timeout=60)
        vm.expect("[ok] VMM online", timeout=60)
        vm.expect("BoltOS is up. Launching desktop.", timeout=300)
        vm.expect_absent("KERNEL PANIC")
        log = vm._buf

    m = re.search(r"\[pmm\] (\d+) frames managed \((\d+) MiB\), "
                  r"(\d+) free \((\d+) MiB\)", log)
    assert m, "no [pmm] line on a UEFI boot:\n" + log[-1500:]
    managed, free = int(m.group(2)), int(m.group(4))
    assert free > managed // 2, (
        "booted with %d MiB free of %d MiB managed -- the E820 map built in "
        "boot/uefi_boot.c is being misread. Check that struct e820 there is "
        "still the same 24 bytes wide as the one in mm/pmm.c." % (free, managed))
    high = re.findall(r"\[pci\] BAR (0x[0-9a-f]+) is above the direct map; "
                      r"mapped at (0x[0-9a-f]+)", log)
    assert high, ("no BAR was mapped above the direct map. OVMF puts its "
                  "64-bit BARs at 768 GiB, so either the firmware changed or "
                  "pci_map_bar() is refusing them again -- which costs this "
                  "machine its USB, its NVMe and its keyboard:\n" + log[-2000:])
    for bad in ("outside the low 4 GiB", "could not map MMIO"):
        assert bad not in log, "a BAR was refused: %r\n%s" % (bad, log[-2000:])
    print("  ok: %d BAR%s above 4 GiB mapped into the MMIO window (%s)"
          % (len(high), "" if len(high) == 1 else "s",
             ", ".join(a for a, _ in high)))

    print("PASS uefi: BOOTX64.EFI booted the kernel to the desktop "
          "(%d MiB free of %d)" % (free, managed))
    return 0


if __name__ == "__main__":
    sys.exit(main())
