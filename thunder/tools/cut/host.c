#include <execinfo.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "rig.h"
void *h_map(unsigned long long at, unsigned long long n, int shared) { void *p = mmap((void *)at, n, PROT_READ | PROT_WRITE, MAP_ANON | (shared ? MAP_SHARED : MAP_PRIVATE) | (at ? MAP_FIXED : 0), -1, 0); if (p == MAP_FAILED) { perror("mmap"); exit(2); } return p; }
int h_fork(void) { fflush(stdout); int p = fork(); if (p < 0) { perror("fork"); exit(2); } return p; }
int h_wait(int *st) { int s, p = wait(&s); if (st) *st = p < 0 ? -1 : WIFEXITED(s) ? WEXITSTATUS(s) : 1000 + WTERMSIG(s); return p; }
void h_exit(int c) { fflush(stdout); _exit(c); }
void *h_get(unsigned long long n) { return malloc(n); }
void h_give(void *p) { free(p); }
void h_out(const char *s) { fputs(s, stdout); fflush(stdout); }
void h_save(const char *path, const void *p, unsigned long long n) { FILE *f = fopen(path, "wb"); if (!f) { perror(path); return; } fwrite(p, 1, n, f); fclose(f); }
void *h_load(const char *path, unsigned long long *n) { FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); } fseek(f, 0, SEEK_END); *n = (unsigned long long)ftell(f); rewind(f); void *p = malloc(*n); if (fread(p, 1, *n, f) != *n) exit(2); fclose(f); return p; }
void h_quick(int secs) { alarm(secs); }
double h_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int h_num(const char *s) { return atoi(s); }
int h_vsn(char *b, unsigned long long n, const char *f, va_list a) { return vsnprintf(b, n, f, a); }
// Fell over? Then at least say where.
static void fell(int n) { void *at[40]; int k = backtrace(at, 40); dprintf(1, "fell over (%d) in:\n", n); backtrace_symbols_fd(at, k, 1); signal(n, SIG_DFL); raise(n); }
void h_names(void **pc, int n) { char **s = backtrace_symbols(pc, n); for (int i = 0; i < n && s; i++) { char *p = strstr(s[i], "0x"); printf("      %s\n", p ? p + 19 : s[i]); } free(s); fflush(stdout); }
static void late(int n) { rig_late(); signal(n, SIG_DFL); raise(n); }
int main(int c, char **v) { signal(SIGALRM, late); for (int i = 0; i < 4; i++) signal((int[]){ SIGSEGV, SIGBUS, SIGILL, SIGFPE }[i], fell); return rig_main(c, v); }
