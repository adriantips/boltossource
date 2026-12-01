#!/usr/bin/env python3
"""A USB tablet (QEMU's and VirtualBox's default pointer): not a boot mouse, so it only works
if the report descriptor gets parsed. Absolute moves must land where they were aimed."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM


def tablet_line(vm):
    vm.clear()
    vm.type("usb\n")
    assert vm.wait_for("input:", timeout=30), vm.serial()[-1200:]
    time.sleep(0.8)
    return re.search(r"slot\s+\d+\s+tablet\s+DCI\s+\d+\s+\d+-byte reports, (\d+) delivered(?:, last at (\d+),(\d+))?",
                     vm.serial())


def main():
    with BoltVM(name="usbtablet", net=False, disks=False, usb=["usb-tablet,id=utab", "usb-kbd,id=ukbd"]) as vm:
        log = vm.reach_shell(240, "2")
        assert "absolute pointer armed" in log, "the tablet was not armed:\n" + log[-2000:]
        print("  ok: usb-tablet armed from its report descriptor")

        m = re.search(r"framebuffer[^\n]*?(\d{3,4})x(\d{3,4})", log)
        for fx, fy in ((0.25, 0.5), (0.75, 0.2)):
            vm._cmd({"execute": "input-send-event", "arguments": {"events": [
                {"type": "abs", "data": {"axis": "x", "value": int(fx * 0x7FFF)}},
                {"type": "abs", "data": {"axis": "y", "value": int(fy * 0x7FFF)}}]}})
            time.sleep(0.5)
            t = tablet_line(vm)
            assert t and int(t.group(1)) > 0 and t.group(2), "no tablet reports:\n" + vm.serial()[-1200:]
            x, y = int(t.group(2)), int(t.group(3))
            if m:
                w, h = int(m.group(1)), int(m.group(2))
                assert abs(x - fx * (w - 1)) <= 2 and abs(y - fy * (h - 1)) <= 2, \
                    "aimed at %.2f,%.2f of %dx%d, landed at %d,%d" % (fx, fy, w, h, x, y)
            print("  ok: moved to %.2f,%.2f of the screen -> %d,%d" % (fx, fy, x, y))
        vm.expect_absent("KERNEL PANIC")
    print("PASS usbtablet")
    return 0


if __name__ == "__main__":
    sys.exit(main())
