#define _DEFAULT_SOURCE   // strnlen and friends. Not _GNU_SOURCE, new glibc turns strchr into a macro then
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

size_t strlcpy(char *d, const char *s, size_t cap);
size_t strlcat(char *d, const char *s, size_t cap);

size_t strlcpy(char *d, const char *s, size_t cap) {
    size_t n = strlen(s);
    if (cap) {
        size_t c = n < cap - 1 ? n : cap - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return n;
}
size_t strlcat(char *d, const char *s, size_t cap) {
    size_t dl = strnlen(d, cap);
    if (dl == cap) return cap + strlen(s);
    return dl + strlcpy(d + dl, s, cap - dl);
}

void *kmalloc(uint64_t n) { return malloc(n ? (size_t)n : 1); }
void  kfree(void *p) { free(p); }

void kprintf(const char *fmt, ...);
void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
void kputc(char c);
void kputc(char c) { fputc(c, stderr); }

#include "../../kernel/ccnative.c"
#include "../../kernel/boltcc.c"

int main(int argc, char **argv) {
    int module = argc > 1 && !strcmp(argv[1], "module");

    char *src = malloc(1 << 20);
    size_t n = fread(src, 1, (1 << 20) - 1, stdin);
    src[n] = 0;

    char *asm_text = 0;
    int rc = module ? boltcc_module(BCC_C, src, &asm_text)
                    : boltcc_native(BCC_C, src, &asm_text);
    if (rc != 0 || !asm_text) {
        printf("ERR compile failed\n");
        return 1;
    }
    fputs(asm_text, stdout);
    return 0;
}
