# BoltOS in a browser

The desktop kernel compiled to WebAssembly. It's the same code as the x86-64
build, from the compositor and the apps down to the file tree, the shell and
DOOM; `wasm/platform.c` stands in for the hardware and `boltos.js` is the
machine around it. Live at [boltos.dev/try](https://boltos.dev/try/).

```bash
bash build.sh          # once, for the fonts, wallpapers and generated headers
bash wasm/build.sh     # build/web/: index.html, boltos.js, boltos.wasm
```

Serve `build/web/` from any static server and open it.

## How it fits together

- **Halting.** The kernel's idle loop runs `hlt`. Here `hlt` is an import, and
  Binaryen's Asyncify pass lets it unwind the whole kernel stack back to
  JavaScript, which draws the frame and rewinds into the kernel on the next
  one. No threads, no SharedArrayBuffer.
- **Memory.** A 320 MiB pool grown from wasm memory at boot stands in for
  physical RAM; the kernel's own allocators run on top of it unchanged.
- **Screen.** The framebuffer lives in wasm memory. `boltos.js` copies it to a
  canvas only when the kernel has drawn something since the last frame.
- **Input.** Keys become PS/2 set-1 scancodes and go through the kernel's own
  keyboard driver and layouts. The mouse is absolute.
- **Faults.** Where the real kernel would `longjmp` out of a bad C program in
  the Terminal, or kill a ring-3 process, this build throws to JavaScript and
  restarts the desktop's main loop. Windows and files stay as they were.

## What it can't do

Ring-3 x86-64 programs (there's no x86 CPU to run them on), so `/bin/*`
programs and Windows `.exe` files say so and stop. No
network, no disks: the file tree is in memory and gone when the tab closes.
Sound is the PC speaker only.
