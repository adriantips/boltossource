#!/usr/bin/env python3
# Packs pci.ids + usb.ids into one deflated blob that kernel/devids.c reads.
# usage: mkids.py OUT.bin [--usb-only] [--pci pci.ids] [--usb usb.ids]
import struct, sys, zlib

def parse(path, want_classes):
    vendors, classes = [], []
    cur = None
    section = "ids"
    cls = sub = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            tabs = len(line) - len(line.lstrip("\t"))
            body = line.lstrip("\t")
            if tabs == 0:
                if line.startswith("C "):
                    section = "class"
                    code, name = body[2:].split(None, 1)
                    cls, sub = int(code, 16), None
                    classes.append((cls, 0xFF, 0xFF, name.strip()))
                    continue
                head = body.split(None, 1)[0]
                if len(head) == 4 and all(c in "0123456789abcdef" for c in head) and section == "ids":
                    vid, name = body.split(None, 1)
                    cur = [int(vid, 16), name.strip(), []]
                    vendors.append(cur)
                else:
                    section = "other"
                continue
            if section == "ids" and tabs == 1 and cur:
                did, name = body.split(None, 1)
                cur[2].append((int(did, 16), name.strip()))
            elif section == "class" and want_classes:
                code, name = body.split(None, 1)
                if tabs == 1:
                    sub = int(code, 16)
                    classes.append((cls, sub, 0xFF, name.strip()))
                elif tabs == 2 and sub is not None:
                    classes.append((cls, sub, int(code, 16), name.strip()))
    vendors.sort(key=lambda v: v[0])
    for v in vendors:
        v[2].sort()
    classes.sort()
    return vendors, classes

class Pool:
    def __init__(self):
        self.buf, self.seen = bytearray(), {}
    def add(self, s):
        if s not in self.seen:
            self.seen[s] = len(self.buf)
            self.buf += s.encode("utf-8", "replace") + b"\0"
        return self.seen[s]

def pack_db(vendors, classes, pool):
    vtab, dtab = bytearray(), bytearray()
    ndev = 0
    for vid, name, devs in vendors:
        vtab += struct.pack("<HHII", vid, 0, pool.add(name), ndev)
        for did, dname in devs:
            dtab += struct.pack("<HHI", did, 0, pool.add(dname))
            ndev += 1
    vtab += struct.pack("<HHII", 0xFFFF, 0, 0, ndev)
    ctab = bytearray()
    for c, s, p, name in classes:
        ctab += struct.pack("<BBBBI", c, s, p, 0, pool.add(name))
    return vtab, len(vendors), dtab, ndev, ctab, len(classes)

def main():
    args = sys.argv[1:]
    out = args[0]
    usb_only = "--usb-only" in args
    pci_path = args[args.index("--pci") + 1] if "--pci" in args else "pci.ids"
    usb_path = args[args.index("--usb") + 1] if "--usb" in args else "usb.ids"
    pool = Pool()
    dbs = []
    pv, pc = ([], []) if usb_only else parse(pci_path, True)
    uv, uc = parse(usb_path, True)
    for v, c in ((pv, pc), (uv, uc)):
        dbs.append(pack_db(v, c, pool))
    # header: magic, then per db: vend off/count, dev off/count, class off/count; then strings off
    hdr_len = 8 + 2 * 24 + 8
    body = bytearray()
    fields = []
    for vtab, nv, dtab, nd, ctab, nc in dbs:
        for tab, n in ((vtab, nv), (dtab, nd), (ctab, nc)):
            fields += [hdr_len + len(body), n]
            body += tab
    strings_off = hdr_len + len(body)
    body += pool.buf
    raw = b"BIDS" + struct.pack("<I", 1) + struct.pack("<12I", *fields) + struct.pack("<II", strings_off, len(pool.buf)) + body
    comp = zlib.compressobj(9, zlib.DEFLATED, -15)
    packed = comp.compress(raw) + comp.flush()
    with open(out, "wb") as f:
        f.write(struct.pack("<I", len(raw)) + packed)
    nvp, ndp = dbs[0][1], dbs[0][3]
    nvu, ndu = dbs[1][1], dbs[1][3]
    print(f"      ids: {nvp} PCI vendors, {ndp} PCI devices, {nvu} USB vendors, {ndu} USB products, "
          f"{len(raw) // 1024} KB -> {len(packed) // 1024} KB")

if __name__ == "__main__":
    main()
