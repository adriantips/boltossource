#!/usr/bin/env python3
"""USB mice and keyboards that say yes to the boot protocol and then don't use it, like plenty of
real ones. Needs a QEMU with test/qemu-awkward-usb.patch in it, and skips without."""
import os, re, shutil, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, find_qemu, ROOT

KINDS = {"plain": ("odd=0", "odd=0"), "report-id": ("odd=1", "odd=1"), "bitmap": ("odd=2", "odd=2"), "composite": ("odd=3", "odd=1"),
         "mute": ("odd=4", "odd=4"), "slow": ("usb_version=1,odd=5", "odd=0"), "stubborn": ("usb_version=1,odd=6", "odd=0")}
KEYS = {"a": 0x1E, "z": 0x2C, "shift": 0x2A, "left": 0x80 | 0x4B}


def symbols():
    tools = os.environ.get("BOLTOS_TOOLS") or os.path.join(ROOT, "build", ".tools", "env", "bin")
    nm = shutil.which("llvm-nm") or shutil.which("llvm-nm", path=tools)
    assert nm, "llvm-nm not found (set BOLTOS_TOOLS)"
    out = subprocess.run([nm, os.path.join(ROOT, "build", "kernel.elf")], capture_output=True, text=True).stdout
    return {n: int(a, 16) - 0xFFFFFFFF80000000 for a, n in re.findall(r"^(\w+) b (mx|my|btns|kdown|artail)$", out, re.M)}


def run(kind):
    k, m = KINDS[kind]
    sym = symbols()
    with BoltVM(name="usbawkward-" + kind, net=False, disks=False,
                usb=["usb-kbd," + k, "usb-mouse," + m]) as vm:
        vm.expect("input: ", timeout=120)
        time.sleep(4)

        def peek(at, fmt="dw"):
            r = vm._cmd({"execute": "human-monitor-command", "arguments": {"command-line": "xp /1%s 0x%x" % (fmt, at)}})
            return int(re.search(r":\s*(-?\d+)", str(r)).group(1))

        def event(ty, **data):
            vm._cmd({"execute": "input-send-event", "arguments": {"events": [{"type": ty, "data": data}]}})
            time.sleep(0.12)

        x, y = peek(sym["mx"]), peek(sym["my"])
        for _ in range(5):
            event("rel", axis="x", value=11)
        for _ in range(5):
            event("rel", axis="y", value=7)
        got = (peek(sym["mx"]) - x, peek(sym["my"]) - y)
        clicks = []
        for b in ("left", "right", "middle"):
            event("btn", button=b, down=True)
            clicks.append(peek(sym["btns"], "ub"))
            event("btn", button=b, down=False)
            clicks.append(peek(sym["btns"], "ub"))
        keys = {}
        for q, sc in KEYS.items():
            event("key", key={"type": "qcode", "data": q}, down=True)
            down = [n for n, c in KEYS.items() if peek(sym["kdown"] + c, "ub")] + (["ctrl"] if peek(sym["kdown"] + 0x1D, "ub") else [])
            event("key", key={"type": "qcode", "data": q}, down=False)
            keys[q] = (down, peek(sym["kdown"] + sc, "ub"))
        print("  %s: moved %s, buttons %s, keys %s" % (kind, got, clicks, {q: v[0] for q, v in keys.items()}))
        before = peek(sym["artail"], "ub")
        event("key", key={"type": "qcode", "data": "meta_l"}, down=True)
        event("key", key={"type": "qcode", "data": "meta_l"}, down=False)
        shortcuts = (peek(sym["artail"], "ub") - before) % 16
        assert got == (55, 35), "pushed 55 right and 35 down, went %d,%d" % got
        assert clicks == [1, 0, 2, 0, 4, 0], "left, right, middle came out as %s" % clicks
        assert all(v == ([q], 0) for q, v in keys.items()), "keys came out as %s" % keys
        assert shortcuts == 1, "the Start key set off %d shortcuts" % shortcuts
        vm.expect_absent("KERNEL PANIC")


def main():
    if "odd=" not in subprocess.run([find_qemu(), "-device", "usb-mouse,help"], capture_output=True, text=True).stdout:
        print("SKIP usbawkward: this QEMU only has polite devices")
        return 0
    for kind in sys.argv[1:] or KINDS:
        run(kind)
    print("PASS usbawkward")
    return 0


if __name__ == "__main__":
    sys.exit(main())
