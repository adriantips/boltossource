// Code that's written by one thread and run by the others a moment later, the way JavaScript engines do it. Build on ThunderOS: gcc -O2 -static -pthread codestress.c
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define SLOTS 64
#define RUN 12
typedef int (*fn)(void);
struct code { fn f; int want; };
static _Atomic(struct code *) slot[SLOTS];
static _Atomic uint64_t epoch = 1, seen[RUN]; static atomic_long calls, made, wrong; static atomic_int over; static int writers = 3, runners = 5;
static uint64_t rnd(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static void bad(int n, siginfo_t *i, void *c) {
    ucontext_t *u = c; uint64_t a = (uint64_t)i->si_addr; char b[256], l[256]; (void)n;
    write(1, b, (size_t)snprintf(b, 256, "FAIL signal %d code %d address %lx rip %llx err %llx\n", n, i->si_code, a, u->uc_mcontext.gregs[REG_RIP], u->uc_mcontext.gregs[REG_ERR]));
    FILE *f = fopen("/proc/self/maps", "r"); while (f && fgets(l, 256, f)) { unsigned long s, e; if (sscanf(l, "%lx-%lx", &s, &e) == 2 && a + 0x100000 > s && a < e + 0x100000) write(1, l, strlen(l)); }
    _exit(1);
}
static void *writer(void *x) {
    uint64_t s = 88172645463325252ull * ((uint64_t)x + 3); struct { char *p; size_t n; struct code *c[16]; int k; uint64_t at; } old[24] = { 0 }; int o = 0;
    while (!over) {
        size_t n = (16 + rnd(&s) % 240) << 12; char *p = mmap((void *)(rnd(&s) & 0x3FFFFFFFF000ull), n, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) { puts("no room"); break; }
        // Whoever was in the way of this one is long done with it?
        if (old[o].p) {
            for (int r = 0; r < runners; r++) while (!over) { uint64_t e = seen[r]; if (!e || e > old[o].at) break; }
            if (over) break;
            if (rnd(&s) & 1) munmap(old[o].p, old[o].n); else { mprotect(old[o].p, old[o].n, PROT_NONE); madvise(old[o].p, old[o].n, MADV_DONTNEED); munmap(old[o].p, old[o].n); }
            for (int i = 0; i < old[o].k; i++) free(old[o].c[i]);
        }
        old[o].p = p; old[o].n = n; old[o].k = 0; int w = (int)(rnd(&s) & 3); size_t at = 0;
        for (int k = 0; k < 16 && at < n; k++) {
            size_t c = (1 + rnd(&s) % 8) << 12; if (at + c > n) c = n - at;
            if (mprotect(p + at, c, w ? 7 : 3)) puts("mprotect said no");
            size_t in = at + (rnd(&s) % (c / 64)) * 64; struct code *q = malloc(sizeof *q); q->want = (int)rnd(&s); q->f = (fn)(p + in);
            unsigned char b[6] = { 0xB8 }; memcpy(b + 1, &q->want, 4); b[5] = 0xC3; memcpy(p + in, b, 6);
            if (!w) mprotect(p + at, c, 5);
            if (w == 2) mprotect(p + at, c, 5);       // takes the writing away again while it may already be running next door
            atomic_store(&slot[rnd(&s) % SLOTS], q); old[o].c[old[o].k++] = q; at += c + (rnd(&s) % 3 << 12); made++;
        }
        // Out of the slots before it goes
        int nx = (o + 1) % 24;
        for (int i = 0; i < SLOTS; i++) for (int j = 0; j < old[nx].k; j++) { struct code *q = old[nx].c[j]; atomic_compare_exchange_strong(&slot[i], &q, 0); }
        old[nx].at = atomic_fetch_add(&epoch, 1); o = nx;
    }
    return 0;
}
static void *runner(void *x) {
    int me = (int)(intptr_t)x; uint64_t s = 1234567891ull * (uint64_t)(me + 7); long n = 0;
    while (!over) {
        seen[me] = epoch;
        for (int i = 0; i < 64; i++) { struct code *q = atomic_load(&slot[rnd(&s) % SLOTS]); if (q) { if (q->f() != q->want) wrong++; n++; } }
        seen[me] = 0;
    }
    calls += n; return 0;
}
int main(int c, char **v) {
    int secs = c > 1 ? atoi(v[1]) : 12; pthread_t t[RUN + 8]; int n = 0; struct sigaction a = { .sa_sigaction = bad, .sa_flags = SA_SIGINFO }; sigaction(SIGSEGV, &a, 0); sigaction(SIGBUS, &a, 0); sigaction(SIGILL, &a, 0); setbuf(stdout, 0);
    for (long i = 0; i < runners; i++) pthread_create(&t[n++], 0, runner, (void *)i);
    for (long i = 0; i < writers; i++) pthread_create(&t[n++], 0, writer, (void *)i);
    for (time_t e = time(0) + secs; time(0) < e;) { usleep(30000); pid_t p = fork(); if (!p) { for (int i = 0; i < SLOTS; i++) { struct code *q = slot[i]; if (q && q->f() != q->want) _exit(3); } _exit(0); } int st; if (p > 0 && waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 3) wrong++; }
    over = 1; for (int i = 0; i < n; i++) pthread_join(t[i], 0);
    printf("%ld pieces of code, %ld calls, %ld wrong\n%s\n", made, calls, wrong, wrong ? "FAIL" : "code ok"); return wrong != 0;
}
