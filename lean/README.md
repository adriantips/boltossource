# boltkernel

The kernel from [BoltOS](https://github.com/adriantips/boltossource), on its
own. No desktop, no apps, no network stack, no drivers past a keyboard and a
screen: just the part that makes the machine an operating system.

It boots from its own 512-byte MBR, switches to long mode, and gives you a
shell in about 200 ms. The kernel binary is around 180 KB.

## What's in it

- **Boot chain.** `boot/stage1.asm` is the MBR, `boot/stage2.asm` reads the
  E820 map, sets a VBE mode, checks the kernel's checksum, builds page tables
  and jumps to 64-bit code. No GRUB.
- **Memory.** A bitmap physical allocator (`mm/pmm.c`), four-level paging
  (`mm/vmm.c`) and a kernel heap (`mm/kheap.c`).
- **Interrupts and time.** GDT/TSS, IDT, the 8259 PIC and a 1 kHz PIT tick.
- **Scheduling.** Preemptive round robin over kernel threads and ring-3
  processes (`kernel/sched.c`), with per-process address spaces.
- **Ring 3.** ELF loader, `syscall`/`sysret` entry and about 100 system
  calls. `/bin/hello` is a static user program linked against the small libc
  in `user/`.
- **Files.** An in-memory tree (`fs/ramfs.c`) behind a VFS with file
  descriptors.
- **Namespaces.** Plan 9 style per-process name spaces (`fs/ns.c`): `bind`
  with before/after/create unions, `unmount`, and `rfork` to give a process a
  private copy, a clean one, or one that can't mount anything new.

The full BoltOS adds disks, a network stack with TLS and SSH, 9P, `/net`
and `/dev` file servers, USB, sound, a compositor and a desktop on top of this
same kernel.

## Build and run

You need `clang`, `ld.lld`, `llvm-objcopy`, `nasm` and Python 3.

```bash
./build.sh
```

```bash
./run.sh
```

`run.sh` starts QEMU with the console on your terminal as well as the
screen. The image is a raw disk; `dd` it to a USB stick to boot a real PC
in legacy BIOS mode.

## The shell

```
bolt:/> help
ls [dir]  cat FILE  write FILE TEXT  mkdir DIR  rm PATH  cd DIR  pwd
run PROG [ARG]  ps  mem  uptime  echo TEXT  clear  reboot
bind [-abc] NEW OLD  unmount [NEW] OLD  rfork [nNm]  ns
```

Try a union directory:

```
bolt:/> mkdir /a
bolt:/> mkdir /b
bolt:/> write /b/x hi
bolt:/> bind -a /b /a
bolt:/> ls /a
  x                    2
bolt:/> ns
bind -a /b /a
```

And a ring-3 program: `run /bin/hello`.

## Layout

| Path | What |
| --- | --- |
| `boot/` | MBR and stage 2 loader |
| `kernel/` | entry, shell, scheduler, syscalls, processes, console |
| `mm/` | physical, virtual and heap memory |
| `fs/` | the file tree and namespaces |
| `drivers/` | PS/2 keyboard and the framebuffer |
| `libc/` | the kernel's own string, printf and malloc |
| `user/` | ring-3 C runtime and `hello.c` |

This repository is generated from the BoltOS tree by `lean/export.sh`, so
fixes are best sent there.
