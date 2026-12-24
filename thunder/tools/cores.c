// What happens when 1, 4 or 8 cores want the kernel at once. ns per operation, all cores together, so lower with more cores is what we're after.
// No libc and nobody's headers: just our own call numbers.
typedef unsigned long u64; typedef unsigned int u32;
static long sc(long n, long a, long b, long c, long d, long e, long f) { register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f; __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return n; }
#define S(n, a, b, c) sc(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define MAXT 16
static char stacks[MAXT][16384] __attribute__((aligned(64)));
static struct { volatile u32 tid; volatile u64 n; char pad[116]; } w[MAXT] __attribute__((aligned(128)));
static volatile int go, stop, kind; static volatile u32 mu, turn[MAXT * 32]; static int pp[MAXT][2]; static u64 shared; static const char path[] = "/tmp/cores.dat";
void *memset(void *d, int c, u64 n) { char *p = d; while (n--) *p++ = (char)c; return d; }
static u64 now(void) { u64 t[2]; S(228, 1, t, 0); return t[0] * 1000000000ul + t[1]; }
static void nap(u64 ns) { u64 t[2] = { ns / 1000000000, ns % 1000000000 }; S(35, t, 0, 0); }
static void put(const char *s) { u64 n = 0; while (s[n]) n++; S(1, 1, s, n); }
static void num(u64 v, int wide) { char b[24]; int i = 23; b[i] = 0; do b[--i] = (char)('0' + v % 10); while (v /= 10); while (23 - i < wide) b[--i] = ' '; put(b + i); }
static void lock(void) { u32 z = 0; if (__atomic_compare_exchange_n(&mu, &z, 1, 0, 2, 0)) return; while (__atomic_exchange_n(&mu, 2, 2)) S(202, &mu, 128, 2); }
static void unlock(void) { if (__atomic_exchange_n(&mu, 0, 3) == 2) S(202, &mu, 129, 1); }
static void job(long i) {
    char b[4096]; int fd = (int)S(2, path, 0, 0); u64 n = 0; long st[24];
    while (!go) S(24, 0, 0, 0);
    while (!stop) {
        switch (kind) {
        case 0: S(110, 0, 0, 0); break;
        case 1: lock(); shared++; unlock(); break;
        case 2: sc(17, fd, (long)b, 4096, (long)(n & 255) * 4096, 0, 0); break;
        case 3: S(4, path, st, 0); break;
        case 4: S(3, S(2, path, 0, 0), 0, 0); break;
        case 5: { char *p = (char *)sc(9, 0, 65536, 3, 0x22, -1, 0); for (int k = 0; k < 65536; k += 4096) p[k] = 1; S(11, p, 65536, 0); break; }
        case 6: { char *p = (char *)sc(9, 0, 1 << 20, 3, 0x22, -1, 0); for (int k = 0; k < 1 << 20; k += 4096) p[k] = 1; S(11, p, 1 << 20, 0); n += 255; break; }
        case 7: { char c = 1; S(1, pp[i][1], &c, 1); S(0, pp[i][0], &c, 1); break; }
        case 8: { volatile u32 *t = &turn[(i & ~1) * 32]; u32 me = (u32)i & 1; while (*t % 2 != me && !stop) { u32 v = *t; u64 lim[2] = { 0, 20000000 }; if (v % 2 != me) sc(202, (long)t, 128, v, (long)lim, 0, 0); } __atomic_add_fetch(t, 1, 5); S(202, t, 129, 1); break; }
        case 9: { long k = S(57, 0, 0, 0); if (!k) S(231, 0, 0, 0); S(61, k, 0, 0); break; }
        }
        n++;
    }
    w[i].n = n; S(3, fd, 0, 0);
}
__attribute__((naked)) static long spawn(long fl, void *sp, volatile u32 *tid) { __asm__("mov $56, %eax\n mov %rdx, %r10\n syscall\n test %rax, %rax\n jnz 1f\n xor %ebp, %ebp\n pop %rdi\n pop %rax\n call *%rax\n mov $60, %eax\n xor %edi, %edi\n syscall\n1: ret"); }
static void run(const char *name, int k) {
    put(name);
    for (int T = 1; T <= 8; T = T == 1 ? 4 : T * 2) {
        kind = k; go = stop = 0; for (int i = 0; i < T; i++) { turn[i * 32] = 0; w[i].tid = 1; w[i].n = 0; u64 *sp = (u64 *)(stacks[i] + 16384 - 32); sp[0] = (u64)i; sp[1] = (u64)job; spawn(0x1250F00, sp, &w[i].tid); }
        nap(20000000); u64 a = now(); go = 1; nap(300000000); stop = 1; u64 e = now(), s = 0;
        for (int i = 0; i < T; i++) { u32 v; while ((v = w[i].tid)) { S(202, &w[i].tid, 1, 64); u64 lim[2] = { 0, 20000000 }; sc(202, (long)&w[i].tid, 0, v, (long)lim, 0, 0); } s += w[i].n; }
        num(s ? (e - a) / s : 0, 10);
    }
    put("\n");
}
__attribute__((used)) static void start(void) {
    char *b = (char *)sc(9, 0, 1 << 20, 3, 0x22, -1, 0); memset(b, 1, 1 << 20); int fd = (int)S(2, path, 0102, 0600); S(1, fd, b, 1 << 20);
    for (int i = 0; i < MAXT; i++) S(293, pp[i], 0, 0);
    put("cores                       x1        x4        x8\n");
    static const char *const nm[] = { "getppid           ", "one shared mutex  ", "read 4K, same file", "stat, same file   ", "open and close    ", "map 64K and unmap ", "page fault        ", "pipe, one each    ", "futex, in pairs   ", "fork, exit, wait  " };
    for (int k = 0; k < 10; k++) run(nm[k], k);
    put("cores done\n"); S(87, path, 0, 0); S(231, 0, 0, 0);
}
__attribute__((naked, used)) void _start(void) { __asm__("xor %ebp, %ebp\n and $-16, %rsp\n call start\n hlt"); }
