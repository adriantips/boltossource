// What the Mac does for the kernel code that thinks it's on a PC.
#pragma once
void *h_map(unsigned long long at, unsigned long long n, int shared); int h_fork(void); int h_wait(int *st); void h_exit(int c) __attribute__((noreturn));
void *h_get(unsigned long long n), h_give(void *p), h_out(const char *s), h_save(const char *path, const void *p, unsigned long long n), h_quick(int secs), *h_load(const char *path, unsigned long long *n); double h_time(void);
int h_num(const char *s), h_vsn(char *b, unsigned long long n, const char *f, __builtin_va_list a);
int rig_main(int c, char **v);
void h_names(void **pc, int n), rig_late(void);
