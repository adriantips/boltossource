// Hunts for lost wakeups: pairs passing a turn back and forth with no timeout, sleepers with one, a crowd on one lock, and signals flying at all of them. If anybody sleeps through their turn, the counts stop.
typedef unsigned long u64; typedef unsigned int u32;
static long sc(long n, long a, long b, long c, long d, long e, long f) { register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f; __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return n; }
#define S(n, a, b, c) sc(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define T 14
static char stacks[T][32768] __attribute__((aligned(4096)));
static volatile u32 tids[T], real[T], stop, mu, turn[T * 32]; static volatile u64 n[T * 16], in, sigs; static int pp[4][2];
void *memset(void *d, int c, u64 k) { char *p = d; while (k--) *p++ = (char)c; return d; }
static void put(const char *s) { u64 k = 0; while (s[k]) k++; S(1, 1, s, k); }
static void num(u64 v) { char b[24]; int i = 23; b[i] = 0; do b[--i] = (char)('0' + v % 10); while (v /= 10); put(b + i); put(" "); }
static u64 now(void) { u64 t[2]; S(228, 1, t, 0); return t[0] * 1000000000ul + t[1]; }
static void hit(int s) { (void)s; __atomic_add_fetch(&sigs, 1, 5); }
__attribute__((naked)) static void back(void) { __asm__("mov $15, %eax\n syscall"); }
static void job(long i) {
    real[i] = (u32)S(186, 0, 0, 0); u64 s = 77 + (u64)i;
    while (!stop) {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        if (i < 6) { volatile u32 *t = &turn[(i / 2) * 32]; u32 me = (u32)i & 1, v; while ((v = *t) % 2 != me && !stop) sc(202, (long)t, 128, v, 0, 0, 0); if (stop) break; __atomic_add_fetch(t, 1, 5); S(202, t, 129, 1); }
        else if (i < 10) { u32 z = 0; if (!__atomic_compare_exchange_n(&mu, &z, 1, 0, 5, 5)) while (__atomic_exchange_n(&mu, 2, 5)) sc(202, (long)&mu, 128, 2, 0, 0, 0); if (in++) put("two at once\n"); for (volatile int k = 0; k < 50; k++) { } in--; if (__atomic_exchange_n(&mu, 0, 5) == 2) S(202, &mu, 129, 1); }
        else if (i < 12) { u64 l[2] = { 0, s % 900000 }; u32 q = 0; u64 a = now(); long r = sc(202, (long)&q, 128, 0, (long)l, 0, 0); u64 d = now() - a; if (r != -110 && r != -4) put("odd answer\n"); if (r == -110 && d < l[1]) put("woke early\n"); if (d > 3000000000ul) put("overslept\n"); }
        else { char c = 1; int k = (int)i - 12; if (S(1, pp[k][1], &c, 1) == 1) while (S(0, pp[k][0], &c, 1) == -4 && !stop) { } }
        n[i * 16]++;
    }
}
__attribute__((naked)) static long spawn(long fl, void *sp, volatile u32 *tid) { __asm__("mov $56, %eax\n mov %rdx, %r10\n syscall\n test %rax, %rax\n jnz 1f\n xor %ebp, %ebp\n pop %rdi\n pop %rax\n call *%rax\n mov $60, %eax\n xor %edi, %edi\n syscall\n1: ret"); }
__attribute__((used)) static void start(void) {
    struct { void *fn; u64 fl; void *rest; u64 mask; } a = { hit, 0x14000000, back, 0 }; sc(13, 10, (long)&a, 0, 8, 0, 0); for (int i = 0; i < 4; i++) S(22, pp[i], 0, 0);
    for (long i = 0; i < T; i++) { tids[i] = 1; u64 *q = (u64 *)(stacks[i] + 32768 - 32); q[0] = (u64)i; q[1] = (u64)job; spawn(0x1250F00, q, &tids[i]); }
    u64 was[T] = { 0 }, end = now() + 12000000000ul, look = now() + 2000000000ul; int stuck = 0, me = (int)S(39, 0, 0, 0), k = 0;
    while (now() < end) {
        u64 t[2] = { 0, 300000 }; S(35, t, 0, 0); if (real[k % T]) S(234, me, real[k % T], 10); k++;
        if (now() > look) { look += 2000000000ul; for (int i = 0; i < T; i++) { if (n[i * 16] == was[i]) { stuck++; put("stuck: "); num((u64)i); put("\n"); } was[i] = n[i * 16]; } }
    }
    stop = 1; for (int i = 0; i < T; i++) { turn[i * 32]++; S(202, &turn[i * 32], 129, 99); }
    put(stuck ? "wake BAD " : "wake ok "); for (int i = 0; i < T; i += 2) num(n[i * 16]); put("signals "); num(sigs); put("\n"); S(231, stuck != 0, 0, 0);
}
__attribute__((naked, used)) void _start(void) { __asm__("xor %ebp, %ebp\n and $-16, %rsp\n call start\n hlt"); }
