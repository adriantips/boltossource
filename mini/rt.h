#pragma once
#include <stdint.h>
#include <stddef.h>

enum { LANG_NONE, LANG_PY, LANG_C, LANG_CPP };
enum { RUN_IDLE, RUN_STARTING, RUN_RUNNING, RUN_INPUT, RUN_DONE };

int  run_start(int lang, const char *src, uint32_t len, const char *path);
void run_stop(void);
int  run_poll(void);
int  run_state(void);
int  run_output(char *out, int cap);
void run_input(const char *line);
const char *run_message(void);
int  run_error_line(void);
int  run_ok(void);
uint64_t run_elapsed_ms(void);
const char *run_prompt(void);
int  lang_of(const char *path);
const char *lang_name(int lang);
int  run_dev(const char *cmd, char *out, int cap);

typedef struct { uint64_t r[22]; } rt_jmp_t;
int  rt_setjmp(rt_jmp_t *j) __attribute__((returns_twice));
void rt_longjmp(rt_jmp_t *j, int v) __attribute__((noreturn));

void *rt_alloc(size_t n);
void *rt_alloc_leaf(size_t n);
void *rt_realloc(void *p, size_t old, size_t n);
void  rt_root(void **p);
void  rt_gc(void);
uint64_t rt_heap_used(void);
uint64_t rt_heap_size(void);

void rt_write(const char *s, size_t n);
void rt_puts(const char *s);
void rt_printf(const char *fmt, ...);
int  rt_readline(const char *prompt, char *buf, int cap);
void rt_check(void);
int  rt_stopping(void);
uint64_t rt_ms(void);
void rt_sleep_ms(uint64_t ms);
int  rt_file_read(const char *path, char **data, uint32_t *len, const char **why);
int  rt_file_write(const char *path, const char *data, uint32_t len, int append, const char **why);
const char *rt_cwd(void);
void rt_fail(int line, const char *fmt, ...) __attribute__((noreturn));
int  rt_stack_left(void);
uint32_t rt_rand(void);
void rt_seed(uint64_t s);

int py_main(const char *src, const char *path);
int cc_main(const char *src, const char *path, int cpp);

int    num_repr(double x, char *out, int cap);
int    num_fixed(double x, int prec, char *out, int cap);
int    num_exp(double x, int prec, char *out, int cap, int upper);
int    num_general(double x, int prec, char *out, int cap, int upper, int alt);
double num_parse(const char *s, const char **end);
