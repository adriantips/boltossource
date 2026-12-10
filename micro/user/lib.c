// Small helpers every boltmicro task links: Call, Sleep, strings, snprintf.
#include "lib.h"

int main(void);

__asm__(".globl _start\n_start:\n  and $-16, %rsp\n  call main\n  mov %eax, %edi\n  xor %eax, %eax\n  int $0x80\n  ud2\n");

static int reply_ex = -1, sleep_ex = -1;

int64_t Call(int svc, uint32_t code, const void *in, uint32_t inlen, void *out, uint32_t outcap, uint32_t *outlen) {
    if (reply_ex < 0 && (reply_ex = AllocExch()) < 0) return reply_ex;
    int id = Request(svc, code, reply_ex, in, inlen, out, outcap);
    if (id < 0) return id;
    msg_t m;
    for (;;) {
        if (WaitMsg(reply_ex, &m)) return E_BADH;
        if (TAG(m) == TAG_REPLY && RQ_ID(m) == (uint32_t)id) break;
    }
    if (outlen) *outlen = (uint32_t)(m.w[0] >> 32) & 0xFFFF;
    return (int64_t)m.w[1];
}

void Sleep(uint32_t ms) {
    if (sleep_ex < 0 && (sleep_ex = AllocExch()) < 0) return;
    msg_t m;
    if (Alarm(sleep_ex, ms ? ms : 1, 0) == 0) WaitMsg(sleep_ex, &m);
}

int GetSvcWait(const char *name) {
    for (int i = 0; i < 200; i++) {
        int h = GetSvc(name);
        if (h >= 0) return h;
        Sleep(10);
    }
    return E_NOSVC;
}

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

void *memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = d; const uint8_t *b = s;
    while (n--) *a++ = *b++;
    return d;
}

void *memset(void *d, int c, size_t n) {
    uint8_t *a = d;
    while (n--) *a++ = (uint8_t)c;
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    uint8_t *a = d; const uint8_t *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else while (n--) a[n] = b[n];
    return d;
}

int vsnprintf(char *b, size_t cap, const char *f, __builtin_va_list ap) {
    size_t o = 0;
#define PUT(c) do { if (o + 1 < cap) b[o] = (c); o++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { PUT(*f); continue; }
        int w = 0, l = 0, zero = 0;
        if (f[1] == '0') { zero = 1; f++; }
        while (f[1] >= '0' && f[1] <= '9') w = w * 10 + (*++f - '0');
        while (f[1] == 'l') { l = 1; f++; }
        char c = *++f, t[24];
        int n = 0, neg = 0;
        uint64_t v;
        if (c == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            int len = (int)strlen(s);
            while (*s) PUT(*s++);
            for (; len < w; len++) PUT(' ');
            continue;
        }
        if (c == 'c') { PUT((char)__builtin_va_arg(ap, int)); continue; }
        if (c == 'd') {
            int64_t s = l ? __builtin_va_arg(ap, int64_t) : __builtin_va_arg(ap, int);
            neg = s < 0; v = neg ? (uint64_t)-s : (uint64_t)s;
        } else if (c == 'u' || c == 'x') {
            v = l ? __builtin_va_arg(ap, uint64_t) : __builtin_va_arg(ap, unsigned);
        } else { PUT(c); continue; }
        int base = c == 'x' ? 16 : 10;
        do { t[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
        if (neg) t[n++] = '-';
        while (n < w) t[n++] = zero ? '0' : ' ';
        while (n) PUT(t[--n]);
    }
    if (cap) b[o < cap ? o : cap - 1] = 0;
    return (int)o;
#undef PUT
}

int snprintf(char *b, size_t cap, const char *f, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    int n = vsnprintf(b, cap, f, ap);
    __builtin_va_end(ap);
    return n;
}
