#!/usr/bin/env python3
"""BoltOS QEMU harness: boot a machine, watch the serial log, type at it.

    with BoltVM(name="boot") as vm:
        vm.expect("BoltOS is up", timeout=90)
        vm.type("help\\n")
        vm.expect("commands total")
        vm.screenshot("desktop.ppm")

Every test in test/ goes through this. Input goes over QMP.
"""
import json, os, re, shutil, socket, subprocess, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_qemu():
    env = os.environ.get("BOLTOS_QEMU")
    if env and os.path.exists(env):
        return env
    for c in (r"C:\Program Files\qemu\qemu-system-x86_64.exe",
              r"C:\msys64\ucrt64\bin\qemu-system-x86_64.exe",
              "/usr/bin/qemu-system-x86_64"):
        if os.path.exists(c):
            return c
    found = shutil.which("qemu-system-x86_64")
    if found:
        return found
    raise SystemExit("QEMU not found (set BOLTOS_QEMU)")


def find_ovmf():
    """(code, vars) UEFI firmware images, or (None, None)."""
    env = os.environ.get("BOLTOS_OVMF_CODE")
    cands = []
    if env and os.path.exists(env):
        cands.append(os.path.dirname(env))
    qd = os.path.dirname(find_qemu())
    cands += [os.path.join(qd, "..", "share", "qemu"), os.path.join(qd, "share"),
              "/usr/share/OVMF", "/usr/share/ovmf"]
    for d in cands:
        for f in ("edk2-x86_64-code.fd", "OVMF_CODE.fd", "OVMF_CODE.4m.fd"):
            p = os.path.join(d, f)
            if not os.path.exists(p):
                continue
            for v in ("edk2-i386-vars.fd", "OVMF_VARS.fd", "OVMF_VARS.4m.fd"):
                vp = os.path.join(d, v)
                if os.path.exists(vp):
                    return os.path.abspath(p), os.path.abspath(vp)
            return os.path.abspath(p), None
    return None, None


_QC = {".": "dot", "/": "slash", "-": "minus", " ": "spc", "\t": "tab",
       "=": "equal", ",": "comma", ";": "semicolon", "'": "apostrophe",
       "[": "bracket_left", "]": "bracket_right", "\\": "backslash",
       "`": "grave_accent"}
_SH = {":": "semicolon", "?": "slash", "+": "equal", "*": "8", "(": "9",
       ")": "0", "_": "minus", "!": "1", "@": "2", "#": "3", "$": "4",
       "%": "5", "^": "6", "&": "7", '"': "apostrophe", "<": "comma",
       ">": "dot", "|": "backslash", "~": "grave_accent",
       "{": "bracket_left", "}": "bracket_right"}


def _drive(tag, path, snapshot):
    s = ",snapshot=on" if snapshot else ""
    return "id=%s,file=%s,format=raw,if=none%s" % (tag, path, s)


