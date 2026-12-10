#pragma once
#include <stdint.h>
#include "io.h"

void     timeout_init(void);
uint64_t now_us(void);
void     delay_us(uint64_t us);
uint64_t tsc_hz(void);

#define wait_until(cond, us)                                        \
    ({ uint64_t _deadline = now_us() + (uint64_t)(us);              \
       int _ok = 0;                                                 \
       for (;;) {                                                   \
           int _expired = now_us() >= _deadline;                    \
           if (cond) { _ok = 1; break; }                            \
           if (_expired) break;                                     \
           cpu_pause();                                             \
       }                                                            \
       _ok; })
