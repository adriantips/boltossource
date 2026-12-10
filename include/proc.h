#pragma once
#include <stdint.h>
#include "vfs.h"

#define PROC_MAX_FD   16

typedef struct proc {
    int       pid;
    uint64_t  cr3;
    file     *fds[PROC_MAX_FD];
    uint64_t  brk_start, brk_cur;
    uint64_t  mmap_cur;
    int       exit_code;
    int       alive;
    char      name[16];
    struct ns *ns;          // its namespace, shared until it rforks
} proc_t;

#define USER_STACK_TOP  0x0000700000000000ull
#define USER_STACK_PGS  64
#define USER_MMAP_BASE  0x0000400000000000ull

void    proc_init(void);
int     proc_exec(const char *path);
int     proc_exec_argv(const char *path, const char *arg1);
#define PROC_MAX_ARGV 16
int     proc_exec_vec(const char *path, int argc, const char **argv);
proc_t *proc_current(void);
int     proc_pid_of(proc_t *p);

int     proc_fd_alloc(proc_t *p, file *f);
file   *proc_fd_get(proc_t *p, int fd);
int     proc_fd_close(proc_t *p, int fd);

void    proc_release(proc_t *p);

void    proc_exit(int code) __attribute__((noreturn));

void    proc_note_exit(int pid, int code);
int     proc_exit_status(int pid, int *code);

int     proc_wait(int pid, int *code, uint64_t timeout_ms);

struct registers;
struct registers *proc_fault_kill(struct registers *r);
