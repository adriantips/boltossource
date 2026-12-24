// Threads that open, read, close, rename and delete the same few files, dup2 over each other's numbers, and push checked bytes through shared pipes.
typedef unsigned long u64; typedef unsigned int u32;
static long sc(long n, long a, long b, long c, long d, long e, long f) { register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f; __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return n; }
#define S(n, a, b, c) sc(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define T 12
static char stacks[T][65536] __attribute__((aligned(4096)));
static volatile u32 tids[T], stop, bad; static volatile u64 n[T * 16]; static int pp[3][2];
static volatile u64 sum[3][2];
void *memset(void *d, int c, u64 k) { char *p = d; while (k--) *p++ = (char)c; return d; }
void *memcpy(void *d, const void *s, u64 k) { char *p = d; const char *q = s; while (k--) *p++ = *q++; return d; }
static void put(const char *s) { u64 k = 0; while (s[k]) k++; S(1, 1, s, k); }
static void num(u64 v) { char b[24]; int i = 23; b[i] = 0; do b[--i] = (char)('0' + v % 10); while (v /= 10); put(b + i); put(" "); }
static void oops(const char *s, long v) { if (__atomic_add_fetch(&bad, 1, 5) < 12) { put(s); put(" "); if (v < 0) { put("-"); v = -v; } num((u64)v); put("\n"); } }
static u64 now(void) { u64 t[2]; S(228, 1, t, 0); return t[0] * 1000000000ul + t[1]; }
static void nm(char *d, int k) { memcpy(d, "/tmp/fsX", 9); d[7] = (char)('a' + k); }
static void job(long i) {
    u64 s = 99 + (u64)i * 7919; char a[16], b[16]; static char big[T][20480] __attribute__((aligned(4096))); char *z = big[i];
    while (!stop) {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        int k = (int)(s >> 20) % 4; nm(a, k);
        if (i < 5) {                       // a file named x is all x, whoever made it and whenever
            long f = S(2, a, 0, 0); if (f < 0) { if (f != -2) oops("open", f); }
            else { char c[64]; long r = S(0, f, c, 64); for (long j = 0; j < r; j++) if (c[j] != 'a' + k) { oops("wrong file", c[j]); break; } if (r < 0) oops("read", r); u64 st[18]; if (S(5, f, st, 0)) oops("fstat", 0); long e = S(3, f, 0, 0); if (e) oops("close", e); }
        } else if (i == 5) { memcpy(b, "/tmp/fsX", 9); b[7] = 'z'; long f = S(2, b, 0101 | 01000, 0644); char c[64]; memset(c, 'a' + k, 64); S(1, f, c, 64); S(3, f, 0, 0); S(82, b, a, 0); if (!(s & 7)) S(87, a, 0, 0); }
        else if (i == 6) { long f = S(2, "/etc/passwd", 0, 0); long g = S(33, f, 700 + (s & 3), 0); if (g < 700 || g > 703) oops("dup2", g); S(3, f, 0, 0); S(3, g, 0, 0); }
        else if (i == 7) { long p = S(57, 0, 0, 0); if (!p) S(231, 0, 0, 0); if (p < 0) oops("fork", p); int st; if (S(61, p, &st, 0) != p) oops("wait", 0); }
        else { int q = (int)i & 1; u64 len = 1 + (s >> 8) % (s & 64 ? 19999 : 300); if (i < 10) { u64 x = 0; for (u64 j = 0; j < len; j++) x += (unsigned char)(z[j] = (char)(s >> (j & 31))); long r = S(1, pp[q][1], z, len); if (r != (long)len) { oops("pipe write", r); continue; } __atomic_add_fetch(&sum[q][0], x, 5); }
               else { if (!(s & 15)) S(28, (u64)z & ~4095ul, 16384, 4); long r = S(0, pp[q][0], z, len); if (r < 0) oops("pipe read", r); u64 x = 0; for (long j = 0; j < r; j++) x += (unsigned char)z[j]; __atomic_add_fetch(&sum[q][1], x, 5); } }
        n[i * 16]++;
    }
}
__attribute__((naked)) static long spawn(long fl, void *sp, volatile u32 *tid) { __asm__("mov $56, %eax\n mov %rdx, %r10\n syscall\n test %rax, %rax\n jnz 1f\n xor %ebp, %ebp\n pop %rdi\n pop %rax\n call *%rax\n mov $60, %eax\n xor %edi, %edi\n syscall\n1: ret"); }
__attribute__((used)) static void start(void) {
    for (int i = 0; i < 2; i++) S(22, pp[i], 0, 0);
    for (long i = 0; i < T; i++) { tids[i] = 1; u64 *q = (u64 *)(stacks[i] + 65536 - 32); q[0] = (u64)i; q[1] = (u64)job; spawn(0x1250F00, q, &tids[i]); }
    u64 was[T] = { 0 }, end = now() + 10000000000ul, look = now() + 3000000000ul;
    while (now() < end) { u64 t[2] = { 0, 50000000 }; S(35, t, 0, 0); if (now() > look) { look += 3000000000ul; for (int i = 0; i < T; i++) { if (n[i * 16] == was[i]) oops("stuck", i); was[i] = n[i * 16]; } } }
    stop = 1; u64 t[2] = { 0, 500000000 }; S(35, t, 0, 0);
    for (int q = 0; q < 2; q++) { S(72, pp[q][0], 4, 2048); static char d[70000]; long r; u64 x = 0; while ((r = S(0, pp[q][0], d, 70000)) > 0) for (long j = 0; j < r; j++) x += (unsigned char)d[j]; S(35, t, 0, 0); while ((r = S(0, pp[q][0], d, 70000)) > 0) for (long j = 0; j < r; j++) x += (unsigned char)d[j]; if (sum[q][0] != sum[q][1] + x) oops("bytes lost in pipe", (long)(sum[q][0] - sum[q][1] - x)); }
    put(bad ? "files BAD " : "files ok "); for (int i = 0; i < T; i++) num(n[i * 16]); put("\n"); S(231, bad != 0, 0, 0);
}
__attribute__((naked, used)) void _start(void) { __asm__("xor %ebp, %ebp\n and $-16, %rsp\n call start\n hlt"); }
