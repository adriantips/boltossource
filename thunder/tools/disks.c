// How fast is it, and does it give back what it got? Works on a disk or on a file.
//   disks speed PATH [MB]     disks some PATH THREADS     disks check PATH MB SECONDS [THREADS] [SEED]
// check: every thread owns a part, writes odd lengths at odd places and remembers what it wrote. Every sector says which one it is and which version.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
typedef uint64_t u64; typedef uint32_t u32;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static u64 mix(u64 x) { x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; return x ^ x >> 31; }
static u64 rnd(u64 *s) { *s += 0x9E3779B97F4A7C15ull; return mix(*s); }
static void drop(void) { int f = open("/proc/sys/vm/drop_caches", O_WRONLY); if (f >= 0) { (void)!write(f, "3\n", 2); close(f); } }
static const char *path; static int bad; static u64 total; static double until;

// ---- speed
static u64 size_of(int f) { return (u64)lseek(f, 0, SEEK_END); }
static struct { int n; u64 did; double worst; } job[64];
static void *little(void *a) {
    int k = (int)(long)a, f = open(path, O_RDONLY); u64 s = (u64)k * 77 + 5, z = size_of(f) / 4096; char b[4096]; posix_fadvise(f, 0, 0, POSIX_FADV_RANDOM); job[k].did = 0; job[k].worst = 0;
    while (now() < until) { double t = now(); if (pread(f, b, 4096, (off_t)(rnd(&s) % z * 4096)) != 4096) { printf("read failed: %s\n", strerror(errno)); bad = 1; break; } t = now() - t; if (t > job[k].worst) job[k].worst = t; job[k].did++; }
    close(f); return 0;
}
static void many(int n) {
    pthread_t t[64]; drop(); double t0 = now(), w = 0; until = t0 + 3; for (int i = 0; i < n; i++) pthread_create(&t[i], 0, little, (void *)(long)i); u64 sum = 0; for (int i = 0; i < n; i++) { pthread_join(t[i], 0); sum += job[i].did; if (job[i].worst > w) w = job[i].worst; }
    double d = now() - t0; printf("  4 KB anywhere, %2d at once: %7.0f a second, %.2f ms each, worst %.1f ms\n", n, (double)sum / d, d * n * 1000 / (double)sum, w * 1000); fflush(stdout);
}
static int speed(u64 mb) {
    struct stat st; int f = open(path, O_RDWR | O_CREAT, 0644); if (f < 0 || fstat(f, &st)) { perror(path); return 1; }
    u64 z = S_ISBLK(st.st_mode) ? size_of(f) : ~0ull, want = mb << 20; if (want > z) want = z & ~0xFFFFFull; static char b[1 << 20]; for (u64 i = 0; i < sizeof b / 8; i++) ((u64 *)b)[i] = mix(i);
    double t = now(); for (u64 a = 0; a < want; a += sizeof b) if (pwrite(f, b, sizeof b, (off_t)a) != sizeof b) { perror("write"); return 1; }
    double u = now(); if (fsync(f)) { perror("fsync"); bad = 1; } double e = now(); printf("  writing it all:   %6.0f MB/s  (%.2f s, %.2f of them for the fsync)\n", (double)(want >> 20) / (e - t), e - t, e - u); fflush(stdout);
    drop(); t = now(); for (u64 a = 0; a < want; a += sizeof b) if (pread(f, b, sizeof b, (off_t)a) != sizeof b) { perror("read"); return 1; } e = now(); printf("  reading it all:   %6.0f MB/s, a MB at a time\n", (double)(want >> 20) / (e - t)); fflush(stdout);
    drop(); lseek(f, 0, SEEK_SET); t = now(); u64 got = 0; while (got < want / 2) { long r = read(f, b, 16384); if (r <= 0) break; got += (u64)r; } e = now(); printf("  reading half:     %6.0f MB/s, 16 KB at a time\n", (double)(got >> 20) / (e - t)); fflush(stdout);
    drop(); volatile char *m = mmap(0, want / 2, PROT_READ, MAP_SHARED, f, 0); if (m != MAP_FAILED) { u64 s = 0; t = now(); for (u64 a = 0; a < want / 2; a += 4096) s += (u64)m[a]; e = now(); printf("  mapped, half:     %6.0f MB/s\n", (double)(want >> 21) / (e - t)); munmap((void *)m, want / 2); (void)s; } fflush(stdout);
    many(1); many(8); many(32);
    u64 s = 9, n = 0; t = now(); while (now() - t < 3) { memset(b, (int)n, 4096); if (pwrite(f, b, 4096, (off_t)(rnd(&s) % (want / 4096) * 4096)) != 4096 || fdatasync(f)) { perror("write"); bad = 1; break; } n++; } e = now();
    printf("  4 KB and be sure: %6.0f a second\n", (double)n / (e - t)); close(f); return bad;
}

