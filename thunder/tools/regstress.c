// Every register is somebody's. Lots of threads fill all of theirs, get interrupted, moved, signalled and put to sleep, and look whether anything changed. Build on ThunderOS: gcc -O2 -mavx2 -static -pthread regstress.c
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
struct regs { uint64_t g[12]; uint8_t y[16][32]; };
static atomic_int over, fut; static atomic_long rounds, bad, sigs;
// Fill, do something for a while (or a system call), and write down what's there afterwards. how: 0 spin, else the call's number
static __attribute__((noinline)) void hold(struct regs *in, struct regs *out, long how, long n, void *p) {
    void *a[5] = { in, out, (void *)how, (void *)n, p }, *q = a;
    __asm__ volatile(
        "lea -128(%%rsp), %%rsp\n push %%rbp\n push %%rbx\n sub $64, %%rsp\n"
        ".irp i,0,8,16,24,32\n mov \\i(%%rax), %%rcx\n mov %%rcx, \\i(%%rsp)\n .endr\n mov (%%rsp), %%rax\n"
        ".irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n vmovdqu 96+32*\\i(%%rax), %%ymm\\i\n .endr\n"
        "mov (%%rax), %%rbx\n mov 8(%%rax), %%rbp\n mov 16(%%rax), %%r12\n mov 24(%%rax), %%r13\n mov 32(%%rax), %%r14\n mov 40(%%rax), %%r15\n mov 48(%%rax), %%r8\n mov 56(%%rax), %%r9\n mov 64(%%rax), %%r10\n mov 72(%%rax), %%rsi\n mov 80(%%rax), %%rdi\n mov 88(%%rax), %%rdx\n"
        "mov 16(%%rsp), %%rax\n test %%rax, %%rax\n jnz 2f\n mov 24(%%rsp), %%rcx\n 1: dec %%rcx\n jnz 1b\n jmp 3f\n"
        "2: cmp $202, %%rax\n jne 4f\n mov 32(%%rsp), %%rdi\n mov $128, %%esi\n mov $0, %%edx\n xor %%r10d, %%r10d\n 4: syscall\n"
        "3: mov 8(%%rsp), %%rax\n"
        "mov %%rbx, (%%rax)\n mov %%rbp, 8(%%rax)\n mov %%r12, 16(%%rax)\n mov %%r13, 24(%%rax)\n mov %%r14, 32(%%rax)\n mov %%r15, 40(%%rax)\n mov %%r8, 48(%%rax)\n mov %%r9, 56(%%rax)\n mov %%r10, 64(%%rax)\n mov %%rsi, 72(%%rax)\n mov %%rdi, 80(%%rax)\n mov %%rdx, 88(%%rax)\n"
        ".irp i,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n vmovdqu %%ymm\\i, 96+32*\\i(%%rax)\n .endr\n"
        "add $64, %%rsp\n pop %%rbx\n pop %%rbp\n lea 128(%%rsp), %%rsp\n"
        : "+a"(q) :: "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory", "cc",
           "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}
static void hit(int n) { (void)n; struct regs a, b; memset(&a, 0xEE, sizeof a); hold(&a, &b, 0, 50, 0); if (memcmp(&a, &b, sizeof a)) bad++; sigs++; }
static void *body(void *x) {
    uint64_t s = 0x9E3779B97F4A7C15ull * ((uint64_t)x + 1); struct regs in, out; long n = 0;
    while (!over) {
        for (unsigned i = 0; i < sizeof in / 8; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; ((uint64_t *)&in)[i] = s; }
        int k = (int)(s >> 60); long how = k < 9 ? 0 : k < 12 ? SYS_sched_yield : k < 14 ? SYS_gettid : SYS_futex; if (how == SYS_futex) { in.g[8] = 0; in.g[9] = 128; in.g[10] = (uint64_t)&fut; in.g[11] = 0; }
        hold(&in, &out, how, 200 + (long)(s >> 20 & 0x3FFF), &fut);
        if (memcmp(&in, &out, sizeof in)) { if (bad++ < 6) for (unsigned i = 0; i < sizeof in / 8; i++) if (((uint64_t *)&in)[i] != ((uint64_t *)&out)[i]) { printf("FAIL thread %ld call %ld: %s%d was %lx is %lx\n", (long)x, how, i < 12 ? "general " : "ymm", i < 12 ? (int)i : (int)(i - 12) / 4, ((uint64_t *)&in)[i], ((uint64_t *)&out)[i]); break; } }
        n++;
    }
    rounds += n; return 0;
}
int main(int c, char **v) {
    int secs = c > 1 ? atoi(v[1]) : 10, T = (int)sysconf(_SC_NPROCESSORS_ONLN) * 4; pthread_t t[256]; setbuf(stdout, 0); if (T > 256) T = 256; signal(SIGUSR1, hit);
    for (long i = 0; i < T; i++) pthread_create(&t[i], 0, body, (void *)i);
    unsigned r = 1; for (time_t e = time(0) + secs; time(0) < e;) { for (int i = 0; i < 8; i++) { syscall(SYS_futex, &fut, 129, 4, 0, 0, 0); usleep(200); } r = r * 1103515245 + 12345; pthread_kill(t[(r >> 16) % T], SIGUSR1); }
    over = 1; fut = 1; for (int i = 0; i < T; i++) { syscall(SYS_futex, &fut, 129, 1 << 20, 0, 0, 0); while (pthread_tryjoin_np(t[i], 0)) { syscall(SYS_futex, &fut, 129, 1 << 20, 0, 0, 0); usleep(500); } }
    printf("%d threads, %ld rounds, %ld signals, %ld wrong\n%s\n", T, rounds, sigs, bad, bad ? "FAIL" : "registers ok"); return bad != 0;
}
