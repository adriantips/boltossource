// The same few things, timed the same way, on any kernel. ns per operation unless it says otherwise. As init it powers off at the end.
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static void say(const char *n, double v) { printf("%-26s %10.0f\n", n, v); fflush(stdout); }
#define RUN(name, secs, body) do { double a_ = now(), e_; long n_ = 0; do { for (int k_ = 0; k_ < 16; k_++) { body; n_++; } e_ = now(); } while (e_ - a_ < (secs) * 1e9); say(name, (e_ - a_) / n_); } while (0)
static void *nop(void *a) { return a; }
static volatile int go, stop; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static long cnt[64], shared; static int kind;
static void *worker(void *a) { long i = (long)a, n = 0; char b[4096]; int f = open("/tmp/bw", O_RDONLY); while (!go) sched_yield(); while (!stop) { if (kind == 0) syscall(SYS_getppid); else if (kind == 1) { pthread_mutex_lock(&mu); shared++; pthread_mutex_unlock(&mu); } else if (kind == 2) pread(f, b, 4096, (n & 255) * 4096); else { char *p = mmap(0, 65536, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (int k = 0; k < 65536; k += 4096) p[k] = 1; munmap(p, 65536); } n++; } cnt[i] = n; close(f); return 0; }
static void many(const char *name, int k, int T) { pthread_t t[64]; kind = k; go = stop = 0; for (long i = 0; i < T; i++) pthread_create(&t[i], 0, worker, (void *)i); double a = now(); go = 1; usleep(700000); stop = 1; long s = 0; for (int i = 0; i < T; i++) { pthread_join(t[i], 0); s += cnt[i]; } char b[64]; snprintf(b, 64, "%s x%d", name, T); say(b, (now() - a) / s); }
int main(int c, char **v) {
    if (c > 1 && !strcmp(v[1], "true")) return 0;
    int init = getpid() == 1; if (init) { mount("proc", "/proc", "proc", 0, 0); mount("t", "/tmp", "tmpfs", 0, 0); mount("d", "/dev", "devtmpfs", 0, 0); }
    char *b = malloc(1 << 20); memset(b, 1, 1 << 20); int fd = open("/tmp/bw", O_RDWR | O_CREAT | O_TRUNC, 0600), p[2], q[2]; struct stat st; for (int i = 0; i < 16; i++) write(fd, b, 1 << 20);
    volatile unsigned long x = 1; double a = now(); for (long i = 0; i < 30000000; i++) x = x * 3 + 1; say("plain cpu, 30M loops (us)", (now() - a) / 1000);
    RUN("getppid", .4, syscall(SYS_getppid)); RUN("clock_gettime", .3, now()); RUN("stat", .4, stat("/tmp/bw", &st)); RUN("open+close", .4, close(open("/tmp/bw", O_RDONLY)));
    RUN("pread 4K", .4, pread(fd, b, 4096, 8192)); RUN("pwrite 4K", .4, pwrite(fd, b, 4096, 8192)); RUN("pread 1M (us)", .4, pread(fd, b, 1 << 20, 0));
    RUN("mmap+touch 64K+munmap", .5, { char *m = mmap(0, 65536, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (int k = 0; k < 65536; k += 4096) m[k] = 1; munmap(m, 65536); });
    a = now(); { char *m = mmap(0, 128 << 20, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (long k = 0; k < 128 << 20; k += 4096) m[k] = 1; say("page fault, 128 MB", (now() - a) / 32768); munmap(m, 128 << 20); }
    RUN("thread create+join", .5, { pthread_t t; pthread_create(&t, 0, nop, 0); pthread_join(t, 0); });
    RUN("fork+exit+wait (us/1000)", .6, { pid_t k = fork(); if (!k) _exit(0); waitpid(k, 0, 0); });
    RUN("fork+exec+wait", .8, { pid_t k = vfork(); if (!k) { execl("/proc/self/exe", "b", "true", (char *)0); _exit(1); } waitpid(k, 0, 0); });
    pipe(p); pipe(q); if (!fork()) { char z; close(p[1]); while (read(p[0], &z, 1) == 1) write(q[1], &z, 1); _exit(0); } RUN("pipe round trip", .6, { char z = 1; write(p[1], &z, 1); read(q[0], &z, 1); }); close(p[1]); wait(0);
    int s[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, s); if (!fork()) { char z[64]; close(s[0]); long n; while ((n = read(s[1], z, 64)) > 0) write(s[1], z, n); _exit(0); } close(s[1]); int e = epoll_create1(0); struct epoll_event ev = { .events = EPOLLIN }; epoll_ctl(e, EPOLL_CTL_ADD, s[0], &ev); RUN("unix socket+epoll trip", .6, { char z[64]; write(s[0], z, 64); epoll_wait(e, &ev, 1, -1); read(s[0], z, 64); }); close(s[0]); wait(0);
    int T = sysconf(_SC_NPROCESSORS_ONLN); if (T > 64) T = 64; for (int t = 1; t <= T; t *= 4) { many("getppid", 0, t); many("mutex", 1, t); many("pread 4K", 2, t); many("mmap churn", 3, t); }
    puts("bench done"); fflush(stdout); if (init) { sleep(1); reboot(RB_POWER_OFF); } return 0; }