// ---- check
struct part { pthread_t t; int k; u64 at, n, seed, did; u32 *ver; };
static void fill(u64 *b, u64 no, u32 v) { b[0] = no; b[1] = v; u64 s = no * 1000003 + v; for (int i = 2; i < 64; i++) b[i] = mix(s + (u64)i); }
static int right(const u64 *b, u64 no, u32 v) { if (b[0] != no || b[1] != v) return 0; u64 s = no * 1000003 + v; for (int i = 2; i < 64; i++) if (b[i] != mix(s + (u64)i)) return 0; return 1; }
static void look(struct part *p, const u64 *b, u64 no, u64 n, const char *how) {
    for (u64 i = 0; i < n && !bad; i++) if (!right(b + i * 64, no + i, p->ver[no + i - p->at])) { bad = 1; printf("disks FAIL: %s, sector %lu says it's %lu version %lu, not version %u\n", how, (unsigned long)(no + i), (unsigned long)b[i * 64], (unsigned long)b[i * 64 + 1], p->ver[no + i - p->at]); fflush(stdout); }
}
static void *worker(void *a) {
    struct part *p = a; enum { MOST = 2048 }; u64 *b = aligned_alloc(4096, MOST * 512); int f = open(path, O_RDWR), fd = open(path, O_RDWR | O_DIRECT); if (f < 0) { perror(path); bad = 1; return 0; } if (fd < 0) fd = f;
    for (u64 i = 0; i < p->n && !bad; i += MOST) { u64 n = p->n - i < MOST ? p->n - i : MOST; for (u64 k = 0; k < n; k++) { p->ver[i + k] = 1; fill(b + k * 64, p->at + i + k, 1); } if (pwrite(f, b, n * 512, (off_t)((p->at + i) * 512)) != (long)(n * 512)) { printf("disks FAIL: write, %s\n", strerror(errno)); bad = 1; } }
    while (now() < until && !bad) {
        u64 r = rnd(&p->seed), n = r % 5 == 0 ? 1 + (r >> 8) % MOST : r % 5 < 3 ? 1 + (r >> 8) % 64 : 8 * (1 + (r >> 8) % 8), at = (r >> 24) % p->n; if (n > p->n) n = p->n; if (at + n > p->n) at = p->n - n; int what = (int)((r >> 50) % 100), g = (r >> 60) % 4 ? f : fd;
        if (g == fd) { at &= ~7ull; n = (n + 7) & ~7ull; if (at + n > p->n) continue; }
        if (what < 45) { for (u64 k = 0; k < n; k++) fill(b + k * 64, p->at + at + k, ++p->ver[at + k]); long w = pwrite(g, b, n * 512, (off_t)((p->at + at) * 512)); if (w != (long)(n * 512)) { printf("disks FAIL: write of %lu gave %ld, %s\n", (unsigned long)n * 512, w, strerror(errno)); bad = 1; } }
        else if (what < 90) { long w = pread(g, b, n * 512, (off_t)((p->at + at) * 512)); if (w != (long)(n * 512)) { printf("disks FAIL: read of %lu gave %ld, %s\n", (unsigned long)n * 512, w, strerror(errno)); bad = 1; } else look(p, b, p->at + at, n, "reading"); }
        else if (what < 93) { if (fsync(f)) { printf("disks FAIL: fsync, %s\n", strerror(errno)); bad = 1; } }
        else if (what < 98) posix_fadvise(f, (off_t)((p->at + at) * 512), (off_t)(n * 4096), POSIX_FADV_DONTNEED);
        else if (what < 99 && p->k == 0) drop();
        else { u64 o = (p->at + at) * 512 & ~4095ull, l = 4096 * 64; if (o + l <= (p->at + p->n) * 512 && o >= p->at * 512) { u64 *m = mmap(0, l, PROT_READ, MAP_SHARED, f, (off_t)o); if (m != MAP_FAILED) { look(p, m, o / 512, l / 512, "mapped"); munmap(m, l); } } }
        p->did++;
    }
    if (fsync(f)) { printf("disks FAIL: last fsync, %s\n", strerror(errno)); bad = 1; } posix_fadvise(f, 0, 0, POSIX_FADV_DONTNEED); drop();
    for (u64 i = 0; i < p->n && !bad; i += MOST) { u64 n = p->n - i < MOST ? p->n - i : MOST; if (pread(f, b, n * 512, (off_t)((p->at + i) * 512)) != (long)(n * 512)) { printf("disks FAIL: last read, %s\n", strerror(errno)); bad = 1; } else look(p, b, p->at + i, n, "at the end"); }
    close(f); if (fd != f) close(fd); free(b); return 0;
}
static int check(u64 mb, int secs, int n, u64 seed) {
    struct stat st; int f = open(path, O_RDWR | O_CREAT, 0644); if (f < 0 || fstat(f, &st)) { perror(path); return 1; } if (!S_ISBLK(st.st_mode) && ftruncate(f, (off_t)(mb << 20))) { perror("size"); return 1; }
    u64 z = size_of(f) / 512; if (z > mb * 2048) z = mb * 2048; close(f); static struct part p[64]; until = now() + secs; double t = now();
    for (int k = 0; k < n; k++) { p[k].k = k; p[k].n = z / (u64)n & ~7ull; p[k].at = p[k].n * (u64)k; p[k].seed = seed * 1000 + (u64)k; p[k].ver = calloc(p[k].n, 4); pthread_create(&p[k].t, 0, worker, &p[k]); }
    for (int k = 0; k < n; k++) { pthread_join(p[k].t, 0); total += p[k].did; } if (!bad) printf("disks ok: %lu things done to %s in %.0f s, all of it was right\n", (unsigned long)total, path, now() - t); return bad;
}
int main(int c, char **v) {
    if (c > 2 && !strcmp(v[1], "speed")) { path = v[2]; printf("%s\n", path); return speed(c > 3 ? (u64)atol(v[3]) : 256); }
    if (c > 3 && !strcmp(v[1], "some")) { path = v[2]; many(atoi(v[3])); return bad; }
    if (c > 4 && !strcmp(v[1], "check")) { path = v[2]; int n = c > 5 ? atoi(v[5]) : 8; return check((u64)atol(v[3]), atoi(v[4]), n > 64 ? 64 : n, c > 6 ? (u64)atol(v[6]) : 1); }
    printf("disks speed PATH [MB] | disks check PATH MB SECONDS [THREADS] [SEED]\n"); return 1;
}
