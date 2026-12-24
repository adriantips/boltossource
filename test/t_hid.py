#!/usr/bin/env python3
"""What USB keyboards and mice say about themselves, read on the host: real shapes and damaged ones."""
import os, shutil, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main():
    cc = os.environ.get("BOLTOS_HOST_CC") or shutil.which("clang") or shutil.which("gcc")
    if not cc:
        print("SKIP hid: no host C compiler")
        return 0
    out = ROOT / "test" / "out"
    out.mkdir(parents=True, exist_ok=True)
    exe = out / ("hid-host.exe" if os.name == "nt" else "hid-host")
    san = [] if os.name == "nt" else ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
    subprocess.run([cc, "-std=c11", "-O1", "-g", "-Wall", "-Wextra", *san, "-iquote", str(ROOT / "include"),
                    str(ROOT / "test" / "host" / "hid.c"), str(ROOT / "kernel" / "hidparse.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("PASS hid")
    return 0


if __name__ == "__main__":
    sys.exit(main())
