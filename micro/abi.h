// What a boltmicro task and the kernel agree on. Names follow MMURTL where it
// had one (AllocExch, SendMsg, WaitMsg, CheckMsg, Request, Respond, Alarm).
#pragma once
#include <stdint.h>

enum {
    SYS_EXIT, SYS_ALLOCEXCH, SYS_DEALLOCEXCH, SYS_SENDMSG, SYS_WAITMSG, SYS_CHECKMSG,
    SYS_REQUEST, SYS_READREQ, SYS_RESPOND, SYS_REGISTERSVC, SYS_GETSVC, SYS_ALARM,
    SYS_ATTACHIRQ, SYS_IRQDONE, SYS_MAPFB, SYS_INFO, SYS_TASKINFO, SYS_YIELD,
    SYS_SETPRIO, SYS_DEBUG, SYS_COUNT
};

// a message is two words, as in MMURTL; the tag in the top byte of w[0]
// says who sent it when it was the kernel
typedef struct { uint64_t w[2]; } msg_t;

#define TAG(m)      ((m).w[0] >> 56)
#define TAG_USER    0x00
#define TAG_REQUEST 0xA1    // w0 low 32 = request id, w1 = code
#define TAG_REPLY   0xA2    // w0 low 32 = request id, bits 32..47 = reply length, w1 = status
#define TAG_ALARM   0xA3    // w1 = TSC when the timer interrupt came in
#define TAG_IRQ     0xA4    // w0 low byte = irq, w1 = TSC at the interrupt
#define MK(tag, lo) (((uint64_t)(tag) << 56) | (uint64_t)(lo))

#define E_OK       0
#define E_BADH    -1        // not a handle you hold, or not with that right
#define E_FULL    -2        // a fixed pool ran out; nothing waits for memory here
#define E_DIED    -3        // the server died before it answered
#define E_NOSVC   -4
#define E_FAULT   -5        // a pointer that isn't yours
#define E_PERM    -6
#define E_ARG     -7

#define RQ_DATA   256       // bytes a request carries each way
#define NPRIO     32        // 0 runs first, 31 is idle

typedef struct {
    uint64_t ticks, tsc_hz;
    uint32_t fb_w, fb_h, fb_pitch, ntasks;
    uint64_t switches;
} sysinfo_t;

typedef struct {
    char     name[16];
    uint8_t  prio, ring, state, restarts;
    uint32_t id;
    uint64_t runs, ms;
} taskinfo_t;

#define FB_VA 0x40000000ull     // where MapFb puts the screen
