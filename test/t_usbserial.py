#!/usr/bin/env python3
"""QEMU's usb-serial (an FTDI FT232) wired to a socket here: text both ways, then 4 KB of
random bytes echoed straight back by the guest.

    python3 test/t_usbserial.py
"""
import os, re, socket, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, _free_port


def recv_until(sock, want, timeout):
    got = b""
    end = time.time() + timeout
    while time.time() < end and want not in got:
        sock.settimeout(max(0.05, end - time.time()))
        try:
            chunk = sock.recv(4096)
        except socket.timeout:
            break
        if not chunk:
            break
        got += chunk
    return got


def main():
    port = _free_port()
    with BoltVM(name="usbserial", net=False, disks=False,
                usb=["usb-serial,chardev=ser0,always-plugged=on"],
                extra=["-chardev", "socket,id=ser0,host=127.0.0.1,port=%d,server=on,wait=off" % port,
                       "-vga", "none"]) as vm:
        host = socket.create_connection(("127.0.0.1", port), timeout=10)
        log = vm.reach_shell(180, "2")
        assert re.search(r"\[usbserial\] ttyUSB0: .*FTDI", log), "usb-serial did not bind:\n" + log[-2500:]
        print("  ok: usb-serial bound as ttyUSB0 (FTDI)")

        text = b"hello from the host 0123456789\n"
        host.sendall(text)
        time.sleep(0.5)
        out = vm.run("usb serial read ttyUSB0 1000")
        m = re.search(r"ttyUSB0: (\d+) bytes: (.*)", out)
        assert m and m.group(2).strip() == "hello from the host 0123456789\\x0a", \
            "host -> guest came out wrong:\n" + out[-800:]
        print("  ok: host -> guest, %s bytes" % m.group(1))

        vm.clear()
        vm.type("usb serial write ttyUSB0 boltos says hi\n")
        got = recv_until(host, b"boltos says hi\n", 20)
        assert got.endswith(b"boltos says hi\n"), "guest -> host came out wrong: %r" % got
        print("  ok: guest -> host, %d bytes" % len(got))

        blob = os.urandom(4096)
        vm.clear()
        vm.type("usb serial echo ttyUSB0 12\n")
        vm.expect("echoing for", timeout=20)
        back = b""
        for i in range(0, len(blob), 256):
            host.sendall(blob[i:i + 256])
            back += recv_until(host, b"\0" * 9999, 0.05)
        back += recv_until(host, blob[-16:], 15)
        while len(back) < len(blob):
            more = recv_until(host, b"\0" * 9999, 1.0)
            if not more:
                break
            back += more
        assert back == blob, "echo: sent %d bytes, got %d back, first difference at %s" % (
            len(blob), len(back), next((i for i, (a, b) in enumerate(zip(blob, back)) if a != b), min(len(blob), len(back))))
        vm.expect("echoed 4096 bytes", timeout=30)
        print("  ok: 4096 random bytes round-tripped intact")

        out = vm.run("usb")
        assert "serial: ttyUSB0" in out, out[-800:]
        vm.expect_absent("KERNEL PANIC")
        host.close()
    print("PASS usbserial")
    return 0


if __name__ == "__main__":
    sys.exit(main())
