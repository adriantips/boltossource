#pragma once
#include <stdint.h>
#include "interrupts.h"

/* Kernel log ring and crash reports. The ring is fixed in .bss so a fault handler can
 * write to it; crashes are appended to /var/log/crash.log. */

#define KLOG_CAP  (64 * 1024)
#define CRASH_LOG_PATH "/var/log/crash.log"
#define KERNEL_LOG_PATH "/var/log/kernel.log"

/* Called from kputc for every character. Must never allocate or take a lock. */
void     klog_putc(char c);

/* Copy the most recent bytes of the ring into `out`. Returns bytes copied. */
uint32_t klog_snapshot(char *out, uint32_t cap);
uint32_t klog_used(void);          /* bytes currently held (<= KLOG_CAP)      */
uint64_t klog_total(void);         /* bytes ever written (overflow indicator) */

/* Persist the ring to KERNEL_LOG_PATH, keeping the file under a size cap so it
 * cannot grow without bound across boots. 0 on success. */
int      klog_persist(void);

/* Record a crash. `kind` is a short tag ("ring-3 fault", "kernel panic").
 * `name` names the process, or 0 for the kernel. Formats the registers and a
 * backtrace, appends to CRASH_LOG_PATH, and commits the filesystem.
 * Safe to call from a fault handler; re-entry is ignored. */
void     crash_record(const char *kind, const char *name, struct registers *r);

/* 1 while a panic is being reported: the fault handler checks this so a
 * fault raised *by* the crash reporter halts instead of recursing. */
int      crash_in_progress(void);
