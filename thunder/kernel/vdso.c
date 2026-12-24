// Clock reads without entering the kernel. The data page sits right below us.
typedef unsigned long u64; typedef unsigned u32;
struct vdata { volatile u32 seq, pad; u64 tsc0, mul, wall; };
struct ts { long s, n; };
extern const char __ehdr_start[] __attribute__((visibility("hidden")));
#define D ((const struct vdata *)(__ehdr_start - 4096))
static inline long sys2(long n, long a, long b) { long r; __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b) : "rcx", "r11", "memory"); return r; }
static u64 now(int wall) {
    const struct vdata *d = D; u32 s, a, dx; u64 r;
    do {
        s = d->seq;
        __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(dx));
        r = (u64)((unsigned __int128)(((u64)dx << 32 | a) - d->tsc0) * d->mul >> 32) + (wall ? d->wall : 0);
    } while (s != d->seq || (s & 1));
    return r;
}
int __vdso_clock_gettime(int c, struct ts *t) {
    if (c == 0 || c == 5 || c == 11 || c == 1 || c == 4 || c == 6 || c == 7) {
        u64 n = now(c == 0 || c == 5 || c == 11);
        t->s = (long)(n / 1000000000); t->n = (long)(n % 1000000000);
        return 0;
    }
    return (int)sys2(228, c, (long)t);
}
int __vdso_gettimeofday(struct ts *t, int *z) {
    if (t) { u64 n = now(1); t->s = (long)(n / 1000000000); t->n = (long)(n % 1000000000 / 1000); }
    if (z) z[0] = z[1] = 0;
    return 0;
}
long __vdso_time(long *t) { long n = (long)(now(1) / 1000000000); if (t) *t = n; return n; }
int __vdso_clock_getres(int c, struct ts *t) { if (c > 11) return (int)sys2(229, c, (long)t); if (t) { t->s = 0; t->n = 1; } return 0; }
