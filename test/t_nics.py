#!/usr/bin/env python3
"""Every NIC QEMU can fake: it binds, gets a lease, and moves 200 KB intact.

    python3 test/t_nics.py [model ...]
"""
import http.server, os, re, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM

MODELS = [("e1000", "e1000"), ("e1000-82544gc", "e1000"), ("e1000-82545em", "e1000"),
          ("e1000e", "e1000e"), ("igb", "igb"), ("rtl8139", "rtl8139"), ("pcnet", "pcnet"),
          ("ne2k_pci", "ne2k"), ("virtio-net-pci", "virtio-net")]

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


def run(model, driver, port):
    with BoltVM(name="nic-" + model, nic=model, disks=False, extra=["-vga", "none"]) as vm:
        log = vm.reach_shell(180, "1")
        assert "[%s]" % driver in log, "%s: driver %s never bound\n%s" % (model, driver, log[-1500:])
        assert re.search(r"DHCP lease: \d+\.\d+\.\d+\.\d+", log), "%s: no lease\n%s" % (model, log[-1500:])
        vm.clear()
        vm.type("download http://10.0.2.2:%d/blob blob\n" % port)
        vm.expect("downloaded", timeout=60)
        time.sleep(0.5)
        vm.clear()
        vm.type("checksum blob\n")
        vm.expect("fnv1a64", timeout=20)
        time.sleep(0.5)
        m = re.search(r"fnv1a64\s+([0-9a-f]+)\s+\S+\s+\((\d+) bytes\)", vm.serial())
        assert m, "%s: no checksum line\n%s" % (model, vm.serial()[-800:])
        got, size = int(m.group(1), 16), int(m.group(2))
        assert size == len(BLOB) and got == fnv1a64(BLOB), \
            "%s: %d bytes, hash %x, want %d / %x" % (model, size, got, len(BLOB), fnv1a64(BLOB))
        vm.expect_absent("KERNEL PANIC")
        print("  ok: %-15s %-10s lease + %d KB intact" % (model, driver, size // 1024))


def main():
    want = sys.argv[1:]
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 0), Handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        for model, driver in MODELS:
            if not want or model in want:
                run(model, driver, srv.server_address[1])
    finally:
        srv.shutdown()
    print("PASS nics")
    return 0


if __name__ == "__main__":
    sys.exit(main())
