// How late does a sleeper wake up? Same binary for both kernels; powers off if it is init.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>
static volatile int stop; static long late[4096]; static int n;
static long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000L + t.tv_nsec; }
static void *hog(void *a) { unsigned x = (unsigned)(long)a; while (!stop) x = x * 31 + 7; return (void *)(long)x; }
static void *hop(void *a) { (void)a; while (!stop) { long e = now() + 700000; while (now() < e); usleep(300); } return 0; }
static int cmp(const void *a, const void *b) { long x = *(long *)a - *(long *)b; return x > 0 ? 1 : x < 0 ? -1 : 0; }
static void *audio(void *a) { (void)a; long t = now(); for (n = 0; n < 800; n++) { t += 5000000; struct timespec s = { t / 1000000000, t % 1000000000 }; clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &s, 0); long d = now() - t; late[n] = d; if (d > 5000000) t = now(); for (long e = now() + 300000; now() < e;); } return 0; }
static void go(const char *w, void *(*f)(void *), int T) { pthread_t t[32], a; stop = 0; for (long i = 0; i < T; i++) pthread_create(&t[i], 0, f, (void *)i); usleep(200000); pthread_create(&a, 0, audio, 0); pthread_join(a, 0); stop = 1; for (int i = 0; i < T; i++) pthread_join(t[i], 0); qsort(late, n, 8, cmp); printf("%-22s half within %6ld us, 90%% %6ld, 99%% %6ld, worst %6ld\n", w, late[n / 2] / 1000, late[n * 9 / 10] / 1000, late[n * 99 / 100] / 1000, late[n - 1] / 1000); fflush(stdout); }
int main(void) { int c = (int)sysconf(_SC_NPROCESSORS_ONLN); go("lat idle", hog, 0); go("lat every CPU busy", hog, c); go("lat 3 hogs per CPU", hog, c * 3); go("lat many short jobs", hop, c * 4); puts("bench done"); fflush(stdout); if (getpid() == 1) { sync(); sleep(1); reboot(RB_POWER_OFF); } return 0; }
