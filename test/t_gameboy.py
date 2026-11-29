#!/usr/bin/env python3
"""The Game Boy core on the host, then the app on the desktop."""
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
    exe = OUT / ("gb-host.exe" if os.name == "nt" else "gb-host")
    subprocess.run([cc, "-std=c11", "-O1", "-g", "-Wall", "-Wextra",
                    "-Wno-inconsistent-dllimport", "-Wno-macro-redefined",
                    "-iquote", str(Path(ROOT) / "include"),
                    str(Path(ROOT) / "test" / "host" / "gameboy.c"), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)


def gui_test():
    with BoltVM("gameboy", net=False) as vm:
        vm.sign_in("user", "bolt")
        vm.open_app("Game Boy", probe=False)
        time.sleep(2)
        vm.screenshot("gameboy")
        log = vm.serial()
        for bad in ("PANIC", "page fault", "kmalloc failed"):
            assert bad.lower() not in log.lower(), \
                "the Game Boy app put '%s' in the log:\n%s" % (bad, log[-2000:])
        print("  desktop: the Game Boy app opened")


def main():
    host_tests()
    if "--host-only" not in sys.argv:
        gui_test()
    print("t_gameboy: ok")


if __name__ == "__main__":
    main()
