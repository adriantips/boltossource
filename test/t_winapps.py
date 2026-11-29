#!/usr/bin/env python3
"""Device Manager, Character Map, Snipping Tool, Solitaire and Clipboard history."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

LOGIN_USER, LOGIN_PASS = "user", "bolt"

APPS = [
    ("Device Manager", "devmgr.ppm"),
    ("Character Map",  "charmap.ppm"),
    ("Snipping Tool",  "snip.ppm"),
    ("Solitaire",      "solitaire.ppm"),
    ("Clipboard",      "clipboard.ppm"),
]


def frame_colors(path, sample_every=97):
    """How many distinct colours are in the frame. A window that opened but
    never painted gives back the desktop's handful; a real one gives dozens."""
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    if len(parts) < 4 or not parts[0].startswith(b"P6"):
        return 0
    px = parts[3]
    seen = set()
    for i in range(0, len(px) - 3, 3 * sample_every):
        seen.add(px[i:i + 3])
    return len(seen)


def green_fraction(path, sample_every=31):
    """Solitaire's baize is the only large green area anything here draws, so
    this is how the test tells 'Solitaire opened' from 'a window opened'."""
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    if len(parts) < 4:
        return 0.0
    px, green, total = parts[3], 0, 0
    for i in range(0, len(px) - 3, 3 * sample_every):
        r, g, b = px[i], px[i + 1], px[i + 2]
        total += 1
        if g > 70 and g > r + 30 and g > b + 30:
            green += 1
    return green / total if total else 0.0


def list_missing(vm):
    """Which of the five the compositor does not have open, per `desk`.

    Call it with a Terminal focused; it leaves the Terminal focused.
    """
    vm.clear()
    vm.type("desk\n")
    vm.expect("window", timeout=30)
    time.sleep(0.6)
    listing = vm.serial()
    return [t for t, _ in APPS if t not in listing]


def history_tests(vm):
    """The clipboard ring, driven through `clip` in the GUI Terminal.

    Everything here is a property of kernel/clipboard.c, not of the window:
    newest first, no duplicate for a repeated copy, and a pinned entry that
    survives a clear. These are the parts that can actually regress silently.
    """
    def sh(line, expect, timeout=30):
        vm.clear()
        vm.type(line + "\n")
        vm.expect(expect, timeout=timeout)
        return vm.serial()

    vm.open_app("Terminal")

    sh("clip history clear", "cleared")
    sh("clip set alpha-one", "copied")
    sh("clip set beta-two", "copied")
    sh("clip set gamma-three", "copied")

    out = sh("clip history", "clipboard history:")
    for word in ("alpha-one", "beta-two", "gamma-three"):
        assert word in out, "%r never reached the history:\n%s" % (word, out[-800:])
    assert out.index("gamma-three") < out.index("alpha-one"), \
        "the history is not newest-first:\n%s" % out[-800:]
    print("  ok: three copies are in the ring, newest first")

    sh("clip set alpha-one", "copied")
    out = sh("clip history", "clipboard history:")
    assert out.count("alpha-one") == 1, "a repeated copy duplicated the entry:\n%s" % out[-800:]
    assert out.index("alpha-one") < out.index("gamma-three"), \
        "a repeated copy did not come to the front:\n%s" % out[-800:]
    print("  ok: copying the same text twice moves it rather than duplicating it")

    sh("clip restore 2", "clipboard:")
    out = sh("clip show", "clipboard:")
    assert "beta-two" in out, "restore did not put the entry back:\n%s" % out[-600:]
    print("  ok: an older entry can be put back on the clipboard")

    sh("clip set keep-me", "copied")
    sh("clip pin 0", "pinned")
    sh("clip history clear", "cleared")
    out = sh("clip history", "clipboard history:")
    assert "keep-me" in out, "the pinned entry was cleared:\n%s" % out[-600:]
    assert "gamma-three" not in out, "clear left an unpinned entry behind:\n%s" % out[-600:]
    print("  ok: pinned entries survive Clear and unpinned ones do not")

    vm.key("esc")
    time.sleep(0.3)


def devices_tests(vm):
    """The Device Manager's vendor table lives in kernel/pci.c, next to
    pci_class_name(), so `devices` names them too -- "8086:100e" needs a search
    engine and "Intel network" does not. QEMU's NIC is an Intel e1000, so the
    name has to come back on any machine this runs on.
    """
    vm.clear()
    vm.type("devices\n")
    vm.expect("PCI devices:", timeout=30)
    time.sleep(0.6)
    out = vm.serial()
    assert "Intel" in out, "no vendor was named:\n%s" % out[-800:]
    print("  ok: `devices` names its vendors from the same table")