def _free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class BoltVM:
    """One QEMU instance with a serial log and a QMP control channel.

    snapshot=True (the default) makes every disk copy-on-write for the run, so a
    test can format and scribble without disturbing the developer's persistent
    images. Persistence tests pass snapshot=False and their own scratch copies.
    """

    def __init__(self, name="vm", uefi=False, disks=True, net=True, snapshot=True,
                 memory="2G", smp=2, extra=None, port=None, workdir=None,
                 boot_img=None, data_disks=None, no_reboot=False, nic="e1000",
                 hostfwd=None, audio="ac97", wav=None, ipv6=False,
                 netdev=None, mac=None, usb=None, boot_bus="ide"):
        self.name = name
        self.uefi = uefi
        self.workdir = workdir or os.path.join(ROOT, "test", "out")
        os.makedirs(self.workdir, exist_ok=True)
        self.serial_path = os.path.join(self.workdir, name + "-serial.log")
        self.port = port or _free_port()
        self._read = 0
        self._buf = ""
        self.proc = None
        self.qmp = None
        self.pos = [512, 384]

        img = boot_img or os.path.join(ROOT, "iso", "os.img")
        if not os.path.exists(img):
            raise SystemExit("%s missing -- run build.sh first" % img)

        xhci = ["-device", "qemu-xhci,id=xhci"] if boot_bus == "usb" else []

        def boot_drive():
            d = ["-drive", _drive("boot", img, snapshot)]
            if boot_bus == "usb":
                return xhci + d + ["-device",
                                   "usb-storage,bus=xhci.0,drive=boot,bootindex=0"]
            return d + ["-device", "ide-hd,drive=boot,bus=ide.0,unit=0"]

        a = [find_qemu()]
        if uefi:
            code, varsf = find_ovmf()
            if not code:
                raise SystemExit("OVMF firmware not found; cannot run a UEFI test")
            a += ["-drive", "if=pflash,format=raw,unit=0,readonly=on,file=" + code]
            if varsf:
                myvars = os.path.join(self.workdir, name + "-OVMF_VARS.fd")
                shutil.copyfile(varsf, myvars)
                a += ["-drive", "if=pflash,format=raw,unit=1,file=" + myvars]
            if boot_img:
                a += boot_drive()
            else:
                a += ["-drive", "id=esp,file=fat:rw:" + os.path.join(ROOT, "esp") +
                      ",format=raw,if=none",
                      "-device", "ide-hd,drive=esp,bus=ide.0,unit=0"]
        else:
            a += boot_drive()

        if data_disks is None:
            data_disks = [("hdd",  "disk-hdd.img",  "ide-hd,drive=hdd,bus=ide.1,unit=0,rotation_rate=7200"),
                          ("ssd",  "disk-ssd.img",  "ide-hd,drive=ssd,bus=ide.1,unit=1,rotation_rate=1"),
                          ("nvm",  "disk-nvme.img", "nvme,drive=nvm,serial=BOLTNVME01")] if disks else []
        for tag, fname, dev in data_disks:
            p = fname if os.path.isabs(fname) else os.path.join(ROOT, "iso", fname)
            if os.path.exists(p):
                a += ["-drive", _drive(tag, p, snapshot), "-device", dev]

        if usb:
            if not xhci:
                a += ["-device", "qemu-xhci,id=xhci"]
            for n, spec in enumerate(usb):
                if spec.startswith("disk:"):
                    path = spec[5:]
                    tag = "usbdisk%d" % n
                    a += ["-drive", _drive(tag, path, snapshot),
                          "-device", "usb-storage,bus=xhci.0,drive=%s" % tag]
                else:
                    a += ["-device", "%s,bus=xhci.0" % spec]

        self.wav_path = None
        if wav:
            self.wav_path = wav if os.path.isabs(wav) else os.path.join(self.workdir, wav)
            audiodev = ("wav,id=snd0,path=%s,out.frequency=48000,out.channels=2"
                        ",out.format=s16" % self.wav_path)
        else:
            audiodev = "none,id=snd0"

        a += ["-m", memory, "-smp", str(smp), "-cpu", "max", "-rtc", "base=utc",
              "-vga", "std", "-global", "VGA.vgamem_mb=64",
              "-audiodev", audiodev]
        if audio in ("ac97", "both"):
            a += ["-device", "AC97,audiodev=snd0"]
        if audio in ("hda", "both"):
            a += ["-device", "intel-hda,id=hda",
                  "-device", "hda-duplex,bus=hda.0,audiodev=snd0"]
        elif audio == "hda-nocodec":
            a += ["-device", "intel-hda,id=hda"]
        if net:
            if netdev:
                nd = netdev
            else:
                nd = "user,id=net0"
                if ipv6:
                    nd += ",ipv4=on,ipv6=on"
                for hp, gp in (hostfwd or []):
                    nd += ",hostfwd=tcp::%d-:%d" % (hp, gp)
            dev = nic + ",netdev=net0"
            if mac:
                dev += ",mac=" + mac
            a += ["-netdev", nd, "-device", dev]
        a += ["-display", "none",
              "-serial", "file:" + self.serial_path,
              "-qmp", "tcp:127.0.0.1:%d,server,nowait" % self.port]
        if no_reboot:
            a += ["-no-reboot"]
        a += extra or []
        self.args = a

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.stop()
        return False

    def start(self):
        if os.path.exists(self.serial_path):
            os.remove(self.serial_path)
        self._errf = open(self.serial_path + ".stderr", "wb")
        self.proc = subprocess.Popen(self.args, stdout=subprocess.DEVNULL,
                                     stderr=self._errf)
        self._connect_qmp()

    def qemu_stderr(self):
        try:
            self._errf.flush()
            with open(self.serial_path + ".stderr", "rb") as fh:
                return fh.read().decode("utf-8", "replace")
        except (OSError, AttributeError):
            return ""

    def _connect_qmp(self):
        for _ in range(160):
            if self.proc.poll() is not None:
                raise SystemExit("QEMU exited early:\n" + self.qemu_stderr())
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=2)
                self.qmp = s.makefile("rwb", buffering=0)
                self._rd()
                self._cmd({"execute": "qmp_capabilities"})
                return
            except OSError:
                time.sleep(0.25)
        raise SystemExit("QMP connect failed")

    def stop(self):
        try:
            if self.qmp:
                self._cmd({"execute": "quit"}, want_reply=False)
        except Exception:
            pass
        if self.proc:
            try:
                self.proc.wait(timeout=10)
            except Exception:
                self.proc.kill()

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def _rd(self):
        while True:
            line = self.qmp.readline()
            if not line:
                return None
            d = json.loads(line)
            if "event" in d:
                continue
            return d

    def _cmd(self, d, want_reply=True):
        self.qmp.write((json.dumps(d) + "\n").encode())
        return self._rd() if want_reply else None

    def serial(self):
        """Everything the guest has written to COM1 so far."""
        try:
            with open(self.serial_path, "rb") as fh:
                fh.seek(self._read)
                chunk = fh.read()
                self._read += len(chunk)
        except FileNotFoundError:
            chunk = b""
        if chunk:
            self._buf += chunk.decode("utf-8", "replace")
        return self._buf

    def clear(self):
        """Forget everything seen so far. Output already written stays in the
        log file but stops matching, so a test can wait for the NEXT occurrence
        of a line that has appeared before -- e.g. the boot banner after a
        reboot, since a warm reset keeps appending to the same serial file."""
        self.serial()
        self._buf = ""

    def wait_for(self, needle, timeout=90, poll=0.25):
        """Block until `needle` appears on the serial log. True if it did."""
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.serial():
                return True
            if self.proc.poll() is not None:
                return needle in self.serial()
            time.sleep(poll)
        return needle in self.serial()

    def expect(self, needle, timeout=90):
        if not self.wait_for(needle, timeout):
            raise AssertionError("timed out waiting for %r\n--- serial tail ---\n%s"
                                 % (needle, self.serial()[-3000:]))

    def expect_absent(self, needle):
        if needle in self.serial():
            raise AssertionError("unexpected %r on the serial log" % needle)

    def reach_shell(self, timeout=180, entry="2"):
        """Pick a boot-menu entry and wait until the shell is really reading.

        Not expect("BoltShell ready"). /bin/hello runs in ring 3 on another
        thread and writes to the same serial port, so the banner routinely
        arrives cut in half -- "BoltShell rea" ... "dy. 134 commands" -- and no
        substring of it is safe to wait for. Twenty-two tests each carried a
        copy of that wait and each could lose the race; t_net's author hit it,
        documented it, and fixed it in one file.

        Probing is reliable where matching a banner is not: if a marker typed
        at the prompt comes back, the shell is reading input, which is the
        thing every caller actually wants to know.

        `entry` is the boot-menu key -- "2" for safe mode (a text shell, no
        desktop or network), "1" for a normal boot. Returns the boot log,
        which probing would otherwise clear and which callers assert on.
        """
        deadline = time.time() + timeout
        while time.time() < deadline and "boot mode" not in self.serial():
            self.key(entry)
            time.sleep(0.4)

        quiet_since = time.time()
        last = len(self.serial())
        while time.time() < deadline:
            time.sleep(0.3)
            now = len(self.serial())
            if now != last:
                last = now
                quiet_since = time.time()
            elif time.time() - quiet_since > 1.5:
                break

        boot_log = ""
        while time.time() < deadline:
            boot_log += self.serial()
            self._buf = ""
            self.key("ret")
            self.type(" echo boltvmshellup\n")
            time.sleep(1.2)
            if "boltvmshellup" in self.serial():
                time.sleep(0.4)
                self._buf = boot_log + self.serial()
                return self._buf
        raise AssertionError("never reached a shell prompt\n--- serial tail ---\n"
                             + self.serial()[-2500:])

    def open_app(self, name, probe=True):
        """Open a desktop app from the Start menu, and make sure it opened.

        Eight tests each carried their own copy of

            vm.key("meta_l"); vm.type("Terminal"); vm.key("ret"); sleep(2)

        which types the app's name into a menu that may not be on screen yet.
        Start-menu search filters the grid as the characters arrive, so a
        swallowed first character leaves "erminal" in the box, Enter launches
        whatever that matches -- usually nothing -- and the test then waits out
        its whole timeout for output from an app that was never opened. It
        failed intermittently for months and reproducibly once the menu grew
        enough work to do to widen the window.

        So: let the menu come up before typing into it, and then confirm the
        app is really taking input rather than trusting a sleep. `probe` types
        a marker at the app's prompt and waits for it to come back, which is
        only meaningful for Terminal; pass probe=False for the others, where
        the open is all that can be checked without a screenshot.
        """
        for attempt in range(3):
            self.key("esc")
            time.sleep(0.3)
            self.key("meta_l")
            time.sleep(0.8)
            self.type(name)
            time.sleep(0.5)
            self.key("ret")
            time.sleep(1.8)
            if not probe:
                return True
            marker = "boltvmapp%d" % attempt
            self._buf = ""
            self.type(" echo %s\n" % marker)
            end = time.time() + 4
            while time.time() < end:
                if marker in self.serial():
                    time.sleep(0.3)
                    return True
                time.sleep(0.2)
        raise AssertionError("%r never opened and took input\n--- serial tail ---\n%s"
                             % (name, self.serial()[-1500:]))

    def sign_in(self, user, password, timeout=150):
        """Wait for the desktop's sign-in screen and log in.

        The same four lines were in six tests, including the sleep that has to
        be there: the login screen is painted by the compositor after the
        kernel says it is launching the desktop, so typing at that message is
        typing at nothing.

        The sleep was still a guess, and on a loaded host it was sometimes the
        wrong one -- the credentials went into a screen that was not listening
        yet and the test then failed several steps later, looking like whatever
        it tried next. The compositor now logs the sign-in, so this waits for
        that and types again if it does not come.

        Retrying only helps if the retry starts from an empty form. It did not:
        the first attempt would land half a username in the field, the second
        would append to it, and by the fourth the machine was being offered
        "useruseruser" -- so a slow host did not merely fail once, it could
        never succeed, and every desktop test failed together with "never
        signed in as 'user'".
        """
        self.expect("BoltOS is up. Launching desktop.", timeout=timeout)
        for attempt in range(4):
            time.sleep(4.0 if attempt == 0 else 2.0)
            for _ in range(2):
                for _ in range(48):
                    self.key("backspace")
                self.key("tab")
            self.type(user)
            self.key("tab")
            self.type(password)
            self.key("ret")
            end = time.time() + 8
            while time.time() < end:
                if ("[gui] %s signed in" % user) in self.serial():
                    time.sleep(1.5)
                    return
                if "failed sign-in" in self.serial():
                    raise AssertionError("the desktop refused %r" % user)
                time.sleep(0.3)
        raise AssertionError("never signed in as %r\n--- serial tail ---\n%s"
                             % (user, self.serial()[-1500:]))

    def wait_prompt(self, timeout=60):
        """Block until the shell prints its prompt.

        "BoltShell ready" is printed before the shell reaches its read loop, so
        typing a fixed moment after it is a guess -- and on a loaded host the
        guess is sometimes wrong, which is how a test fails only when the
        machine is busy. Waiting for the prompt is the same thing run() does
        after a command, applied to the first one.
        """
        end = time.time() + timeout
        reprompted = False
        while time.time() < end:
            if re.search(r"(?:^|\n)bolt:[^\r\n>]*>", self.serial()):
                return True
            if (not reprompted and "BoltShell ready." in self.serial() and
                    "[exit] pid=1 code=0" in self.serial()):
                self.key("ret")
                reprompted = True
            time.sleep(0.25)
        raise AssertionError("shell prompt did not arrive:\n" + self.serial()[-3000:])

    def _keyev(self, qcode, down):
        return {"type": "key", "data": {"down": down,
                                        "key": {"type": "qcode", "data": qcode}}}

    def key(self, qcode, shift=False, ctrl=False, alt=False, meta=False, altgr=False):
        """Press and release one key, optionally with modifiers held.

        `ctrl` is what lets a test drive anything that reads control keys --
        the editor's ^S / ^X, a shell interrupt -- which cannot be expressed as
        a character through type(). `meta` is the Super/Win key, which the
        compositor reserves for itself: window snapping, the Start menu and
        the virtual desktops.

        `altgr` is the RIGHT Alt key and is deliberately separate from `alt`,
        because on the machine it is not the same key: on a German, French,
        Spanish or Italian layout it is a third-level shift and the only way
        to type an at-sign. QEMU calls it alt_r.

        There is no way to aim a keystroke at one of several keyboards from
        here. `input-send-event` takes a `device`, but it names a *display*,
        and routing only happens for an input device bound to one through
        multiseat. QEMU picks a single handler for each event instead, and a
        usb-kbd takes that place from the emulated PS/2 controller when it is
        attached -- which is why t_usbhid.py can tell where a keystroke went by
        reading the guest's own USB report counters rather than by aiming."""
        ev = []
        if shift: ev.append(self._keyev("shift", True))
        if ctrl:  ev.append(self._keyev("ctrl", True))
        if alt:   ev.append(self._keyev("alt", True))
        if altgr: ev.append(self._keyev("alt_r", True))
        if meta:  ev.append(self._keyev("meta_l", True))
        ev += [self._keyev(qcode, True), self._keyev(qcode, False)]
        if meta:  ev.append(self._keyev("meta_l", False))
        if altgr: ev.append(self._keyev("alt_r", False))
        if alt:   ev.append(self._keyev("alt", False))
        if ctrl:  ev.append(self._keyev("ctrl", False))
        if shift: ev.append(self._keyev("shift", False))
        self._cmd({"execute": "input-send-event", "arguments": {"events": ev}})
        time.sleep(0.05)

    def type(self, text, delay=0.0):
        for ch in text:
            if ch == "\n":
                self.key("ret")
            elif ch.isupper():
                self.key(ch.lower(), shift=True)
            elif ch in _SH:
                self.key(_SH[ch], shift=True)
            elif ch in _QC:
                self.key(_QC[ch])
            else:
                self.key(ch)
            if delay:
                time.sleep(delay)

    def run(self, line, timeout=90):
        """Type a shell command and block until the prompt comes back.

        Waiting for the prompt instead of sleeping a fixed time is what keeps
        the suite reliable on a busy machine: every fixed sleep is a guess that
        stops being true the moment the host is loaded, and a test that fails
        only under load is worse than no test at all.
        """
        self.clear()
        self.type(line + "\n")
        end = time.time() + timeout
        while time.time() < end:
            tail = self.serial().rstrip()
            if tail.endswith("bolt:/>") or tail.endswith(">"):
                return self.serial()
            time.sleep(0.25)
        return self.serial() + (
            "\n[boltvm: no prompt %ds after %r -- the guest did not respond]\n"
            % (timeout, line))

    def move(self, x, y):
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "rel", "data": {"axis": "x", "value": x - self.pos[0]}},
            {"type": "rel", "data": {"axis": "y", "value": y - self.pos[1]}}]}})
        self.pos = [x, y]
        time.sleep(0.2)

    def nudge(self, dx, dy):
        """A relative mouse movement.

        move() sends absolute coordinates and tracks where it left the pointer.
        This sends a raw delta, which is what a USB boot mouse actually reports
        and what a test driving one has to send to see anything at all."""
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "rel", "data": {"axis": "x", "value": dx}},
            {"type": "rel", "data": {"axis": "y", "value": dy}}]}})
        time.sleep(0.05)

    def click(self, x, y, double=False):
        self.move(x, y)
        for _ in range(2 if double else 1):
            self._cmd({"execute": "input-send-event", "arguments": {"events": [
                {"type": "btn", "data": {"button": "left", "down": True}}]}})
            time.sleep(0.1)
            self._cmd({"execute": "input-send-event", "arguments": {"events": [
                {"type": "btn", "data": {"button": "left", "down": False}}]}})
            time.sleep(0.1)
        time.sleep(0.4)

    def rclick(self, x, y):
        """Right-click. The desktop, the taskbar and several apps put a real
        action on the right button, and a test that can only left-click has to
        reach those the long way round -- or, worse, by double-clicking, which
        is the one gesture a guest at five frames a second cannot reliably
        receive: the compositor samples the buttons once per frame, so the
        second press of a double lands in the same frame as the first and is
        never seen as a separate click."""
        self.move(x, y)
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"button": "right", "down": True}}]}})
        time.sleep(0.1)
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"button": "right", "down": False}}]}})
        time.sleep(0.4)

    def drag(self, x0, y0, x1, y1, steps=6, hold=None):
        """Press at (x0,y0), move to (x1,y1) in steps, release -- unless `hold`
        is given, in which case it is called with the button still down and the
        release happens after it returns. That is the only way to see anything
        the compositor draws *during* a drag, which is where the snap preview
        lives.

        The pointer is relative (PS/2) and the guest clamps it at the panel
        edge, so a drag that ends against an edge leaves self.pos optimistic by
        a pixel or two. Do edge drags last, or re-centre afterwards.
        """
        self.move(x0, y0)
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"button": "left", "down": True}}]}})
        time.sleep(0.15)
        for i in range(1, steps + 1):
            self.move(x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps)
        if hold:
            hold()
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"button": "left", "down": False}}]}})
        time.sleep(0.6)

    def screenshot(self, name):
        path = os.path.join(self.workdir, name)
        self._cmd({"execute": "screendump", "arguments": {"filename": path}})
        time.sleep(0.8)
        return path

    def reset(self):
        """Warm-reset the guest. Disk contents survive, so this is how the
        persistence tests check that a file written before the reset is still
        there afterwards. Needs no_reboot=False (the default)."""
        self.clear()
        self._cmd({"execute": "system_reset"})
        time.sleep(1.0)

    def power_cycle(self):
        """Yank the power: kill QEMU outright and start it again on the same
        disks. Models the unclean shutdown the journal has to survive."""
        if self.proc:
            self.proc.kill()
            self.proc.wait()
        try:
            self.qmp.close()
        except Exception:
            pass
        self._read = 0
        self._buf = ""
        self.port = _free_port()
        for i, v in enumerate(self.args):
            if v.startswith("tcp:127.0.0.1:"):
                self.args[i] = "tcp:127.0.0.1:%d,server,nowait" % self.port
        self.start()
