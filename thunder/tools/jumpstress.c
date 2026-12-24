// A table of jumps that one thread keeps rewriting while everybody else goes through it, with the new code written right next to code that's running.
// It's how WebAssembly gets swapped for a faster version. Once everybody has been told, nobody may land in the old one. Build on ThunderOS: gcc -O2 -static -pthread jumpstress.c
#define _GNU_SOURCE
#include <cpuid.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/ucontext.h>
#define PC(u) ((ucontext_t *)(u))->uc_mcontext->__ss.__rip
#else
#include <ucontext.h>
#define PC(u) ((ucontext_t *)(u))->uc_mcontext.gregs[REG_RIP]
#endif
#define SLOTS 64
#define BODIES 2048
static uint8_t *mem; static _Atomic uint32_t least[SLOTS]; static _Atomic uint64_t epoch, seen[256]; static atomic_int over; static atomic_long calls, bad, swaps; static int T; static struct { int slot; long from, to; } past[BODIES][3]; static volatile int upto;      // who had which body, and when
static uint8_t *body(int i) { return mem + 4096 + i * 32; }
static void settle(void) { unsigned a, b, c, d; __cpuid(0, a, b, c, d); (void)a; (void)b; (void)c; (void)d; }
static void trap(int s, siginfo_t *si, void *u) {
    static atomic_int one; if (one++) for (;;) pause();
    long at = (long)PC(u) - (long)mem - 4096; char m[400]; int n = snprintf(m, sizeof m, "FAIL signal %d in body %ld+%ld after %ld swaps, bytes there now %02x %02x %02x\n", s, at / 32, at % 32, (long)swaps, at >= 0 && at < BODIES * 32 ? body(at / 32)[0] : 0, at >= 0 && at < BODIES * 32 ? body(at / 32)[1] : 0, at >= 0 && at < BODIES * 32 ? body(at / 32)[5] : 0);
    for (int i = 0; i < SLOTS; i++) { uint64_t w = atomic_load((_Atomic uint64_t *)(mem + i * 8)); if (mem + i * 8 + 5 + (int32_t)(w >> 8) == body(at / 32)) n += snprintf(m + n, sizeof m - n, "  slot %d goes there\n", i); }
    (void)!write(1, m, n);
#ifndef __APPLE__
    greg_t *g = ((ucontext_t *)u)->uc_mcontext.gregs; uint8_t *ip = (uint8_t *)g[REG_RIP]; n = snprintf(m, sizeof m, "  ip mem+%lx, address %lx, trap %ld err %lx, ax mem+%lx, back to %lx\n  bytes", (long)(ip - mem), (long)si->si_addr, (long)g[REG_TRAPNO], (long)g[REG_ERR], (long)g[REG_RAX] - (long)mem, *(long *)g[REG_RSP]);
    if (ip > mem + 8 && ip < mem + 4096 + BODIES * 32) for (int i = -8; i < 8; i++) n += snprintf(m + n, sizeof m - n, " %02x", ip[i]);
    m[n++] = '\n'; (void)!write(1, m, n);
    n = snprintf(m, sizeof m, "  called slot %ld, which goes to %ld. The writer is at %d. Body %ld:", (long)(g[REG_RAX] - (long)mem) / 8, (long)((uint8_t *)g[REG_RAX] + 5 + (int32_t)(*(uint64_t *)g[REG_RAX] >> 8) - body(0)) / 32, upto, at / 32);
    for (int i = 0; i < 3 && at >= 0; i++) n += snprintf(m + n, sizeof m - n, " slot %d %ld-%ld", past[at / 32][i].slot, past[at / 32][i].from, past[at / 32][i].to);
    m[n++] = '\n'; (void)!write(1, m, n);
#endif
    (void)si; _exit(2);
}
static void *run(void *x) {
    long me = (long)x, n = 0; uint32_t r = me * 7919 + 1;
    while (!over) {
        uint64_t e = atomic_load(&epoch); settle(); atomic_store(&seen[me], e);
        for (int i = 0; i < 200; i++) {
            r = r * 1103515245 + 12345; int s = (r >> 16) % SLOTS; uint32_t lo = atomic_load(&least[s]), got = ((uint32_t(*)(void))(mem + s * 8))();
            if (got < lo && bad++ < 8) { uint64_t w = atomic_load((_Atomic uint64_t *)(mem + s * 8)); uint8_t *to = mem + s * 8 + 5 + (int32_t)(w >> 8); printf("FAIL thread %ld slot %d: got version %u, everybody knew about %u. Memory says %u\n", me, s, got, lo, *(uint32_t *)(to + 1)); }
            n++;
        }
    }
    atomic_store(&seen[me], ~0ull); calls += n; return 0;
}
static void put(int i, uint32_t v) { uint8_t b[32]; memset(b, 0xCC, 32); b[0] = 0xB8; memcpy(b + 1, &v, 4); b[5] = 0xC3; memcpy(body(i), b, 32); }
static void aim(int s, int i) { int32_t d = body(i) - (mem + s * 8 + 5); uint64_t w = 0xCCCCCC00000000E9ull; w |= (uint64_t)(uint32_t)d << 8; atomic_store((_Atomic uint64_t *)(mem + s * 8), w); }
int main(int c, char **v) {
    int secs = c > 1 ? atoi(v[1]) : 10; T = c > 2 ? atoi(v[2]) : (int)sysconf(_SC_NPROCESSORS_ONLN) + 1; setbuf(stdout, 0); struct sigaction sa = { .sa_sigaction = trap, .sa_flags = SA_SIGINFO }; sigaction(SIGTRAP, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGSEGV, &sa, 0);
    mem = mmap(0, 4096 + BODIES * 32, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (mem == MAP_FAILED) { perror("mmap"); return 1; }
    int at[SLOTS], next = SLOTS; uint32_t ver = 1; for (int i = 0; i < SLOTS; i++) { put(i, ver); aim(i, i); at[i] = i; least[i] = ver; }
    static uint8_t used[BODIES]; memset(used, 1, SLOTS);
    pthread_t t[256]; for (long i = 0; i < T; i++) pthread_create(&t[i], 0, run, (void *)i);
    uint32_t r = 99; for (time_t e = time(0) + secs; time(0) < e;) {
        int s[8], old[8]; for (int k = 0; k < 8; k++) {
            again: r = r * 1103515245 + 12345; s[k] = (r >> 16) % SLOTS; for (int j = 0; j < k; j++) if (s[j] == s[k]) goto again;
            while (used[next]) next = (next + 1) % BODIES;
            ver++; past[next][2] = past[next][1]; past[next][1] = past[next][0]; past[next][0].slot = s[k]; past[next][0].from = swaps; past[next][0].to = 0; upto = next; put(next, ver); used[next] = 1; old[k] = at[s[k]]; at[s[k]] = next; aim(s[k], next); swaps++;
        }
        uint64_t want = atomic_fetch_add(&epoch, 1) + 1; for (int i = 0; i < T; i++) while (atomic_load(&seen[i]) < want) usleep(50);
        for (int k = 0; k < 8; k++) { atomic_store(&least[s[k]], *(uint32_t *)(body(at[s[k]]) + 1)); memset(body(old[k]), 0xCC, 32); used[old[k]] = 0; past[old[k]][0].to = swaps; }
    }
    over = 1; for (int i = 0; i < T; i++) pthread_join(t[i], 0);
    printf("%d threads, %ld swaps, %ld calls, %ld stale\n%s\n", T, swaps, calls, bad, bad ? "FAIL" : "jumps ok"); return bad != 0;
}
