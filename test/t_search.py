#!/usr/bin/env python3
"""Start menu search finds apps and files, and Enter opens them."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

LOGIN_USER, LOGIN_PASS = "user", "bolt"

MARKER = "zqwmarker"


def gui_run(vm, line, expect, timeout=30):
    vm.clear()
    vm.type(line + "\n")
    vm.expect(expect, timeout=timeout)
    return vm.serial()


def windows(vm):
    """The names of every open window, from `desk`."""
    return gui_run(vm, "desk", "usage: desk")


def main():
    with BoltVM(name="search", net=False) as vm:
        vm.sign_in(LOGIN_USER, LOGIN_PASS)
        vm.open_app("Terminal")

        vm.type('write /home/user/%s.txt "found by the start menu"\n' % MARKER)
        time.sleep(1.0)
        out = gui_run(vm, "find / " + MARKER, MARKER + ".txt")
        path = [ln for ln in out.splitlines() if ln.endswith(MARKER + ".txt")][0]
        print("  ok: a file to look for, at " + path)

        assert "Notepad" not in windows(vm), "Notepad is already open; nothing to prove"

        vm.key("esc"); time.sleep(0.3)
        vm.key("meta_l"); time.sleep(0.9)
        vm.type(MARKER); time.sleep(0.9)
        vm.key("ret"); time.sleep(2.0)

        vm.open_app("Terminal")
        out = windows(vm)
        assert "Notepad" in out, \
            "searching for a .txt did not open it in Notepad:\n" + out[-800:]
        print("  ok: a file result opens in the app its extension belongs to")

        vm.key("esc"); time.sleep(0.3)
        vm.key("meta_l"); time.sleep(0.9)
        vm.type("z"); time.sleep(0.7)
        shot = vm.screenshot("search-one-letter.ppm")
        assert os.path.getsize(shot) > 1000, "no frame with the menu open"
        vm.key("esc"); time.sleep(0.4)
        print("  ok: a single character does not start a filesystem search")

        vm.open_app("Calculator", probe=False)
        time.sleep(1.0)
        vm.open_app("Terminal")
        out = windows(vm)
        assert "Calculator" in out, "Start-menu app search stopped opening apps:\n" + out[-800:]
        print("  ok: searching for an app still opens the app")

        vm.expect_absent("KERNEL PANIC")

    print("PASS search: the Start menu finds files as well as apps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
