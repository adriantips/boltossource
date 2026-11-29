#!/usr/bin/env python3
"""Boot smoke test: BIOS boot reaches the desktop and the shell answers."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM


def main():
    with BoltVM(name="boot") as vm:
        vm.expect("BoltOS kernel", timeout=60)

        for marker in ("[ok] GDT + TSS loaded",
                       "[ok] IDT (256 vectors)",
                       "[ok] VMM online",
                       "[ok] kernel heap online",
                       "[ok] PIT @ 1000 Hz",
                       "[ok] interrupts enabled",
                       "[ok] ramfs mounted",
                       "[ok] VFS",
                       "[ok] user accounts",
                       "[ok] preemptive scheduler"):
            vm.expect(marker, timeout=90)

        vm.expect("hello: done, exiting 0", timeout=60)

        vm.expect("BoltOS is up. Launching desktop.", timeout=60)

        vm.expect_absent("KERNEL PANIC")
        print("PASS boot: kernel reached the desktop with no panic")
    return 0


if __name__ == "__main__":
    sys.exit(main())
