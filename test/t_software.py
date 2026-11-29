#!/usr/bin/env python3
"""Software: installing a package without touching a terminal."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

LOGIN_USER, LOGIN_PASS = "user", "bolt"

TITLE_H, HEAD_H, ROW_H, BTN_W, BTN_H = 32, 76, 54, 78, 26
SCREEN_W = 1024


def row_button(row):
    x = SCREEN_W - BTN_W - 16 + BTN_W // 2
    ry = TITLE_H + HEAD_H + row * ROW_H
    return x, ry + (ROW_H - BTN_H) // 2 + BTN_H // 2


def sign_in(vm):
    vm.sign_in(LOGIN_USER, LOGIN_PASS)


def main():
    with BoltVM(name="software", net=False) as vm:
        sign_in(vm)

        vm.open_app("Software", probe=False)
        vm.key("up", meta=True)
        time.sleep(1.5)
        shot = vm.screenshot("software.ppm")
        assert os.path.getsize(shot) > 1000, "the Software window drew nothing"
        print("  ok: the Software window opens and draws")

        x, y = row_button(0)
        vm.clear()
        vm.click(x, y)
        assert vm.wait_for("[notify:", timeout=180), \
            "clicking the button did nothing:\n" + vm.serial()[-1200:]
        log = vm.serial()
        assert "Software:" in log, "no notification from the app:\n" + log[-1200:]
        first_installed = "Installed" in log
        assert first_installed or "Removed" in log, \
            "the app neither installed nor removed:\n" + log[-1200:]
        print("  ok: a click runs the package manager and reports what it did")

        time.sleep(1.5)
        vm.clear()
        vm.click(x, y)
        assert vm.wait_for("[notify:", timeout=180), \
            "the second click did nothing:\n" + vm.serial()[-1200:]
        log = vm.serial()
        want = "Removed" if first_installed else "Installed"
        assert want in log, \
            "the button did not flip to %s:\n%s" % (want, log[-1200:])
        print("  ok: the button follows the package's state, both ways")

        line = [l for l in log.splitlines() if "Software: " + want in l][-1]
        name = line.split(want, 1)[1].strip()
        assert name, "the notification did not name the package:\n" + line

        vm.open_app("Terminal")
        vm.clear()
        vm.type("pkg info %s\n" % name)
        vm.expect("status:", timeout=60)
        out = vm.serial()
        expect = "not installed" if want == "Removed" else "installed"
        status = out.split("status:", 1)[1].split("\n")[0].strip()
        assert status == expect, \
            "the window said %s but pkg says '%s'" % (want, status)
        print("  ok: `pkg info %s` agrees with what the window did" % name)

        vm.expect_absent("KERNEL PANIC")

    print("PASS software: the package manager has a window, and it is the real one")
    return 0


if __name__ == "__main__":
    sys.exit(main())