def snip_tests(vm):
    """The Snipping Tool, end to end, driven by its keyboard shortcuts so the
    test needs no window coordinates: Enter captures the panel and Ctrl+S
    writes the crop into ~/Pictures. Both halves are real work -- fb_capture
    off VRAM, then the PNG encoder -- and neither says anything on serial, so
    the file is the only evidence.
    """
    for _ in range(3):
        vm.open_app("Snipping Tool", probe=False)
        time.sleep(1.2)
        vm.key("ret")
        time.sleep(2.5)
        vm.key("s", ctrl=True)
        time.sleep(3.0)
        vm.open_app("Terminal")
        vm.clear()
        vm.type("ls /home/user/Pictures\n")
        time.sleep(1.5)
        if "snip-1.png" in vm.serial():
            break
    vm.expect("snip-1.png", timeout=30)

    vm.clear()
    vm.type("meta /home/user/Pictures/snip-1.png\n")
    vm.expect("size :", timeout=30)
    time.sleep(0.4)
    m = re.search(r"size\s*:\s*(\d+) bytes", vm.serial())
    assert m, "meta printed no size:\n%s" % vm.serial()[-800:]
    size = int(m.group(1))
    assert 2000 < size < 900000, "implausible snip: %d bytes" % size
    print("  ok: the Snipping Tool captured the panel and wrote a %d-byte PNG" % size)

    vm.clear()
    vm.type("notify list -a\n")
    vm.expect("Snipping Tool", timeout=30)
    print("  ok: and said where it went")

    for _ in range(3):
        vm.open_app("Snipping Tool", probe=False)
        time.sleep(1.2)
        vm.key("up", meta=True)
        time.sleep(1.2)
        vm.key("ret")
        time.sleep(2.5)
        vm.drag(400, 300, 560, 420)
        time.sleep(1.0)
        vm.key("s", ctrl=True)
        time.sleep(2.5)
        vm.key("down", meta=True)
        time.sleep(0.8)
        vm.open_app("Terminal")
        vm.clear()
        vm.type("ls /home/user/Pictures\n")
        time.sleep(1.5)
        if "snip-2.png" in vm.serial():
            break
    vm.expect("snip-2.png", timeout=30)

    vm.clear()
    vm.type("meta /home/user/Pictures/snip-2.png\n")
    vm.expect("size :", timeout=30)
    time.sleep(0.4)
    m = re.search(r"size\s*:\s*(\d+) bytes", vm.serial())
    assert m, "meta printed no size for the crop:\n%s" % vm.serial()[-800:]
    crop = int(m.group(1))
    assert crop < size // 4, \
        ("the crop is %d bytes against %d for the whole screen -- the drag "
         "selected nothing and Save wrote the full panel again" % (crop, size))
    print("  ok: dragging a box crops it -- %d bytes against %d" % (crop, size))


def charmap_tests(vm):
    """Enter adds the selected glyph to the string being built, Ctrl+C copies
    it. The window opens on the degree sign, so one byte of text on the
    clipboard is the expected result -- and it has to be one byte, because a
    Character Map that copied the *name* of a character would be useless.
    """
    for _ in range(3):
        vm.open_app("Character Map", probe=False)
        time.sleep(1.2)
        vm.key("ret")
        time.sleep(0.5)
        vm.key("c", ctrl=True)
        time.sleep(0.7)
        vm.open_app("Terminal")
        vm.clear()
        vm.type("clip show\n")
        time.sleep(1.5)
        if "clipboard: text, 1 bytes" in vm.serial():
            break
    vm.expect("clipboard: text, 1 bytes", timeout=30)
    print("  ok: Character Map put the picked glyph on the clipboard")


BAIZE = (0x0B, 0x6E, 0x3C)
BAR_H = 24


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = [int(v) for v in parts[1].split()]
    return w, h, parts[3]


def baize_rect(path):
    """Solitaire's client rect, or None. The blended status strip is not the
    exact colour, so the box comes back BAR_H short and is grown back."""
    w, h, px = read_ppm(path)
    x0, y0, x1, y1 = w, h, -1, -1
    for y in range(h):
        row = y * w * 3
        for x in range(w):
            i = row + x * 3
            if px[i] == BAIZE[0] and px[i + 1] == BAIZE[1] and px[i + 2] == BAIZE[2]:
                if x < x0: x0 = x
                if y < y0: y0 = y
                if x > x1: x1 = x
                if y > y1: y1 = y
    if x1 < 0:
        return None
    return x0, y0, x1 - x0 + 1, y1 - y0 + 1 + BAR_H


