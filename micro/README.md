# boltmicro

A small real-time microkernel for x86-64, built the way MMURTL was: tasks
share nothing and talk through exchanges. It boots on the BoltOS boot chain
but shares no code with the BoltOS kernel.

MMURTL is Richard Burgess's message-based, multitasking, real-time kernel,
written up in full in his book *Developing Your Own 32-Bit Operating
System* (Sams, 1995). boltmicro borrows its vocabulary and its shape and
redoes the rest for 64-bit long mode.

```
micro> ps
  id  name      prio  ring  state     ms      runs  restarts
   0  idle       31    0   ready       266        55  0
   1  rt          0    3   waiting       2        55  0
   2  kbd         1    3   waiting       0         7  0
   3  screen      2    3   waiting       3        10  0
   4  shell       8    3   running       3        18  0
   5  oops       12    3   waiting       0         1  0
   6  hog        30    3   waiting       0         1  0
```

## The kernel

About 900 lines of C and a page of assembly (`kernel.c`, `cpu.c`, `mem.c`,
`entry.asm`). It does five things:

- **Exchanges.** A message is two 64-bit words. `SendMsg` puts one on an
  exchange, `WaitMsg` blocks until one is there, `CheckMsg` looks without
  blocking. A waiting task is handed the message directly; otherwise it
  queues.
- **Requests.** `Request` sends up to 256 bytes to a named service and names
  the exchange the answer should come back to. The server reads it with
  `ReadReq` and answers with `Respond`. The kernel copies the bytes both ways,
  so neither side ever sees the other's memory.
- **Time.** `Alarm(exch, ms, period)` puts a message on an exchange later, once
  or every period. `Sleep` is an alarm and a wait.
- **Interrupts.** An IRQ becomes a message to the exchange its driver attached
  to, and the line stays masked until the driver says `IrqDone`. Drivers are
  ordinary tasks.
- **Scheduling.** 32 priorities, 0 first. One ready queue per priority and a
  bitmap, so choosing who runs is a single `bsf`. A message that wakes a
  task with higher priority than the one running switches to it before the
  kernel returns. Equal priorities share in 10 ms slices.

## Why it can be real time

- Every kernel path runs with interrupts off and has a fixed upper bound: the
  pools (messages, exchanges, requests, alarms) are fixed arrays, nothing on
  the message path allocates, and the worst loop is the 32-entry alarm scan.
- No task can block a higher-priority one. Servers sit above their clients in
  priority (the keyboard and screen at 1 and 2, the shell at 8), which is the
  priority-ceiling arrangement done by configuration instead of at run time.
- The `rt` task asks for an alarm every 5 ms and measures how long after the
  timer interrupt it got to run. `rt` in the shell prints the numbers; `hog
  on` starts a task that spins forever at priority 30, and the numbers don't
  move. Under QEMU's emulator the average is 10 to 50 µs and the worst case
  stays well under a millisecond; real hardware is quicker.

## Why it can be secure

- **Every task has its own address space.** The kernel half is mapped but not
  user-accessible, text is read-only, and the only way data crosses is a
  message or a copied request.
- **Handles, not addresses.** A task can only name exchanges it holds a handle
  to, with send and receive rights kept apart. It gets them by allocating an
  exchange, or a send-only handle by looking up a service. A freed exchange
  bumps a generation number, so an old handle can't reach its successor.
- **Kernel messages can't be forged.** Replies, alarms and interrupts carry a
  tag in the top byte that `SendMsg` refuses to set.
- **Hardware by grant.** The boot table gives each driver its ports (through
  the TSS I/O bitmap, swapped on every task switch), its IRQ lines and, for
  the screen, the framebuffer. The shell has none of these; `in`, `out`, `cli`
  from it are a general protection fault.
- **A crash is a restart.** When a task faults, the kernel frees what it held,
  answers every request it owed with `E_DIED`, and starts a fresh copy. `oops
  null`, `oops port`, `oops cli` and `oops kernel` in the shell each crash a
  service a different way; the shell carries on.

## Tasks

| Task | Priority | Gets | Does |
| --- | --- | --- | --- |
| `rt` | 0 | | periodic wakeups, latency stats, a ping service |
| `kbd` | 1 | ports 0x60, 0x64, IRQ 1 | `KEYBOARD`: one key per request |
| `screen` | 2 | ports 0x3F8..0x3FF, the framebuffer | `SCREEN`: text, also to serial |
| `shell` | 8 | nothing | requests to everyone else |
| `oops` | 12 | | crashes on request |
| `hog` | 30 | | spins when asked |

## Build and run

```bash
bash micro/build.sh
```

```bash
qemu-system-x86_64 -m 256M -drive format=raw,file=build/micro/boltmicro.img -serial stdio
```

`python3 test/t_micro.py` boots it and checks the latency, the crashes and the
restarts.

## What it doesn't do

One CPU. Tasks are fixed at boot, as in most embedded real-time systems. No
FPU or SSE state is saved, so tasks are built without them. Requests carry 256
bytes. The timer ticks at 1 kHz, so alarms are in whole milliseconds.
