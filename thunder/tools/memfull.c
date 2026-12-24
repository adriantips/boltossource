// Fills memory way past what there is and checks every byte that comes back. memfull MB SECONDS [PROGRAMS] [grow]
// Half of it is text-like, a quarter doesn't squeeze at all, a quarter is empty. Every program forks now and then, so squeezed pages get shared.  "grow" never stops asking for more: somebody has to close it.
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static uint64_t mix(uint64_t x) { x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; return x ^ x >> 31; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void page(uint64_t *p, uint64_t key) {
    int kind = (int)(key % 4); if (kind == 3) { memset(p, 0, 4096); return; }
    for (int i = 0; i < 512; i++) p[i] = kind == 2 ? mix(key * 512 + (uint64_t)i) : (mix(key * 64 + (uint64_t)i / 8) & 0x0F0F0F0F0F0F0F0Full) + 0x6161616161616161ull;
}
static void want(uint64_t *p, uint64_t key, const char *who) { static uint64_t w[512]; page(w, key); if (memcmp(p, w, 4096)) { int i = 0; while (p[i] == w[i]) i++; printf("memfull FAIL: %s, page %lu word %d is %lx, not %lx\n", who, (unsigned long)key, i, (unsigned long)p[i], (unsigned long)w[i]); fflush(stdout); _exit(1); } }
int main(int c, char **v) {
    long mb = c > 1 ? atol(v[1]) : 1024, secs = c > 2 ? atol(v[2]) : 30; int n = c > 3 ? atoi(v[3]) : 1, grow = c > 4; uint64_t pages = (uint64_t)mb * 256 / (uint64_t)n;
    if (grow) { for (uint64_t i = 0;; i++) { uint64_t *p = mmap(0, 4096 << 8, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (p == MAP_FAILED) { puts("no more"); return 0; } for (int k = 0; k < 256; k++) page(p + k * 512, i * 256 + (uint64_t)k); } }
    int me = 0; for (int i = 1; i < n; i++) if (!fork()) { me = i; break; }
    uint64_t *m = mmap(0, pages * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), *key = malloc(pages * 8), r = mix((uint64_t)me + 77); double t0 = now(), end = t0 + (double)secs, worst = 0; unsigned long done = 0;
    if (m == MAP_FAILED || !key) { perror("mmap"); return 1; }
    for (uint64_t i = 0; i < pages; i++) page(m + i * 512, key[i] = mix(i + (uint64_t)me * 1000000007ull) >> 8);
    if (!me) { printf("filled %ld MB in %.1f s\n", mb, now() - t0); fflush(stdout); }
    while (now() < end) {
        r = mix(r + 1); uint64_t at = r % pages; double a = now();
        for (uint64_t i = at; i < at + 64 && i < pages; i++) { want(m + i * 512, key[i], "read"); if (mix(r + i) % 3 == 0) page(m + i * 512, key[i] = mix(r ^ i) >> 8); done++; }
        double b = now() - a; if (b > worst) worst = b;
        if (r >> 40 & 255) continue;
        pid_t k = fork(); if (k < 0) continue;       // a child sees what we see, and what it writes stays with it
        if (!k) { for (uint64_t i = at; i < at + 256 && i < pages; i++) { want(m + i * 512, key[i], "child"); page(m + i * 512, 5); want(m + i * 512, 5, "child's own"); } _exit(0); }
        int st = 0; waitpid(k, &st, 0); if (st == 9) { puts("a child had to go"); continue; } if (st) { printf("memfull FAIL: child %x\n", st); return 1; }
    }
    for (uint64_t i = 0; i < pages; i++) want(m + i * 512, key[i], "end");
    if (!me) { int bad = 0, st; while (wait(&st) > 0) bad |= st; printf("memfull %s: %lu pages checked by the first one, the longest 64 took %.0f ms\n", bad ? "FAIL" : "ok", done, worst * 1000); return bad != 0; }
    return 0;
}
