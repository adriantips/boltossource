#pragma once
#include <stdint.h>

/* Suspend to RAM (ACPI S3). Going to sleep is easy; waking up in real mode with every
 * device reset is the fun part. Getting out is sleep.c, getting back is s3_wake.asm, and
 * putting everything right is each subsystem's own init() again. */

/* 1 if this machine declares S3 and there is somewhere to leave a waking
 * vector. When it returns 0, sleep_why() says which of those is missing. */
int         sleep_s3_ok(void);
const char *sleep_why(void);

/* Go to sleep. Returns 0 once the machine has woken and been put back
 * together, or -1 without sleeping if it could not. It does not return
 * "later": from the caller's point of view this is one slow function. */
int sleep_suspend(void);

/* How many times this boot has been through the above. `power` prints it,
 * which is the cheapest way to tell a resumed machine from a rebooted one. */
uint32_t sleep_count(void);
