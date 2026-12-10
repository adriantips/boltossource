#!/usr/bin/env python3
"""boltmicro: ring-3 drivers, priority preemption, crash and restart, port fences."""
import os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from boltvm import BoltVM

IMG = os.path.join(ROOT, "build", "micro", "boltmicro.img")


def check(cond, what, out=""):
    if not cond:
        raise AssertionError("%s\n--- serial ---\n%s" % (what, out[-2500:]))
    print("  ok: " + what)


def rt_numbers(out):
    m = re.search(r"rt: (\d+) wakeups.*avg ([\d.]+) us.*worst ([\d.]+) us; (\d+) late", out)
    check(m, "rt reports its latency", out)
    return int(m.group(1)), float(m.group(2)), float(m.group(3)), int(m.group(4))


def main():
    subprocess.run(["bash", os.path.join(ROOT, "micro", "build.sh")], check=True,
                   stdout=subprocess.DEVNULL)
    with BoltVM(name="micro", boot_img=IMG, disks=False, net=False, memory="256M") as vm:
        vm.expect("micro> ", 60)
        out = vm.serial()
        check("6 tasks in ring 3" in out, "kernel starts six ring-3 tasks", out)

        out = vm.run("ps", 20)
        for name in ("kbd", "screen", "shell", "rt"):
            check(re.search(r"\b%s\s+\d+\s+3\b" % name, out), "%s runs in ring 3" % name, out)

        n, avg, worst, late = rt_numbers(vm.run("rt", 30))
        check(n >= 150 and late == 0, "rt: %d wakeups, avg %.1f us, worst %.1f us, none late" % (n, avg, worst))
        check("hog: spinning" in vm.run("hog on", 20), "hog spins at priority 30")
        n, avg, worst, late = rt_numbers(vm.run("rt", 30))
        check(n >= 150 and late == 0, "rt with the hog spinning: avg %.1f us, worst %.1f us, none late" % (avg, worst))
        check("responsive" in vm.run("echo responsive", 20), "the shell still answers")
        check("hog: idle" in vm.run("hog off", 20), "hog stops")

        for how, fault in (("null", "page fault at 0"), ("port", "general protection"),
                           ("cli", "general protection"), ("kernel", "page fault at ffffffff8")):
            out = vm.run("oops " + how, 20)
            check(fault in out and "restarted" in out and "the kernel answered for it" in out,
                  "oops %s: killed, caller told, service restarted" % how, out)
            check("stage 2" not in out, "and the machine didn't reboot", out)
        out = vm.run("ps", 20)
        check(re.search(r"oops\s+12\s+3\s+waiting.*\s4\s*$", out, re.M), "oops is back after 4 restarts", out)
        check("still here" in vm.run("echo still here", 20), "the shell never noticed")
    print("PASS t_micro")


if __name__ == "__main__":
    main()
