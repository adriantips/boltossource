"""A small 9P2000 server and client in plain Python, for the namespace test.

The server shares a host directory, the client talks to BoltOS's exportfs.
Neither shares a line with net/9p.c, which is the point.
"""
import os, socket, struct, threading

Tversion, Tauth, Tattach, Rerror = 100, 102, 104, 107
Twalk, Topen, Tcreate, Tread, Twrite = 110, 112, 114, 116, 118
Tclunk, Tremove, Tstat, Twstat, Tflush = 120, 122, 124, 126, 108
DMDIR = 0x80000000
QTDIR = 0x80
NOFID = 0xFFFFFFFF


def pstr(s):
    b = s.encode()
    return struct.pack("<H", len(b)) + b


def gstr(b, o):
    n = struct.unpack_from("<H", b, o)[0]
    return b[o + 2:o + 2 + n].decode("utf-8", "replace"), o + 2 + n


def msg(typ, tag, body):
    return struct.pack("<IBH", 7 + len(body), typ, tag) + body


def recv_exact(s, n):
    out = b""
    while len(out) < n:
        c = s.recv(n - len(out))
        if not c:
            raise EOFError
        out += c
    return out


def recv_msg(s):
    size = struct.unpack("<I", recv_exact(s, 4))[0]
    body = recv_exact(s, size - 4)
    typ, tag = struct.unpack_from("<BH", body, 0)
    return typ, tag, body[3:]


def parse_stat(b, o):
    size = struct.unpack_from("<H", b, o)[0]
    end = o + 2 + size
    o += 2 + 2 + 4
    qtype = b[o]
    o += 13
    mode, atime, mtime, length = struct.unpack_from("<IIIQ", b, o)
    o += 20
    name, o = gstr(b, o)
    return {"name": name, "mode": mode, "length": length, "dir": bool(qtype & QTDIR)}, end


# --- server ------------------------------------------------------------

class Server:
    """Serves `root` on 127.0.0.1:port, one thread per connection."""

    def __init__(self, root, port=0):
        self.root = os.path.realpath(root)
        self.sock = socket.socket()
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", port))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.log = []
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self._conn, args=(c,), daemon=True).start()

    def close(self):
        self.sock.close()

    def _qid(self, path):
        st = os.stat(path)
        isdir = os.path.isdir(path)
        return struct.pack("<BIQ", QTDIR if isdir else 0, int(st.st_mtime) & 0xFFFFFFFF,
                           st.st_ino & 0xFFFFFFFFFFFFFFFF)

    def _stat(self, path):
        st = os.stat(path)
        isdir = os.path.isdir(path)
        name = "/" if path == self.root else os.path.basename(path)
        mode = (DMDIR | 0o755) if isdir else 0o644
        body = (struct.pack("<HI", 0, 0) + self._qid(path) +
                struct.pack("<IIIQ", mode, int(st.st_atime), int(st.st_mtime),
                            0 if isdir else st.st_size) +
                pstr(name) + pstr("bolt") + pstr("bolt") + pstr("bolt"))
        return struct.pack("<H", len(body)) + body

    def _inside(self, path):
        p = os.path.realpath(path)
        return p == self.root or p.startswith(self.root + os.sep)

    def _conn(self, c):
        fids, msize = {}, 8192
        try:
            while True:
                typ, tag, b = recv_msg(c)
                try:
                    reply = self._handle(typ, b, fids)
                    if typ == Tversion:
                        msize = min(struct.unpack_from("<I", b, 0)[0], 8192)
                        reply = struct.pack("<I", msize) + pstr("9P2000")
                    c.sendall(msg(typ + 1, tag, reply))
                except Exception as e:      # every failure is an Rerror
                    c.sendall(msg(Rerror, tag, pstr(str(e) or "error")))
        except (EOFError, OSError):
            pass
        finally:
            c.close()

    def _handle(self, typ, b, fids):
        self.log.append(typ)
        if typ == Tversion:
            return b""
        if typ == Tauth:
            raise Exception("no authentication needed")
        if typ == Tattach:
            fid = struct.unpack_from("<I", b, 0)[0]
            fids[fid] = {"path": self.root, "fh": None}
            return self._qid(self.root)
        if typ == Tflush:
            return b""
        fid = struct.unpack_from("<I", b, 0)[0]
        if fid not in fids:
            raise Exception("unknown fid")
        f = fids[fid]
        if typ == Twalk:
            newfid, n = struct.unpack_from("<IH", b, 4)
            o, path, qids = 10, f["path"], []
            for _ in range(n):
                name, o = gstr(b, o)
                nxt = os.path.dirname(path) if name == ".." else os.path.join(path, name)
                if not self._inside(nxt) or not os.path.exists(nxt):
                    break
                path = nxt
                qids.append(self._qid(path))
            if n and not qids:
                raise Exception("file does not exist")
            if len(qids) == n:
                fids[newfid] = {"path": path, "fh": None}
            return struct.pack("<H", len(qids)) + b"".join(qids)
        if typ == Topen:
            mode = b[4]
            if mode & 0x10 and os.path.isfile(f["path"]):
                open(f["path"], "w").close()
            return self._qid(f["path"]) + struct.pack("<I", 0)
        if typ == Tcreate:
            name, o = gstr(b, 4)
            perm = struct.unpack_from("<I", b, o)[0]
            path = os.path.join(f["path"], name)
            if perm & DMDIR:
                os.mkdir(path)
            else:
                open(path, "w").close()
            f["path"] = path
            return self._qid(path) + struct.pack("<I", 0)
        if typ == Tread:
            off, count = struct.unpack_from("<QI", b, 4)
            if os.path.isdir(f["path"]):
                data = b"".join(self._stat(os.path.join(f["path"], n))
                                for n in sorted(os.listdir(f["path"])))
                chunk = b""
                o = off
                while o < len(data):
                    sz = struct.unpack_from("<H", data, o)[0] + 2
                    if len(chunk) + sz > count:
                        break
                    chunk += data[o:o + sz]
                    o += sz
            else:
                with open(f["path"], "rb") as fh:
                    fh.seek(off)
                    chunk = fh.read(count)
            return struct.pack("<I", len(chunk)) + chunk
        if typ == Twrite:
            off, count = struct.unpack_from("<QI", b, 4)
            data = b[16:16 + count]
            with open(f["path"], "r+b") as fh:
                fh.seek(off)
                fh.write(data)
            return struct.pack("<I", len(data))
        if typ == Tclunk:
            del fids[fid]
            return b""
        if typ == Tremove:
            del fids[fid]
            if os.path.isdir(f["path"]):
                os.rmdir(f["path"])
            else:
                os.remove(f["path"])
            return b""
        if typ == Tstat:
            return self._stat(f["path"])
        if typ == Twstat:
            st = b[4 + 2:]
            o = 2 + 2 + 4 + 13 + 12
            length = struct.unpack_from("<Q", st, o)[0]
            name, _ = gstr(st, o + 8)
            if length != 0xFFFFFFFFFFFFFFFF and os.path.isfile(f["path"]):
                os.truncate(f["path"], length)
            if name and name != os.path.basename(f["path"]):
                nxt = os.path.join(os.path.dirname(f["path"]), name)
                os.rename(f["path"], nxt)
                f["path"] = nxt
            return b""
        raise Exception("not supported")


