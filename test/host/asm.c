#define _DEFAULT_SOURCE   // strnlen and friends. Not _GNU_SOURCE, new glibc turns strchr into a macro then
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#include "../../kernel/asm.c"

static void dump_text(const unsigned char *img, unsigned len) {
    if (len < 0x1000 + 64) { printf("ERR image too short\n"); return; }
    unsigned long long filesz = 0;
    for (int i = 7; i >= 0; i--) filesz = (filesz << 8) | img[64 + 32 + i];
    if (filesz < TEXT_OFF) { printf("ERR no text\n"); return; }
    unsigned n = (unsigned)(filesz - TEXT_OFF);
    for (unsigned i = 0; i < n; i++) printf("%02x", img[TEXT_OFF + i]);
    printf("\n");
}

int main(void) {
    char line[512];
    while (fgets(line, sizeof line, stdin)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n) continue;

        char src[1024];
        snprintf(src, sizeof src, "section .text\nglobal _start\n_start:\n%s\n", line);

        char err[ASM_MAX_ERR] = "";
        uint32_t len = 0;
        uint8_t *img = asm_assemble(src, &len, err, sizeof err);
        if (!img) printf("ERR %s\n", err[0] ? err : "assembly failed");
        else { dump_text(img, len); free(img); }
        fflush(stdout);
    }
    return 0;
}
