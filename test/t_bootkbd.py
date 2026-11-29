#!/usr/bin/env python3
"""Mashing keys during boot must not cost you the keyboard. (It used to.)"""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM


def main():
    with BoltVM(name="bootkbd", net=False, extra=["-vga", "none"]) as vm:
        while "boot mode" not in vm.serial():
            vm.key("2")
            time.sleep(0.3)
        for _ in range(4):
            vm.type("xyzzy")
        print("  ok: typed 20 characters during kernel bring-up")

        vm.expect("BoltShell ready", timeout=180)
        deadline = time.time() + 90
        while time.time() < deadline:
            vm.clear()
            vm.key("ret")
            vm.type("echo keyboardalive\n")
            time.sleep(1.2)
            if "keyboardalive" in vm.serial():
                break
        else:
            raise AssertionError(
                "the keyboard is dead after typing during boot\n--- serial ---\n"
                + vm.serial()[-1500:])
        print("  ok: the keyboard still works after being typed at during boot")

        log = vm.serial() + open(vm.serial_path, "rb").read().decode("utf-8", "replace")
        assert "xyzzy" in log, \
            "the keystrokes typed during boot vanished entirely\n" + log[-1500:]
        print("  ok: the keystrokes were queued, not dropped")

        vm.expect_absent("KERNEL PANIC")

    print("PASS bootkbd: typing during boot costs neither the keys nor the keyboard")
    return 0


if __name__ == "__main__":
    sys.exit(main())
