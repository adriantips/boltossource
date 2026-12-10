#!/bin/bash
# Lift the lean kernel out of the BoltOS tree into a repository of its own:
#   lean/export.sh DIR
# Only what lean/build.sh compiles goes across, plus the headers it includes.
set -e
cd "$(dirname "$0")/.."
DEST="${1:?usage: lean/export.sh DIR}"
T="${BOLTOS_TOOLS:-$PWD/build/.tools/env/bin}"
[ -x "$T/clang" ] && export PATH="$T:$PATH"

SRCS=($(sed -n '/^SRCS=(/,/^)/p' lean/build.sh | grep -v 'SRCS=(\|^)'))
USRC=(user/ulibc.c user/stdlib_ext.c user/libm.c user/hello.c)
FILES=(boot/stage1.asm boot/stage2.asm kernel/boot.asm kernel/isr.asm kernel/syscall.asm
       user/crt0.asm user/user.ld linker.ld mkboothdr.py kernel/VERSION)

# every header the compiler actually opens
deps() { clang "$@" -MM 2>/dev/null | tr ' \\' '\n\n' | grep '\.h$' ; }
HDRS=$( {
    for c in "${SRCS[@]}"; do deps --target=x86_64-elf -ffreestanding -Iinclude -DBOLT_LEAN "$c"; done
    for c in "${USRC[@]}" libc/string.c; do deps --target=x86_64-elf -ffreestanding -Iuser -Iinclude "$c"; done
} | grep -v '^/' | grep -v '^include/buildid.h$' | sort -u )

mkdir -p "$DEST"
copy() { mkdir -p "$DEST/$(dirname "$2")"; cp "$1" "$DEST/$2"; }
for f in "${SRCS[@]}"; do
    case "$f" in lean/*) copy "$f" "kernel/$(basename "$f")" ;; *) copy "$f" "$f" ;; esac
done
for f in "${USRC[@]}" "${FILES[@]}" $HDRS; do copy "$f" "$f"; done

# the build script, pointed at its new home
sed -e 's|^cd "$(dirname "$0")/.."|cd "$(dirname "$0")"|' \
    -e 's|lean/main.c lean/shell.c lean/stubs.c|kernel/main.c kernel/shell.c kernel/stubs.c|' \
    -e 's|O=build/lean|O=build|' \
    -e 's|build/lean/boltkernel.img|build/boltkernel.img|' \
    lean/build.sh > "$DEST/build.sh"
chmod +x "$DEST/build.sh"
cp lean/README.md "$DEST/README.md"
cp lean/run.sh "$DEST/run.sh"; chmod +x "$DEST/run.sh"
printf 'build/\n' > "$DEST/.gitignore"

n=$(cd "$DEST" && find . -type f -not -path './.git/*' | wc -l | tr -d ' ')
l=$(cd "$DEST" && find . \( -name '*.c' -o -name '*.h' -o -name '*.asm' \) -not -path './.git/*' -exec cat {} + | wc -l | tr -d ' ')
echo "OK -> $DEST ($n files, $l lines of C and asm)"
