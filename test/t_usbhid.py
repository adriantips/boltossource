#!/usr/bin/env python3
"""USB keyboard and mouse, with no PS/2 controller to fall back on."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, find_ovmf


def counters(vm, timeout=60):
    """`usb`'s per-endpoint report counts, as {"keyboard": n, "mouse": n}."""
    vm.clear()
    vm.type("usb\n")
    assert vm.wait_for("input:", timeout=timeout), \
        "`usb` printed no input line:\n" + vm.serial()[-1200:]
    time.sleep(0.8)
    out = vm.serial()
    got = {}
    for m in re.finditer(r"slot\s+(\d+)\s+(keyboard|mouse)\s+DCI\s+(\d+)\s+"
                         r"(\d+)-byte reports, (\d+) delivered", out):
        got[m.group(2)] = int(m.group(5))
    return got, out


def run(uefi=False, hub=False):
    devs = (["usb-hub,port=1", "usb-kbd,id=ukbd,port=1.1",
             "usb-mouse,id=umouse,port=1.2"] if hub else
            ["usb-kbd,id=ukbd", "usb-mouse,id=umouse"])
    name = "usbhid" + ("-hub" if hub else "") + ("-efi" if uefi else "")
    with BoltVM(name=name, net=False, uefi=uefi, usb=devs) as vm:
        log = vm.reach_shell(420 if uefi else 240, "2")

        if uefi:
            for bad in ("outside the low 4 GiB", "could not map MMIO"):
                assert bad not in log, \
                    "a BAR was refused on the UEFI path: %r\n%s" % (bad, log[-2000:])

        kb = re.search(r"\[xhci\] slot (\d+) iface (\d+): boot keyboard armed on "
                       r"DCI (\d+) \((\d+)-byte reports\)", log)
        assert kb, ("no USB keyboard was armed. Either the device did not "
                    "enumerate or its endpoint was refused; the xhci lines "
                    "above say which:\n" + log[-2000:])
        ms = re.search(r"\[xhci\] slot (\d+) iface (\d+): boot mouse armed on "
                       r"DCI (\d+) \((\d+)-byte reports\)", log)
        assert ms, "no USB mouse was armed:\n" + log[-2000:]
        print("  ok: keyboard on slot %s DCI %s, mouse on slot %s DCI %s"
              % (kb.group(1), kb.group(3), ms.group(1), ms.group(3)))

        assert int(kb.group(4)) >= 8, \
            "keyboard reports sized %s bytes; a boot report is 8" % kb.group(4)

        m = re.search(r"input: (\d+) keyboards? \((\d+) PS/2, (\d+) USB\), "
                      r"(\d+) pointers? \((\d+) PS/2, (\d+) USB\)", log)
        assert m, "the boot log printed no input summary:\n" + log[-1500:]
        assert int(m.group(3)) == 1 and int(m.group(6)) == 1, \
            "the summary counted %s USB keyboards and %s USB pointers, not 1 " \
            "and 1: %s" % (m.group(3), m.group(6), m.group(0))
        print("  ok: the boot log's input summary counts both of them")

        before, out = counters(vm)
        assert "keyboard" in before and "mouse" in before, \
            "`usb` did not list both HID endpoints:\n" + out[-1200:]

        marker = "usbhidmarker"
        vm.clear()
        vm.type("echo " + marker + "\n")
        assert vm.wait_for(marker, timeout=60), \
            "nothing typed reached the shell:\n" + vm.serial()[-1500:]

        for _ in range(12):
            vm.nudge(6, 4)
        time.sleep(0.6)

        after, out = counters(vm)
        assert after["keyboard"] > before["keyboard"], (
            "the USB keyboard delivered no reports (%d, was %d) although a line "
            "typed at the machine reached the shell -- so the keystrokes came "
            "in over the emulated PS/2 controller and the USB path is dead:\n%s"
            % (after["keyboard"], before["keyboard"], out[-1200:]))
        assert after["mouse"] > before["mouse"], (
            "the USB mouse delivered no reports after 12 movements (%d, was "
            "%d). Its endpoint is armed, so this is the endpoint never being "
            "scheduled:\n%s" % (after["mouse"], before["mouse"], out[-1200:]))
        print("  ok: %d keyboard and %d mouse reports crossed the wire"
              % (after["keyboard"] - before["keyboard"],
                 after["mouse"] - before["mouse"]))

    return 0


def main():
    print("-- legacy BIOS, devices on root ports")
    run(uefi=False)
    print("-- legacy BIOS, devices behind a hub")
    run(uefi=False, hub=True)
    if find_ovmf()[0]:
        print("-- UEFI, devices on root ports")
        run(uefi=True)
    else:
        print("  SKIP: no OVMF firmware, so the UEFI half did not run")
    print("PASS usbhid: a USB keyboard and mouse enumerate, arm, and deliver")
    return 0


if __name__ == "__main__":
    sys.exit(main())
