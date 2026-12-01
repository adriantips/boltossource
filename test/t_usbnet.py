#!/usr/bin/env python3
"""QEMU's usb-net, the only network card: it binds as CDC-ECM, gets a lease and moves 200 KB intact,
then switches to its RNDIS configuration and does it all again.

    python3 test/t_usbnet.py
"""
import http.server, os, re, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

BLOB = os.urandom(200 * 1024)


def fnv1a64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(BLOB)))
        self.end_headers()
        self.wfile.write(BLOB)

    def log_message(self, *a):
        pass


def fetch(vm, port, name, how):
    vm.clear()
    vm.type("download http://10.0.2.2:%d/blob %s\n" % (port, name))
    vm.expect("downloaded", timeout=90)
    time.sleep(0.5)
    vm.clear()
    vm.type("checksum %s\n" % name)
    vm.expect("fnv1a64", timeout=20)
    time.sleep(0.5)
    m = re.search(r"fnv1a64\s+([0-9a-f]+)\s+\S+\s+\((\d+) bytes\)", vm.serial())
    assert m, "%s: no checksum line\n%s" % (how, vm.serial()[-800:])
    got, size = int(m.group(1), 16), int(m.group(2))
    assert size == len(BLOB) and got == fnv1a64(BLOB), \
        "%s: %d bytes, hash %x, want %d / %x" % (how, size, got, len(BLOB), fnv1a64(BLOB))
    print("  ok: %-8s %d KB intact" % (how, size // 1024))


def main():
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 0), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    port = srv.server_address[1]
    try:
        with BoltVM(name="usbnet", net=False, disks=False, usb=["usb-net,netdev=un0"],
                    extra=["-netdev", "user,id=un0", "-vga", "none"]) as vm:
            log = vm.reach_shell(180, "1")
            assert re.search(r"\[usbnet\] slot \d+: .*CDC-ECM", log), \
                "usb-net did not bind as CDC-ECM:\n" + log[-2500:]
            m = re.search(r"\[net\] (eth\d+): ", log)
            assert m, "the adapter never reached the network stack:\n" + log[-2500:]
            eth = m.group(1)
            assert re.search(r"DHCP lease: \d+\.\d+\.\d+\.\d+", log), "no lease over ECM:\n" + log[-2500:]
            print("  ok: usb-net bound as CDC-ECM on %s and got a lease" % eth)
            fetch(vm, port, "blob", "ECM")

            vm.clear()
            vm.type("usb net %s rndis\n" % eth)
            vm.expect("now RNDIS", timeout=30)
            vm.clear()
            vm.type("dhcp\n")
            vm.expect("DHCP lease", timeout=30)
            print("  ok: switched %s to RNDIS and got a lease again" % eth)
            fetch(vm, port, "blob2", "RNDIS")

            vm.clear()
            vm.type("usb net\n")
            vm.expect("RNDIS", timeout=20)
            vm.expect_absent("KERNEL PANIC")
    finally:
        srv.shutdown()
    print("PASS usbnet")
    return 0


if __name__ == "__main__":
    sys.exit(main())
