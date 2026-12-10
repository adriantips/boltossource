// The ring-3 side of boltmicro: system calls with MMURTL's names, plus a
// few conveniences built from them.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../abi.h"

static inline int64_t sys6(long n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
    register uint64_t r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
    int64_t ret;
    __asm__ volatile("int $0x80" : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "memory");
    return ret;
}
#define sys(n, a, b, c) sys6(n, (uint64_t)(a), (uint64_t)(b), (uint64_t)(c), 0, 0, 0)

static inline int  AllocExch(void)                 { return (int)sys(SYS_ALLOCEXCH, 0, 0, 0); }
static inline int  DeAllocExch(int h)              { return (int)sys(SYS_DEALLOCEXCH, h, 0, 0); }
static inline int  SendMsg(int h, uint64_t a, uint64_t b) { return (int)sys(SYS_SENDMSG, h, a, b); }
static inline int  WaitMsg(int h, msg_t *m)        { return (int)sys(SYS_WAITMSG, h, m, 0); }
static inline int  CheckMsg(int h, msg_t *m)       { return (int)sys(SYS_CHECKMSG, h, m, 0); }
static inline int  Request(int svc, uint32_t code, int resp, const void *in, uint32_t inlen, void *out, uint32_t outcap) {
    return (int)sys6(SYS_REQUEST, (uint64_t)svc, code, (uint64_t)resp, (uint64_t)in, (uint64_t)out,
                     inlen | ((uint64_t)outcap << 32));
}
static inline int  ReadReq(uint32_t rq, void *buf, uint32_t cap) { return (int)sys(SYS_READREQ, rq, buf, cap); }
static inline int  Respond(uint32_t rq, int64_t status, const void *out, uint32_t len) {
    return (int)sys6(SYS_RESPOND, rq, (uint64_t)status, (uint64_t)out, len, 0, 0);
}
static inline int  RegisterSvc(const char *name, int h) { return (int)sys(SYS_REGISTERSVC, name, h, 0); }
static inline int  GetSvc(const char *name)        { return (int)sys(SYS_GETSVC, name, 0, 0); }
static inline int  Alarm(int h, uint32_t ms, uint32_t period) { return (int)sys(SYS_ALARM, h, ms, period); }
static inline int  AttachIrq(int irq, int h)       { return (int)sys(SYS_ATTACHIRQ, irq, h, 0); }
static inline int  IrqDone(int irq)                { return (int)sys(SYS_IRQDONE, irq, 0, 0); }
static inline int  MapFb(void)                     { return (int)sys(SYS_MAPFB, 0, 0, 0); }
static inline int  Info(sysinfo_t *si)             { return (int)sys(SYS_INFO, si, 0, 0); }
static inline int  TaskInfo(int i, taskinfo_t *t)  { return (int)sys(SYS_TASKINFO, i, t, 0); }
static inline void Yield(void)                     { sys(SYS_YIELD, 0, 0, 0); }
static inline int  SetPriority(int p)              { return (int)sys(SYS_SETPRIO, p, 0, 0); }
static inline void Debug(const char *s, size_t n)  { sys(SYS_DEBUG, s, n, 0); }
__attribute__((noreturn)) static inline void Exit(int code) { sys(SYS_EXIT, code, 0, 0); for (;;) { } }

static inline uint64_t rdtsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static inline void outb(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" :: "a"(v), "Nd"(p)); }
static inline uint8_t inb(uint16_t p) { uint8_t v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }

#define RQ_ID(m)  ((uint32_t)(m).w[0])

// Request, then wait for its answer: the synchronous call most code wants
int64_t Call(int svc, uint32_t code, const void *in, uint32_t inlen, void *out, uint32_t outcap, uint32_t *outlen);
int     GetSvcWait(const char *name);       // for services that may still be starting
void    Sleep(uint32_t ms);

size_t  strlen(const char *s);
int     strcmp(const char *a, const char *b);
void   *memcpy(void *d, const void *s, size_t n);
void   *memset(void *d, int c, size_t n);
void   *memmove(void *d, const void *s, size_t n);
int     snprintf(char *b, size_t cap, const char *fmt, ...);
int     vsnprintf(char *b, size_t cap, const char *fmt, __builtin_va_list ap);
