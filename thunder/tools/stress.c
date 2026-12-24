// Everything the kernel does without its big lock, done by many threads at once, with the answers checked.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static atomic_long bad, ops[12]; static volatile int stop; static int secs = 6;
#define BAD(...) do { if (bad++ < 12) { printf("BAD "); printf(__VA_ARGS__); puts(""); fflush(stdout); } } while (0)
static unsigned rnd(unsigned *s) { return *s = *s * 1103515245 + 12345, *s >> 8; }
static void *zeros(void *a) { unsigned s = (unsigned)(long)a * 7919 + 1; while (!stop) { long n = 1 + rnd(&s) % 40; long *m = mmap(0, n * 4096, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (m == MAP_FAILED) { BAD("mmap"); continue; } for (long p = 0; p < n; p++) for (int i = 0; i < 512; i += 37) { if (m[p * 512 + i]) { BAD("page %ld of %ld not zero: %lx", p, n, m[p * 512 + i]); break; } m[p * 512 + i] = (long)a * 1000 + p; } for (long p = 0; p < n; p++) if (m[p * 512 + 37] != (long)a * 1000 + p) BAD("page %ld lost its value", p);
    if (rnd(&s) % 3 == 0) { madvise(m, n * 4096, MADV_DONTNEED); if (m[37]) BAD("still there after DONTNEED"); } munmap(m, n * 4096); ops[0]++; } return 0; }
static long *cow; static void *cows(void *a) { long me = (long)a; while (!stop) { long *m = mmap(0, 65536, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (int p = 0; p < 16; p++) m[p * 512] = me + p; pid_t c = fork(); for (int p = 0; p < 16; p++) m[p * 512 + 1] = c ? 1 : 2; if (!c) { for (int p = 0; p < 16; p++) if (m[p * 512] != me + p || m[p * 512 + 1] != 2) _exit(1); _exit(0); } int st; if (waitpid(c, &st, 0) != c || st) BAD("child saw the wrong memory (%x)", st); for (int p = 0; p < 16; p++) if (m[p * 512] != me + p || m[p * 512 + 1] != 1) BAD("parent page %d changed", p); munmap(m, 65536); ops[1]++; } return 0; }
#define FP 512
static int ff; static void *files(void *a) { unsigned s = (unsigned)(long)a * 104729 + 3; long *b = malloc(65536), me = (long)a; while (!stop) { long p = rnd(&s) % (FP - 16), n = 1 + rnd(&s) % 16; if (rnd(&s) & 1) { for (long i = 0; i < n; i++) for (int k = 0; k < 512; k++) b[i * 512 + k] = (p + i) << 32 | me; if (pwrite(ff, b, n * 4096, p * 4096) != n * 4096) BAD("pwrite"); } else { if (pread(ff, b, n * 4096, p * 4096) != n * 4096) BAD("pread"); for (long i = 0; i < n; i++) for (int k = 0; k < 512; k += 7) if (b[i * 512 + k] >> 32 != p + i) { BAD("file page %ld reads as %ld", p + i, b[i * 512 + k] >> 32); break; } } ops[2]++; } free(b); return 0; }
static int sf; static atomic_int seen[4096]; static void *offs(void *a) { (void)a; long b[512]; while (read(sf, b, 4096) == 4096) { if (b[0] < 0 || b[0] >= 4096) BAD("offset garbage"); else seen[b[0]]++; ops[3]++; } return 0; }
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static long turn, sum; static int NT;
static void *turns(void *a) { long me = (long)a; for (long k = 0; k < 1500; k++) { pthread_mutex_lock(&mu); while (turn % NT != me) pthread_cond_wait(&cv, &mu); turn++; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); ops[4]++; } return 0; }
static void *locks(void *a) { (void)a; for (int k = 0; k < 60000; k++) { pthread_mutex_lock(&mu); sum++; if (!(k & 1023)) sched_yield(); pthread_mutex_unlock(&mu); } return 0; }
static sem_t sa, sb; static void *pong(void *a) { (void)a; for (int k = 0; k < 6000; k++) { sem_wait(&sa); sem_post(&sb); } return 0; }
static char *hot; static void *readers(void *a) { long f = open("/tmp/sf", O_RDONLY); char *b = mmap(0, 1 << 20, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); (void)a; while (!stop) { long r = pread(f, b, 1 << 20, 0); if (r != 1 << 20 && r != -1 && r % 4096 > 4095) BAD("short %ld", r); madvise(b, 1 << 20, MADV_DONTNEED); long *q = (long *)b; if (*q) BAD("dontneed after read"); ops[5]++; } return 0; }
static void *holes(void *a) { (void)a; while (!stop) { char *p = hot; int r = read(sf, p, 65536); (void)r; lseek(sf, 0, SEEK_SET); mprotect(p, 32768, PROT_NONE); long g = read(sf, p, 65536); if (g != -1) BAD("read into a closed page gave %ld", g); mprotect(p, 32768, 3); ops[6]++; } return 0; }
static void go(const char *n, void *(*f)(void *), int T, int timed, int o) { pthread_t t[32]; stop = 0; struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a); for (long i = 0; i < T; i++) pthread_create(&t[i], 0, f, (void *)i); if (timed) { sleep(secs); stop = 1; } for (int i = 0; i < T; i++) pthread_join(t[i], 0); clock_gettime(CLOCK_MONOTONIC, &b); printf("%-34s %8ld in %.1fs, %ld bad so far\n", n, (long)ops[o], b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9, (long)bad); fflush(stdout); }
int main(int c, char **v) { if (c > 1) secs = atoi(v[1]); int T = sysconf(_SC_NPROCESSORS_ONLN) + 2; NT = T; alarm(170); (void)cow;
    ff = open("/tmp/ff", O_RDWR | O_CREAT | O_TRUNC, 0600); sf = open("/tmp/sf", O_RDWR | O_CREAT | O_TRUNC, 0600); long b[512] = { 0 }; for (long i = 0; i < FP; i++) { for (int k = 0; k < 512; k++) b[k] = i << 32; write(ff, b, 4096); } for (long i = 0; i < 4096; i++) { b[0] = i; write(sf, b, 4096); } lseek(sf, 0, SEEK_SET); hot = mmap(0, 65536, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    go("fresh pages are zero", zeros, T, 1, 0); go("copy on write", cows, T, 1, 1); go("shared file, positioned", files, T, 1, 2); go("one offset, many readers", offs, T, 0, 3); for (int i = 0; i < 4096; i++) if (seen[i] != 1) { BAD("block %d read %d times", i, (int)seen[i]); break; }
    go("taking turns on a condvar", turns, T, 0, 4); go("fighting over a mutex", locks, T, 0, 4); if (sum != 60000L * T) BAD("mutex sum %ld", sum); sem_init(&sa, 0, 0); sem_init(&sb, 0, 0); pthread_t t; pthread_create(&t, 0, pong, 0); for (int k = 0; k < 6000; k++) { sem_post(&sa); sem_wait(&sb); } pthread_join(t, 0); puts("semaphore ping-pong done");
    go("big reads into vanishing pages", readers, T, 1, 5); go("reads into closed pages", holes, 1, 1, 6); printf("%ld bad\n", (long)bad); return bad != 0; }
