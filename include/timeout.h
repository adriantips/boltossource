#pragma once
#include <stdint.h>

/* A monotonic microsecond clock for drivers that wait on hardware. Spin counts are free
 * in QEMU and take forever on real machines, so don't use them. */

void     timeout_init(void);    /* calibrate; call once, right after pit_init */
uint64_t now_us(void);          /* microseconds since timeout_init()          */
void     delay_us(uint64_t us); /* busy-wait                                  */
uint64_t tsc_hz(void);          /* 0 if the TSC could not be calibrated       */

/* Spin until cond is true or us microseconds pass; 1 if it came true, 0 on timeout.
 * The clock is read before cond, so losing the CPU in between can't fake a timeout. */
#define wait_until(cond, us)                                        \
    ({ uint64_t _deadline = now_us() + (uint64_t)(us);              \
       int _ok = 0;                                                 \
       for (;;) {                                                   \
           int _expired = now_us() >= _deadline;                    \
           if (cond) { _ok = 1; break; }                            \
           if (_expired) break;                                     \
           __asm__ volatile("pause");                               \
       }                                                            \
       _ok; })