# --- client ------------------------------------------------------------

class Error(Exception):
    pass


class Client:
    def __init__(self, host, port, timeout=30):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.tag = 0
        self.nextfid = 1
        r = self.rpc(Tversion, struct.pack("<I", 8192) + pstr("9P2000"))
        self.msize = struct.unpack_from("<I", r, 0)[0]
        gstr(r, 4)
        self.root = self.fid()
        self.rpc(Tattach, struct.pack("<II", self.root, NOFID) + pstr("bolt") + pstr(""))

    def fid(self):
        self.nextfid += 1
        return self.nextfid

    def rpc(self, typ, body):
        self.tag = (self.tag + 1) & 0x7FFF
        self.s.sendall(msg(typ, self.tag, body))
        rt, rtag, r = recv_msg(self.s)
        if rt == Rerror:
            raise Error(gstr(r, 0)[0])
        if rt != typ + 1 or rtag != self.tag:
            raise Error("bad reply %d" % rt)
        return r

    def walk(self, path):
        names = [p for p in path.split("/") if p]
        f = self.fid()
        r = self.rpc(Twalk, struct.pack("<IIH", self.root, f, len(names)) + b"".join(pstr(n) for n in names))
        if struct.unpack_from("<H", r, 0)[0] != len(names):
            raise Error("%s: not found" % path)
        return f

    def open(self, path, mode=0):
        f = self.walk(path)
        self.rpc(Topen, struct.pack("<IB", f, mode))
        return f

    def read(self, f, off, count=4096):
        r = self.rpc(Tread, struct.pack("<IQI", f, off, count))
        n = struct.unpack_from("<I", r, 0)[0]
        return r[4:4 + n]

    def write(self, f, off, data):
        r = self.rpc(Twrite, struct.pack("<IQI", f, off, len(data)) + data)
        return struct.unpack_from("<I", r, 0)[0]

    def clunk(self, f):
        self.rpc(Tclunk, struct.pack("<I", f))

    def readall(self, path):
        f = self.open(path)
        out, off = b"", 0
        while True:
            c = self.read(f, off)
            if not c:
                break
            out += c
            off += len(c)
        self.clunk(f)
        return out

    def listdir(self, path):
        data = self.readall(path)
        names, o = [], 0
        while o < len(data):
            st, o = parse_stat(data, o)
            names.append(st["name"] + ("/" if st["dir"] else ""))
        return names

    def create(self, dirpath, name, data):
        f = self.walk(dirpath)
        self.rpc(Tcreate, struct.pack("<I", f) + pstr(name) + struct.pack("<IB", 0o644, 1))
        self.write(f, 0, data)
        self.clunk(f)

    def close(self):
        self.s.close()
