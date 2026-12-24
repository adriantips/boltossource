#!/bin/bash
# Kernel addresses -> function and line
cd "$(dirname "$0")/../.."; build/.tools/env/bin/llvm-symbolizer --obj=build/thunder/k/kernel.elf -p -s "$@"
