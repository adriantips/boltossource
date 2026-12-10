#!/usr/bin/env python3
"""SSH: a real OpenSSH client logs in to BoltOS and runs commands."""
import os, re, shutil, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, _free_port

HEADLESS = ["-vga", "none"]
GUEST_PORT = 2222


def reach_shell(vm, timeout=180):
    """Normal boot (entry 1), no framebuffer: a serial shell with the network up.

    Safe mode has a serial shell but skips network bring-up, and a normal boot
    puts the desktop on the screen instead of a shell. `-vga none` gives both
    at once: with no framebuffer the kernel falls back to the serial shell,
    with the network up.
    """
    return vm.reach_shell(timeout, "1")


def wait_prompt(vm, timeout=30):
    end = time.time() + timeout
    while time.time() < end:
        if vm.serial().rstrip().endswith("bolt:/>"):
            return True
        time.sleep(0.3)
    return False


def run(vm, line, timeout=30):
    vm.clear()
    vm.type(line + "\n")
    wait_prompt(vm, timeout)
    return vm.serial()


def askpass_env(password):
    """OpenSSH reads a password from the terminal, never from stdin. SSH_ASKPASS
    with SSH_ASKPASS_REQUIRE=force is the supported way to hand it one without a
    terminal, and is how this test types the password."""
    d = tempfile.mkdtemp()
    script = os.path.join(d, "askpass.sh")
    with open(script, "w", newline="\n") as fh:
        fh.write("#!/bin/sh\necho %s\n" % password)
    os.chmod(script, 0o755)
    env = dict(os.environ)
    env["SSH_ASKPASS"] = script
    env["SSH_ASKPASS_REQUIRE"] = "force"
    env["DISPLAY"] = ":0"
    return env


def ssh(port, user, password, command, timeout=90, extra=None):
    args = ["ssh", "-p", str(port),
            "-o", "StrictHostKeyChecking=no",
            "-o", "UserKnownHostsFile=/dev/null",
            "-o", "PreferredAuthentications=password",
            "-o", "PubkeyAuthentication=no",
            "-o", "NumberOfPasswordPrompts=1",
            "-o", "ConnectTimeout=20",
            "-o", "LogLevel=ERROR"] + (extra or [])
    args += ["%s@127.0.0.1" % user, command]
    return subprocess.run(args, capture_output=True, text=True,
                          timeout=timeout, env=askpass_env(password))


def main():
    if not shutil.which("ssh"):
        print("SKIP ssh: no OpenSSH client on this host")
        return 0

    hostport = _free_port()
    with BoltVM(name="ssh", extra=HEADLESS,
                hostfwd=[(hostport, GUEST_PORT)]) as vm:
        reach_shell(vm)

        out = run(vm, "sshkey")
        m = re.search(r"(SHA256:[A-Za-z0-9+/]+)", out)
        assert m, "sshkey printed no fingerprint:\n" + out
        fingerprint = m.group(1)
        print("  ok: host key generated and stored (%s)" % fingerprint[:24] + "...")

        again = run(vm, "sshkey")
        assert fingerprint in again, "the host key changed between calls"

        print("  ok: the host key is stable across calls")

        vm.clear()
        vm.type("sshd %d\n" % GUEST_PORT)
        vm.expect("listening on", timeout=25)
        time.sleep(1.0)

        r = subprocess.run(
            ["ssh", "-p", str(hostport), "-o", "StrictHostKeyChecking=no",
             "-o", "UserKnownHostsFile=/dev/null", "-o", "ConnectTimeout=20",
             "-o", "BatchMode=yes", "-v", "root@127.0.0.1", "true"],
            capture_output=True, text=True, timeout=60)
        assert fingerprint in r.stderr, \
            "client saw a different host key:\n" + r.stderr[-1200:]
        print("  ok: the client sees exactly that fingerprint")

        r = ssh(hostport, "root", "root", "echo REMOTE_OK; whoami")
        assert "REMOTE_OK" in r.stdout, \
            "command output did not come back (rc=%d)\n%s\n%s" % (r.returncode, r.stdout, r.stderr)
        assert "root" in r.stdout, "whoami did not report the logged-in user:\n" + r.stdout
        assert r.returncode == 0, \
            "exit status was %d, not 0 -- the channel closed without one" % r.returncode
        print("  ok: password login, real shell output, exit status 0")

        r = ssh(hostport, "root", "root", "write /ssh-made-this hello-over-ssh")
        assert r.returncode == 0, "write over ssh failed: " + r.stderr[-300:]

        # key login: an ed25519 key from this host in root's authorized_keys
        kd = tempfile.mkdtemp()
        key = os.path.join(kd, "id_ed25519")
        subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", key], check=True)
        pub = open(key + ".pub").read().split()
        r = ssh(hostport, "root", "root", 'mkdir .ssh; write .ssh/authorized_keys "%s %s"' % (pub[0], pub[1]))
        assert r.returncode == 0, "could not write authorized_keys: " + r.stderr[-300:]
        r = subprocess.run(
            ["ssh", "-p", str(hostport), "-i", key, "-o", "IdentitiesOnly=yes",
             "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
             "-o", "PreferredAuthentications=publickey", "-o", "BatchMode=yes",
             "-o", "ConnectTimeout=20", "-o", "LogLevel=ERROR",
             "root@127.0.0.1", "echo KEY_OK"], capture_output=True, text=True, timeout=90)
        assert "KEY_OK" in r.stdout, "ed25519 key login failed:\n" + r.stderr[-800:]
        print("  ok: ed25519 key login from ~/.ssh/authorized_keys")

        r = ssh(hostport, "root", "definitely-not-the-password", "echo NOPE", timeout=60)
        assert "NOPE" not in r.stdout, "a wrong password was accepted"
        assert r.returncode != 0
        print("  ok: a wrong password is refused")

        vm.key("q")
        stopped = False
        for _ in range(15):
            time.sleep(1.0)
            if "stopped after" in vm.serial():
                stopped = True
                break
        assert stopped, "sshd did not stop on a keypress " + vm.serial()[-1000:]
        print("  ok: the server stops on a keypress")

        out = run(vm, "cat /ssh-made-this")
        assert "hello-over-ssh" in out, "a file written over SSH is not on the console " + out
        print("  ok: an SSH session acts on the same filesystem as the console")

        vm.expect_absent("KERNEL PANIC")

    print("PASS ssh: OpenSSH logs in and runs commands on BoltOS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
