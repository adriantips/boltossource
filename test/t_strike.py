#!/usr/bin/env python3
"""BoltStrike: the rules on the host, then the game on the desktop."""
import os
import shutil
import time
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM, ROOT

OUT = Path(ROOT) / "test" / "out"


def host_tests():
    cc = os.environ.get("BOLTOS_HOST_CC") or shutil.which("clang") or shutil.which("gcc")
    if not cc and Path(r"C:\msys64\ucrt64\bin\clang.exe").exists():
        cc = r"C:\msys64\ucrt64\bin\clang.exe"
    if not cc:
        raise RuntimeError("host C compiler missing (set BOLTOS_HOST_CC)")
    OUT.mkdir(parents=True, exist_ok=True)
    exe = OUT / ("strike-host.exe" if os.name == "nt" else "strike-host")
    subprocess.run([cc, "-std=c11", "-O1", "-g", "-Wall", "-Wextra",
                    "-Wno-inconsistent-dllimport", "-Wno-macro-redefined",
                    "-iquote", str(Path(ROOT) / "include"),
                    str(Path(ROOT) / "test" / "host" / "strike.c"), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)


def gui_test():
    with BoltVM("strike", net=False) as vm:
        vm.sign_in("user", "bolt")
        vm.open_app("BoltStrike", probe=False)

        time.sleep(4)
        vm.screenshot("strike-freeze")

        time.sleep(9)
        for _ in range(6):
            vm.nudge(8, 0)
            time.sleep(0.5)
        vm.screenshot("strike")

        log = vm.serial()
        for bad in ("PANIC", "page fault", "kmalloc failed", "could not allocate"):
            assert bad.lower() not in log.lower(), \
                "BoltStrike put '%s' in the log:\n%s" % (bad, log[-2000:])
        print("  desktop: BoltStrike opened and painted")


def main():
    host_only = "--host-only" in sys.argv
    host_tests()
    if not host_only:
        gui_test()
    print("t_strike: ok")


if __name__ == "__main__":
    main()