def card_layout(cw, ch):
    """The same arithmetic as layout() in kernel/app_solitaire.c. If that
    changes, this has to change with it -- which is the cost of driving a GUI
    that cannot report its own geometry."""
    gap = max(cw // 60, 6)
    cardw = max((cw - gap * 8) // 7, 28)
    cardh = cardw * 7 // 5
    maxh = (ch - 24) // 3
    if cardh > maxh and maxh > 30:
        cardh = maxh
    ox = (cw - (cardw * 7 + gap * 6)) // 2
    return gap, cardw, cardh, ox, 10


def pip_ink(px, w, x0, y0, bw, bh):
    """(white, red, black) pixel counts in a rectangle -- enough to tell an
    empty foundation from one holding a red card from one holding a black."""
    white = red = black = 0
    for y in range(y0, y0 + bh, 2):
        for x in range(x0, x0 + bw, 2):
            i = (y * w + x) * 3
            r, g, b = px[i], px[i + 1], px[i + 2]
            if r > 220 and g > 220 and b > 215:
                white += 1
            elif r > 140 and g < 90 and b < 90:
                red += 1
            elif r < 60 and g < 60 and b < 60:
                black += 1
    return white, red, black


def play_tests(vm):
    """Play far enough to put an ace on a foundation, with the mouse.

    This is the only test here that exercises the rules rather than the
    painting, and it reaches a long way: turning the stock, hit-testing the
    fanned waste, and can_stack_found(). Turning a 24-card stock forty times
    sees every card in it, so at least one ace passes through the waste on any
    deal -- in draw-1. See the note at the call site for why that matters.

    Each foundation belongs to a suit -- 0 clubs, 1 diamonds, 2 hearts, 3
    spades -- so a card that landed on the wrong one shows up as red ink in a
    black slot, which is checked too. That rule exists because the empty slots
    are drawn with a ghost pip and the hint has to be true.
    """
    shot = vm.screenshot("play-start.ppm")
    box = baize_rect(shot)
    assert box, "the card table is not on screen; Solitaire is not in front"
    cx, cy, cw, ch = box
    gap, cardw, cardh, ox, oy = card_layout(cw, ch)

    stock = (cx + ox + cardw // 2, cy + oy + cardh // 2)
    waste = (cx + ox + cardw + gap + cardw // 2, cy + oy + cardh // 2)
    found_x = cx + ox + 3 * (cardw + gap)

    for _ in range(40):
        vm.click(*stock)
        time.sleep(0.2)
        vm.rclick(*waste)
        time.sleep(0.25)

    shot = vm.screenshot("play-foundations.ppm")
    w, _, px = read_ppm(shot)
    filled = []
    for f in range(4):
        white, red, black = pip_ink(px, w, found_x + f * (cardw + gap) + 6,
                                    cy + oy + 6, cardw - 12, cardh - 12)
        if white < 20:
            continue
        filled.append(f)
        want_red = f in (1, 2)
        if want_red:
            assert red > black, \
                "a black card is sitting on the %s foundation (red %d, black %d)" \
                % ("diamond" if f == 1 else "heart", red, black)
        else:
            assert black > red, \
                "a red card is sitting on the %s foundation (red %d, black %d)" \
                % ("club" if f == 0 else "spade", red, black)

    assert filled, ("forty turns of the stock put no ace on a foundation -- "
                    "the deal, the waste hit-test or try_to_foundation is wrong")
    print("  ok: playing by mouse put %d ace%s on the right foundation%s"
          % (len(filled), "" if len(filled) == 1 else "s",
             "" if len(filled) == 1 else "s"))


def main():
    with BoltVM(name="winapps", net=False) as vm:
        vm.sign_in(LOGIN_USER, LOGIN_PASS)
        print("  ok: signed in")

        history_tests(vm)
        devices_tests(vm)

        snip_tests(vm)
        charmap_tests(vm)

        base = vm.screenshot("winapps-desktop.ppm")
        base_colors = frame_colors(base)
        assert base_colors >= 8, "the desktop never painted (%d colours)" % base_colors

        for title, shot_name in APPS:
            vm.open_app(title, probe=False)
            time.sleep(1.2)
            shot = vm.screenshot(shot_name)
            n = frame_colors(shot)
            assert n >= 12, "%s: the frame has only %d colours" % (title, n)
            print("  ok: %s opened and painted (%d colours)" % (title, n))
            vm.key("esc")
            time.sleep(0.3)

        vm.open_app("Terminal")
        missing = list_missing(vm)
        for _ in range(4):
            if not missing:
                break
            print("  .. retrying: %s" % ", ".join(missing))
            for title in missing:
                vm.open_app(title, probe=False)
                time.sleep(1.0)
            vm.open_app("Terminal")
            missing = list_missing(vm)
        assert not missing, "never opened: %s\n%s" % (", ".join(missing), vm.serial()[-1200:])
        print("  ok: all five are open on the desktop")

        gf = 0.0
        for _ in range(3):
            vm.open_app("Solitaire", probe=False)
            time.sleep(1.4)
            shot = vm.screenshot("solitaire.ppm")
            gf = green_fraction(shot)
            if gf > 0.10:
                break
        assert gf > 0.10, "Solitaire's table is not on screen (green %.3f)" % gf
        print("  ok: the card table is drawn (green %.1f%% of the frame)" % (gf * 100))

        play_tests(vm)

        for _ in range(3):
            vm.type("n")
            time.sleep(0.4)
        vm.type("d")
        time.sleep(0.6)
        vm.key("spc")
        time.sleep(1.5)
        shot = vm.screenshot("solitaire-dealt.ppm")
        assert frame_colors(shot) >= 12, "Solitaire stopped painting after a new deal"
        print("  ok: Solitaire redeals and turns the stock")

        vm.expect_absent("KERNEL PANIC")
        assert vm.alive(), "QEMU died during the accessory-app test"
        print("  ok: the compositor survived all five")

    print("PASS winapps: the accessory apps open and draw")
    return 0


if __name__ == "__main__":
    sys.exit(main())
