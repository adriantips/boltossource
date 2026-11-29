#pragma once
#include <stdint.h>
#include "interrupts.h"

#define KLOG_CAP  (64 * 1024)
#define CRASH_LOG_PATH "/var/log/crash.log"
#define KERNEL_LOG_PATH "/var/log/kernel.log"

void     klog_putc(char c);

uint32_t klog_snapshot(char *out, uint32_t cap);
uint32_t klog_used(void);
uint64_t klog_total(void);

int      klog_persist(void);

void     crash_record(const char *kind, const char *name, struct registers *r);

int      crash_in_progress(void);
