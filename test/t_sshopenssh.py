#!/usr/bin/env python3
"""BoltOS's ssh client logs in to a stock OpenSSH sshd on the host.

sshd runs unprivileged on 127.0.0.1, so only key logins work (no PAM), and
QEMU's user network takes the guest to it at 10.0.2.2. Each round restarts
sshd with one host key type or cipher set, so every path gets used once."""
import getpass, os, re, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, _free_port

HEADLESS = ["-vga", "none"]

ROUNDS = [
    ("ed25519 host key, default ciphers", ["HostKeyAlgorithms=ssh-ed25519"]),
    ("ecdsa host key", ["HostKeyAlgorithms=ecdsa-sha2-nistp256"]),
    ("rsa-sha2-512 host key", ["HostKeyAlgorithms=rsa-sha2-512"]),
    ("rsa-sha2-256 host key", ["HostKeyAlgorithms=rsa-sha2-256"]),
    ("aes256-gcm", ["Ciphers=aes256-gcm@openssh.com"]),
    ("aes128-ctr + hmac-sha2-256-etm", ["Ciphers=aes128-ctr", "MACs=hmac-sha2-256-etm@openssh.com"]),
    ("aes256-ctr + hmac-sha2-256", ["Ciphers=aes256-ctr", "MACs=hmac-sha2-256"]),
    ("ssh-audit hardening", ["Ciphers=aes256-gcm@openssh.com,aes128-gcm@openssh.com,aes256-ctr,aes128-ctr",
                             "MACs=hmac-sha2-256-etm@openssh.com,hmac-sha2-512-etm@openssh.com",
                             "KexAlgorithms=curve25519-sha256,curve25519-sha256@libssh.org"]),
]


def find_sshd():
    for c in ("/usr/sbin/sshd", "/usr/local/sbin/sshd", shutil.which("sshd") or ""):
        if c and os.path.exists(c):
            return c
    return None


class Sshd:
    def __init__(self, sshd, d, port):
        self.sshd, self.d, self.port, self.p = sshd, d, port, None
        for t, extra in (("ed25519", []), ("ecdsa", ["-b", "256"]), ("rsa", ["-b", "3072"])):
            subprocess.run(["ssh-keygen", "-q", "-t", t, "-N", "", "-f", os.path.join(d, "hk_" + t)] + extra,
                           check=True)
        self.auth = os.path.join(d, "authorized_keys")
        open(self.auth, "w").close()
        with open(os.path.join(d, "sshd_config"), "w") as f:
            f.write("Port %d\nListenAddress 127.0.0.1\n" % port)
            for t in ("ed25519", "ecdsa", "rsa"):
                f.write("HostKey %s\n" % os.path.join(d, "hk_" + t))
            f.write("PidFile %s\nAuthorizedKeysFile %s\nUsePAM no\nStrictModes no\n"
                    "PasswordAuthentication no\nKbdInteractiveAuthentication no\n"
                    % (os.path.join(d, "sshd.pid"), self.auth))

    def start(self, opts):
        self.stop()
        args = [self.sshd, "-D", "-e", "-f", os.path.join(self.d, "sshd_config")]
        for o in opts:
            args += ["-o", o]
        self.log = open(os.path.join(self.d, "sshd.log"), "w")
        self.p = subprocess.Popen(args, stdout=self.log, stderr=subprocess.STDOUT)
        time.sleep(0.8)
        if self.p.poll() is not None:
            raise RuntimeError("sshd did not start:\n" + open(self.log.name).read())

    def stop(self):
        if self.p and self.p.poll() is None:
            self.p.terminate()
            self.p.wait(10)
        self.p = None

    def tail(self):
        return open(os.path.join(self.d, "sshd.log")).read()[-1500:]


def main():
    sshd = find_sshd()
    if not sshd or not shutil.which("ssh-keygen"):
        print("SKIP sshopenssh: no OpenSSH server on this host")
        return 0
    port = _free_port()
    me = getpass.getuser()
    d = tempfile.mkdtemp(prefix="boltssh")
    srv = Sshd(sshd, d, port)
    try:
        with BoltVM(name="sshossh", extra=HEADLESS) as vm:
            vm.reach_shell(180, "1")
            out = vm.run("ssh-keygen", timeout=60)
            m = re.search(r"(ssh-ed25519 [A-Za-z0-9+/=]+ \S+)", out)
            assert m, "ssh-keygen printed no public key:\n" + out[-800:]
            with open(srv.auth, "w") as f:
                f.write(m.group(1) + "\n")

            for name, opts in ROUNDS:
                srv.start(opts)
                vm.run("sshkey forget [10.0.2.2]:%d" % port, timeout=20)
                out = vm.run("ssh -p %d %s@10.0.2.2 'echo OPENSSH_OK_$((6*7)); uname -s'" % (port, me),
                             timeout=120)
                if "OPENSSH_OK_42" not in out:
                    raise AssertionError("%s: no login\n--- BoltOS ---\n%s\n--- sshd ---\n%s"
                                         % (name, out[-1200:], srv.tail()))
                print("  ok  %s" % name)

            # a key the server doesn't know: refused cleanly, no hang
            with open(srv.auth, "w") as f:
                f.write("")
            srv.start([])
            out = vm.run("ssh -p %d %s@10.0.2.2 echo SHOULD_NOT" % (port, me), timeout=120)
            assert "SHOULD_NOT" not in out.split("echo SHOULD_NOT")[-1], "logged in without a key"
            assert "only takes publickey" in out, "refusal not explained:\n" + out[-600:]
            print("  ok  unknown key refused")
    finally:
        srv.stop()
        shutil.rmtree(d, ignore_errors=True)
    print("PASS sshopenssh: BoltOS logs in to OpenSSH with every host key type and cipher")
    return 0


if __name__ == "__main__":
    sys.exit(main())
