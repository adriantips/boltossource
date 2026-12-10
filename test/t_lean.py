#!/usr/bin/env python3
"""boltkernel, the lean build: boots, runs ring 3, does unions, stays small."""
import os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from boltvm import BoltVM

IMG = os.path.join(ROOT, "build", "lean", "boltkernel.img")


def check(cond, what, out=""):
    if not cond:
        raise AssertionError("%s\n--- serial ---\n%s" % (what, out[-2500:]))
    print("  ok: " + what)


def main():
    subprocess.run(["bash", os.path.join(ROOT, "lean", "build.sh")], check=True,
                   stdout=subprocess.DEVNULL)
    kb = os.path.getsize(os.path.join(ROOT, "build", "lean", "kernel.bin")) // 1024
    check(kb < 256, "kernel is %d KB" % kb)
    with BoltVM(name="lean", boot_img=IMG, disks=False, net=False, memory="256M") as vm:
        vm.expect("type 'help'", 60)
        out = vm.serial()
        check("ring 3 armed" in out, "boots to the shell", out)
        out = vm.run("run /bin/hello", 30)
        check("hello: done, exiting 0" in out and "mmap page" in out, "ring-3 program runs", out)
        check("[exit] pid=" in out and out.rstrip().endswith("bolt:/>"), "exit line lands before the prompt", out)
        for c in ["mkdir /a", "mkdir /b", "write /b/x hi", "write /a/y yo", "bind -a /b /a"]:
            vm.run(c, 10)
        out = vm.run("ls /a", 10)
        check(" x " in out and " y " in out, "union shows both sides", out)
        out = vm.run("cat /a/x", 10)
        check("hi" in out, "reads through the union", out)
        check("bind -a /b /a" in vm.run("ns", 10), "ns lists the bind")
        vm.run("rfork n", 10)
        vm.run("unmount /b /a", 10)
        check(" x " not in vm.run("ls /a", 10), "unmount takes the union away")
        vm.run("rfork N", 10)
        check("nothing bound" in vm.run("ns", 10), "rfork N starts clean")
        vm.run("rfork m", 10)
        out = vm.run("bind '#s' /a", 10)
        check("closed to devices" in out, "rfork m shuts out devices", out)
        out = vm.run("uptime", 10)
        check("context switches" in out, "uptime", out)
    print("PASS t_lean")


if __name__ == "__main__":
    main()
