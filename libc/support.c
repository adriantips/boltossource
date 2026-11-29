#include "errno.h"
#include "locale.h"
#include "kprintf.h"

#if defined(__x86_64__)
#define LIBC_HALT() __asm__ volatile("hlt")
#else
#define LIBC_HALT() __builtin_trap()
#endif

int errno = 0;

void __assert_fail(const char *expr, const char *file, int line, const char *func) {
    kprintf("\n[assert] %s:%d: %s: assertion failed: %s\n", file, line, func, expr);
    panic("assertion failed");
    for (;;) LIBC_HALT();
}

static struct lconv c_locale = {
    ".", "", "", "", "", ".", "", "", "", "",
    127, 127, 127, 127, 127, 127, 127, 127
};
struct lconv *localeconv(void) { return &c_locale; }
char *setlocale(int category, const char *locale) { (void)category; (void)locale; return "C"; }
