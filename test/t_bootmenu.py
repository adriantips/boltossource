#!/usr/bin/env python3
"""Boot menu: the default entry, and safe mode by pressing 2."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM


def test_default():
    with BoltVM(name="menu-default") as vm:
        vm.expect("[ok] boot mode: normal", timeout=90)
        vm.expect("BoltOS is up. Launching desktop.", timeout=90)
        vm.expect_absent("KERNEL PANIC")
    print("PASS bootmenu-default: timeout selects the normal entry")


def test_safe_mode():
    with BoltVM(name="menu-safe") as vm:
        for _ in range(12):
            if "[ok] boot mode" in vm.serial():
                break
            vm.key("2")
            time.sleep(0.4)

        vm.expect("[ok] boot mode: safe", timeout=90)
        vm.expect("safe mode: skipping network + audio bring-up", timeout=90)
        vm.expect("BoltOS is up (safe mode). Starting BoltShell.", timeout=90)

        vm.expect_absent("Launching desktop")
        vm.expect_absent("KERNEL PANIC")

        vm.type("version\n")
        vm.expect("BoltOS", timeout=30)
    print("PASS bootmenu-safe: '2' boots to a working shell with net/GUI down")


def main():
    test_default()
    test_safe_mode()
    return 0


if __name__ == "__main__":
    sys.exit(main())
