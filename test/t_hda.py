#!/usr/bin/env python3
"""The sound driver on the host, listening at every socket of a few made-up sound chips."""
import os, shutil, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main():
    cc = os.environ.get("BOLTOS_HOST_CC") or shutil.which("clang") or shutil.which("gcc")
    if not cc:
        print("SKIP hda: no host C compiler")
        return 0
    out = ROOT / "test" / "out"
    out.mkdir(parents=True, exist_ok=True)
    exe = out / ("hda-host.exe" if os.name == "nt" else "hda-host")
    san = [] if os.name == "nt" else ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
    subprocess.run([cc, "-std=c11", "-O1", "-g", "-Wall", "-Wextra", *san, "-iquote", str(ROOT / "include"),
                    str(ROOT / "test" / "host" / "hda.c"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("PASS hda")
    return 0


if __name__ == "__main__":
    sys.exit(main())
