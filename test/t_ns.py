#!/usr/bin/env python3
"""Plan 9 namespaces: bind, unions, /net as files, 9P both ways, private logins."""
import os, re, shutil, socket, subprocess, sys, tempfile, threading, time
import http.server, functools
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "host"))
from boltvm import BoltVM, _free_port
from t_ssh import ssh
import ninep

HEADLESS = ["-vga", "none"]
SSH_PORT, EXPORT_PORT = 2222, 5640


def check(cond, what, out=""):
    if not cond:
        raise AssertionError("%s\n--- serial ---\n%s" % (what, out[-2500:]))
    print("  ok: " + what)


def http_server(root):
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass
    h = functools.partial(Quiet, directory=root)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), h)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def main():
    share = tempfile.mkdtemp()
    with open(os.path.join(share, "hello.txt"), "w") as fh:
        fh.write("hello from the host\n")
    os.mkdir(os.path.join(share, "docs"))
    p9 = ninep.Server(share)
    web = http_server(share)
    webport = web.server_address[1]
    sshport, exportport = _free_port(), _free_port()

    with BoltVM(name="ns", extra=HEADLESS,
                hostfwd=[(sshport, SSH_PORT), (exportport, EXPORT_PORT)]) as vm:
        vm.reach_shell(180, "1")

        out = vm.run("ns")
        check("bind -a '#I' /net" in out and "'#s' /srv" in out and "'#f' /dev" in out,
              "boot namespace: '#I' on /net, '#s' on /srv, '#f' on /dev", out)
        out = vm.run("ls /net")
        check("cs" in out and "tcp/" in out, "ls /net shows cs and tcp/", out)

        vm.run("mkdir /ta /tb")
        vm.run("write /ta/x one")
        vm.run("write /tb/y two")
        out = vm.run("bind -a /tb /ta")
        out = vm.run("ls /ta")
        check(" x" in out and " y" in out, "bind -a makes a union: ls lists both", out)
        out = vm.run("cat /ta/y")
        check("two" in out, "a file from the second member reads through the union", out)
        vm.run("unmount /ta")
        out = vm.run("ls /ta")
        check(" x" in out and " y" not in out, "unmount takes it away again", out)

        out = vm.run("dial tcp!10.0.2.2!%d 'GET /hello.txt HTTP/1.0\\r\\n\\r\\n'" % webport, timeout=60)
        check("200" in out and "hello from the host" in out,
              "dial: an HTTP GET made only of /net file reads and writes", out)

        vm.run("mkdir /n/mac")
        out = vm.run("mount tcp!10.0.2.2!%d /n/mac" % p9.port, timeout=60)
        check("mount:" not in out, "mount a 9P server from the host", out)
        out = vm.run("ls /n/mac")
        check("hello.txt" in out and "docs/" in out, "ls of the mounted directory", out)
        out = vm.run("cat /n/mac/hello.txt")
        check("hello from the host" in out, "cat reads a file over 9P", out)
        vm.run("write /n/mac/docs/from-bolt.txt bolt-wrote-this")
        made = os.path.join(share, "docs", "from-bolt.txt")
        got = open(made).read() if os.path.exists(made) else ""
        check(got.strip() == "bolt-wrote-this", "a write lands in the host's directory", got)
        out = vm.run("ns")
        check("mount tcp!10.0.2.2!%d /n/mac" % p9.port in out, "ns lists the mount", out)

        out = vm.run("srv tcp!10.0.2.2!%d mac" % p9.port, timeout=60)
        check("posted /srv/mac" in out, "srv posts a connection", out)
        vm.run("mkdir /n/again")
        vm.run("mount /srv/mac /n/again")
        out = vm.run("cat /n/again/hello.txt")
        check("hello from the host" in out, "mount /srv/mac shares the posted connection", out)

        # exportfs the other way round: a Python 9P client reads BoltOS
        vm.clear()
        vm.type("exportfs -p %d /\n" % EXPORT_PORT)
        vm.expect("exportfs: serving", timeout=20)
        time.sleep(0.5)
        c = ninep.Client("127.0.0.1", exportport)
        names = c.listdir("/")
        check("net/" in names and "ta/" in names, "a foreign 9P client lists BoltOS's root", str(names))
        x = c.readall("ta/x")
        check(x.strip() == b"one", "and reads a file", repr(x))
        c.create("/tb", "z", b"from python")
        # the import trick: dial out through BoltOS's /net over 9P
        clone = c.open("net/tcp/clone", 2)
        conv = c.read(clone, 0).decode().strip()
        c.write(clone, 0, ("connect 10.0.2.2!%d" % webport).encode())
        data = c.open("net/tcp/%s/data" % conv, 2)
        c.write(data, 0, b"GET /hello.txt HTTP/1.0\r\n\r\n")
        reply = b""
        for _ in range(20):
            chunk = c.read(data, len(reply))
            if not chunk:
                break
            reply += chunk
        c.clunk(data)
        c.clunk(clone)
        c.close()
        check(b"hello from the host" in reply,
              "a remote client dials through BoltOS's /net over 9P", reply.decode("latin-1"))
        vm.key("q")
        vm.expect("exportfs: stopped", timeout=20)
        out = vm.run("cat /tb/z")
        check("from python" in out, "the file the client created is there", out)

        # each ssh login gets its own copy of the namespace
        vm.clear()
        vm.type("sshd %d\n" % SSH_PORT)
        vm.expect("listening on", timeout=25)
        time.sleep(1.0)
        r = ssh(sshport, "root", "root", "bind -a /tb /ta; ls /ta")
        check(" y" in r.stdout and " x" in r.stdout, "a bind inside one ssh login works", r.stdout + r.stderr)
        r = ssh(sshport, "root", "root", "ls /ta")
        check(" x" in r.stdout and " y" not in r.stdout, "the next login doesn't see it", r.stdout)
        vm.key("q")
        vm.expect("stopped after", timeout=20)
        out = vm.run("ls /ta")
        check(" y" not in out, "nor does the console", out)

        # rfork m is a sandbox, rfork N an empty namespace
        out = vm.run("rfork nm")
        out = vm.run("bind '#I' /n/mac")
        check("RFNOMNT" in out, "after rfork m a device bind is refused", out)
        out = vm.run("mount tcp!10.0.2.2!%d /ta" % p9.port)
        check("no more mounts" in out, "and so is a mount", out)
        out = vm.run("rfork N")
        out = vm.run("ns")
        check("nothing bound" in out, "rfork N starts from nothing", out)
        out = vm.run("ls /net")
        check("tcp/" not in out, "so /net is just an empty directory there", out)

    # '#f' needs a screen: safe mode keeps one and still gives a shell
    with BoltVM(name="nsfb", net=False) as vm:
        vm.reach_shell(180, "2")
        out = vm.run("cat /dev/fbctl")
        m = re.search(r"(\d+) (\d+) 32 x8r8g8b8", out)
        check(m and int(m.group(1)) > 0, "/dev/fbctl reports the screen size", out)
        vm.run("cp /dev/screen.png /shot.png")
        out = vm.run("ls -l /shot.png")
        m = re.search(r"([\d.]+)\s*([KM])", out)
        check(m is not None, "/dev/screen.png copies out as a real PNG", out)

    p9.close()
    web.shutdown()
    shutil.rmtree(share, ignore_errors=True)
    print("PASS ns: bind, unions, /net, 9P both ways, private namespaces")
    return 0


if __name__ == "__main__":
    sys.exit(main())
