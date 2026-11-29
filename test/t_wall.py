#!/usr/bin/env python3
"""Wallpapers: the right render gets picked for each resolution."""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

LOGIN_USER, LOGIN_PASS = "user", "bolt"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WALLDIR = os.path.join(ROOT, "assets", "wallpapers")

SIDEBAR_DISPLAY = (90 + 10 + 60, 82 + 84 + 38 + 17)
_SEG_X, _SEG_W = 90 + 220 + 28 + 16, 860 - 220 - 56 - 32
_SEG_SLOT = (_SEG_W - 4) // 5
CHIP_1080P = (_SEG_X + 2 + 2 * _SEG_SLOT + _SEG_SLOT // 2, 82 + 66 + 62 + 15)

RENDERS = ["aurora-1024x768.jpg",  "aurora-1280x720.jpg",
           "aurora-1920x1080.jpg", "aurora-2560x1440.jpg",
           "aurora-3840x2160.jpg"]


def run(vm, line, timeout=15):
    vm.clear()
    vm.type(line + "\n")
    time.sleep(2.0)
    return vm.serial()


def field(out, name):
    """The last `name ...` line of a `display` report, without the name."""
    for ln in reversed(out.splitlines()):
        if ln.startswith(name + " "):
            return ln[len(name):].strip()
    raise AssertionError("no %r line in:\n%s" % (name, out[-800:]))


def patch(img, box):
    """Mean RGB of a region. A box filter down to one pixel is the average,
    and comparing averages rather than pixels is deliberate -- the panel has
    been through a JPEG round trip the source file has not."""
    from PIL import Image
    return img.crop(box).convert("RGB").resize((1, 1), Image.BOX).getpixel((0, 0))


def main():
    try:
        from PIL import Image
    except ImportError:
        print("SKIP: needs Pillow to read the panel back")
        return 0

    with BoltVM(name="wall", net=False) as vm:
        vm.sign_in(LOGIN_USER, LOGIN_PASS)
        vm.open_app("Terminal")

        out = run(vm, "ls /usr/share/wallpapers")
        for f in RENDERS:
            assert f in out, "%s was not seeded:\n%s" % (f, out[-800:])
        print("  ok: one render seeded per entry in the resolution table")

        out = run(vm, "display")
        assert "/usr/share/wallpapers/aurora-1024x768.jpg" in field(out, "wallpaper"), \
            "a fresh machine did not come up on the 1024x768 render:\n" + out[-800:]
        print("  ok: a machine with no saved choice gets the render for its mode")

        vm.screenshot("wall-1024x768")
        shot = Image.open(os.path.join(ROOT, "test", "out", "wall-1024x768"))
        assert shot.size == (1024, 768), "panel is %s" % (shot.size,)
        box = (880, 590, 1010, 670)
        want = patch(Image.open(os.path.join(WALLDIR, "aurora-1024x768.jpg")), box)
        got = patch(shot, box)
        off = max(abs(a - b) for a, b in zip(want, got))
        assert off <= 12, \
            "the desktop does not match the shipped render there: %s vs %s" % (got, want)
        print("  ok: the panel shows the render, not a gradient (dRGB <= %d)" % off)

        vm.open_app("Settings", probe=False)
        time.sleep(2.0)
        vm.click(*SIDEBAR_DISPLAY)
        time.sleep(1.0)
        vm.click(*CHIP_1080P)
        time.sleep(8.0)

        vm.open_app("Terminal")
        out = run(vm, "display")
        assert "/usr/share/wallpapers/aurora-1920x1080.jpg" in field(out, "wallpaper"), \
            "the wallpaper did not follow the mode change:\n" + out[-800:]

        vm.screenshot("wall-1920x1080")
        shot = Image.open(os.path.join(ROOT, "test", "out", "wall-1920x1080"))
        assert shot.size == (1920, 1080), "the mode never changed: panel is %s" % (shot.size,)
        box = (1440, 540, 1890, 880)
        want = patch(Image.open(os.path.join(WALLDIR, "aurora-1920x1080.jpg")), box)
        got = patch(shot, box)
        off = max(abs(a - b) for a, b in zip(want, got))
        assert off <= 12, \
            "1080p is showing something other than the 1080p render: %s vs %s" % (got, want)
        print("  ok: a mode change swaps to the render cut for the new panel")

    print("t_wall: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
