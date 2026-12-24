// Eight threads doing everything to memory at once, and checking every byte they get back. Says "mm ok" or what went wrong.
typedef unsigned long u64; typedef unsigned int u32; typedef unsigned char u8;
static long sc(long n, long a, long b, long c, long d, long e, long f) { register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f; __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory"); return n; }
#define S(n, a, b, c) sc(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define MAP(at, n, prot, fl) ((char *)sc(9, (long)(at), (long)(n), prot, fl, -1, 0))
#define T 8
static char stacks[T][65536] __attribute__((aligned(4096)));
static volatile u32 tids[T], stop, bad; static volatile u64 sum[512] __attribute__((aligned(4096))), mine[T], ops[T]; static volatile u64 taken; static const char path[] = "/tmp/mmstress.dat";
void *memset(void *d, int c, u64 n) { char *p = d; while (n--) *p++ = (char)c; return d; }
static void put(const char *s) { u64 n = 0; while (s[n]) n++; S(1, 1, s, n); }
static void hex(u64 v) { char b[19]; for (int i = 0; i < 16; i++) b[i] = "0123456789abcdef"[v >> (60 - i * 4) & 15]; b[16] = ' '; b[17] = 0; put(b); }
static void fail(const char *w, u64 a, u64 b, u64 c) { if (__atomic_exchange_n(&bad, 1, 5)) return; put("mm FAIL "); put(w); put(" "); hex(a); hex(b); hex(c); put("\n"); }
static u64 now(void) { u64 t[2]; S(228, 1, t, 0); return t[0] * 1000000000ul + t[1]; }
static u64 rnd(u64 *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
#define TAG(id, p, k) ((u64)(id) << 56 | (u64)(p) << 8 | (k))
static void fill(char *p, u64 n, int id, u64 key) { for (u64 i = 0; i < n; i += 4096) { u64 *q = (u64 *)(p + i); q[0] = TAG(id, i, key & 255); q[511] = ~q[0]; q[77] = q[0] * 3; } }
static int same(char *p, u64 n, int id, u64 key) { for (u64 i = 0; i < n; i += 4096) { u64 *q = (u64 *)(p + i), w = TAG(id, i, key & 255); if (q[0] != w || q[511] != ~w || q[77] != w * 3) return 0; } return 1; }
static int zero(char *p, u64 n) { for (u64 i = 0; i < n; i += 4096) { u64 *q = (u64 *)(p + i); for (int k = 0; k < 512; k += 7) if (q[k]) return 0; if (q[511]) return 0; } return 1; }
static void job(long id) {
    u64 s = 88172645463325252ul + (u64)id * 7919, k = 0; int fd = (int)S(2, path, 0, 0); char *keep[8] = { 0 }; u64 kn[8], kk[8]; static char buf[T][8192] __attribute__((aligned(64)));
    while (!stop && !bad) {
        u64 r = rnd(&s), n = ((r >> 8) % 70 + 1) * 4096; int slot = (int)(r >> 32 & 7); k++; ops[id]++;
        // counting on a page that forks keep turning copy-on-write
        for (int i = 0; i < 4; i++) { __atomic_add_fetch(&sum[(r >> (i * 9)) & 511], 1, 5); mine[id]++; }
        if (keep[slot]) { if (!same(keep[slot], kn[slot], (int)id, kk[slot])) return fail("a mapping changed by itself", (u64)id, (u64)keep[slot], k); if (S(11, keep[slot], kn[slot], 0)) return fail("munmap", (u64)id, 0, 0); keep[slot] = 0; }
        char *p = MAP(0, n, 3, 0x22); if ((u64)p > -4096ul) return fail("mmap", (u64)id, (u64)-(long)p, n);
        if (!zero(p, n)) return fail("new memory wasn't empty", (u64)id, (u64)p, n);
        fill(p, n, (int)id, k);
        switch (r >> 40 & 15) {
        case 0: if (S(28, p, n, 4)) return fail("madvise", (u64)id, 0, 0); if (!zero(p, n)) return fail("given back but still there", (u64)id, (u64)p, n); fill(p, n, (int)id, k); break;
        case 1: S(10, p, n, 1); if (!same(p, n, (int)id, k)) return fail("read-only lost it", (u64)id, (u64)p, n); if (S(0, fd, p, 64) != -14) return fail("the kernel wrote to read-only memory", (u64)id, (u64)p, 0); S(10, p, n, 3); break;
        case 2: { char *q = (char *)sc(25, (long)p, (long)n, (long)n * 2, 1, 0, 0); if ((u64)q > -4096ul) return fail("mremap", (u64)id, (u64)-(long)q, n); if (!same(q, n, (int)id, k) || !zero(q + n, n)) return fail("moved and broken", (u64)id, (u64)q, n); p = q; fill(p, n * 2, (int)id, k); n *= 2; break; }
        case 3: if (n > 8192) { S(11, p + 4096, 4096, 0); char *q = MAP(p + 4096, 4096, 3, 0x100022); if ((long)q == -17) { taken++; S(11, p, 4096, 0); S(11, p + 8192, n - 8192, 0); continue; } if (q != p + 4096 || !zero(q, 4096)) return fail("a hole filled wrong", (u64)id, (u64)q, 0); fill(p, n, (int)id, k); } break;
        case 4: { long c = S(57, 0, 0, 0); if (!c) { int ok = same(p, n, (int)id, k); fill(p, n, 99, k); S(231, ok && same(p, n, 99, k) ? 0 : 1, 0, 0); } int st = 0; if (c < 0 || S(61, c, &st, 0) != c || st) return fail("fork", (u64)id, (u64)c, (u64)st); if (!same(p, n, (int)id, k)) return fail("the child wrote on us", (u64)id, (u64)p, n); break; }
        case 5: { u64 at = r % 60; long g = sc(17, fd, (long)buf[id], 8192, (long)at * 4096, 0, 0); if (g != 8192 || !same(buf[id], 0, 0, 0) || *(u64 *)buf[id] != TAG(7, at * 4096, 1) || *(u64 *)(buf[id] + 4096) != TAG(7, at * 4096 + 4096, 1)) return fail("file", (u64)id, at, (u64)g); break; }
        case 6: { int f2 = (int)S(2, path, 0, 0); char *q = (char *)sc(9, 0, 64 * 4096, 3, 2, f2, 0); S(3, f2, 0, 0); if ((u64)q > -4096ul || !same(q, 64 * 4096, 7, 1)) return fail("mapped file", (u64)id, (u64)q, 0); fill(q, 16384, (int)id, k); if (!same(q, 16384, (int)id, k) || !same(q + 16384 - 16384 % 4096, 0, 0, 0)) return fail("private copy", (u64)id, 0, 0); S(11, q, 64 * 4096, 0); break; }
        }
        if (!same(p, n, (int)id, k)) return fail("memory changed", (u64)id, (u64)p, n);
        if (r >> 50 & 1) { keep[slot] = p; kn[slot] = n; kk[slot] = k; } else if (S(11, p, n, 0)) return fail("munmap", (u64)id, 1, 0);
    }
}
__attribute__((naked)) static long spawn(long fl, void *sp, volatile u32 *tid) { __asm__("mov $56, %eax\n mov %rdx, %r10\n syscall\n test %rax, %rax\n jnz 1f\n xor %ebp, %ebp\n pop %rdi\n pop %rax\n call *%rax\n mov $60, %eax\n xor %edi, %edi\n syscall\n1: ret"); }
__attribute__((used)) static void start(long *sp) {
    u64 secs = 10; if (sp[0] > 1) { secs = 0; for (char *a = (char *)sp[2]; *a; a++) secs = secs * 10 + (u64)(*a - '0'); }
    char *b = MAP(0, 64 * 4096, 3, 0x22); fill(b, 64 * 4096, 7, 1); int fd = (int)S(2, path, 01102, 0600); S(1, fd, b, 64 * 4096);
    for (long i = 0; i < T; i++) { tids[i] = 1; u64 *q = (u64 *)(stacks[i] + 65536 - 32); q[0] = (u64)i; q[1] = (u64)job; spawn(0x1250F00, q, &tids[i]); }
    u64 end = now() + secs * 1000000000; while (now() < end && !bad) { u64 t[2] = { 0, 50000000 }; S(35, t, 0, 0); }
    stop = 1; for (int i = 0; i < T; i++) { u32 v; while ((v = tids[i])) { u64 l[2] = { 0, 20000000 }; sc(202, (long)&tids[i], 0, v, (long)l, 0, 0); } }
    u64 x = 0, y = 0, o = 0; for (int i = 0; i < 512; i++) x += sum[i]; for (int i = 0; i < T; i++) { y += mine[i]; o += ops[i]; }
    if (x != y) fail("counts went missing", x, y, 0);
    S(87, path, 0, 0); put(bad ? "mm bad\n" : "mm ok "); if (!bad) { hex(o); put("rounds, somebody else got the hole "); hex(taken); put("\n"); } S(231, bad, 0, 0);
}
__attribute__((naked, used)) void _start(void) { __asm__("xor %ebp, %ebp\n mov %rsp, %rdi\n and $-16, %rsp\n call start\n hlt"); }
