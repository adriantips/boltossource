// Locks itself up the way Chromium does, and rattles every bar. Build on ThunderOS: gcc -O2 -static -pthread sandbox.c
#define _GNU_SOURCE
#include <errno.h>
#include <netinet/in.h>
#include <grp.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>
#include "cage.h"
static int bad, dad;
#define T(name, x) do { errno = 0; long v_ = (long)(x); if (v_) printf("ok   %s\n", name); else { printf("FAIL %s (errno %d)\n", name, errno); bad++; } fflush(stdout); } while (0)
static int put(const char *f, const char *s) { int d = open(f, O_WRONLY); if (d < 0) return -1; int r = write(d, s, strlen(s)) == (long)strlen(s) ? 0 : -1; int e = errno; close(d); errno = e; return r; }
static int me, mine;      // asked before going in: inside a new box you're nobody until you've said who you are
static int maps(void) { char b[64]; int u = me, g = mine; put("/proc/self/setgroups", "deny"); snprintf(b, 64, "%d %d 1\n", g, g); if (put("/proc/self/gid_map", b)) return -1; snprintf(b, 64, "%d %d 1\n", u, u); return put("/proc/self/uid_map", b); }
static long fork_ns(long fl) { return syscall(SYS_clone, fl | SIGCHLD, 0, 0, 0, 0); }
static int caps(unsigned lo) { struct cap_head h = { CAP_V3, 0 }; struct cap_data d[2] = { { lo, lo, 0 }, { 0, 0, 0 } }; return syscall(SYS_capset, &h, d); }
static int code(pid_t p) { int s = -1; waitpid(p, &s, 0); return WIFEXITED(s) ? WEXITSTATUS(s) : 1000 + WTERMSIG(s); }
static int away(void *a) { (void)a; if (chroot("/proc/self/fdinfo/") || chdir("/")) _exit(1); _exit(0); }
static volatile int trapped, trapnr;
static void sys(int n, siginfo_t *i, void *c) { (void)n; ucontext_t *u = c; trapped++; trapnr = i->si_syscall; if (u->uc_mcontext.gregs[REG_RAX] != i->si_syscall || i->si_arch != AUDIT_ARCH_X86_64 || (long)i->si_call_addr != u->uc_mcontext.gregs[REG_RIP]) trapnr = -1; u->uc_mcontext.gregs[REG_RAX] = 4242; }
#define NR BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr))
#define ON(n, act) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, n, 0, 1), BPF_STMT(BPF_RET | BPF_K, act)
#define LAST(act) BPF_STMT(BPF_RET | BPF_K, act)
static int filter(struct sock_filter *f, int n, int fl) { struct sock_fprog p = { n, f }; return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, fl, &p); }
#define FILTER(fl, ...) ({ struct sock_filter f_[] = { __VA_ARGS__ }; filter(f_, sizeof f_ / sizeof *f_, fl); })
static pthread_barrier_t bar; static volatile int other;
static void *thr(void *a) { (void)a; pthread_barrier_wait(&bar); pthread_barrier_wait(&bar); errno = 0; other = syscall(SYS_getppid) == -1 && errno == 77; return 0; }
static void *nul(void *a) { return a; }

static int inner(void) {
    T("inner: thinks it is 1", getpid() == 1 && syscall(SYS_gettid) == 1 && getppid() == 0);
    pthread_t t; pthread_mutexattr_t ma; pthread_mutexattr_init(&ma); pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_ERRORCHECK); pthread_mutex_t m; pthread_mutex_init(&m, &ma);
    T("inner: threads and mutexes", !pthread_create(&t, 0, nul, 0) && !pthread_join(t, 0) && !pthread_mutex_lock(&m) && pthread_mutex_lock(&m) == EDEADLK && !pthread_mutex_unlock(&m));
    pid_t c = fork(); if (!c) { _exit(getpid() == 3 && getppid() == 1 ? 5 : 6); }
    T("inner: a child has a small number", c == 3 && code(c) == 5);
    signal(SIGUSR1, SIG_IGN); T("inner: raise and kill work on itself", !raise(SIGUSR1) && !kill(getpid(), 0) && kill(1000000, 0) && errno == ESRCH);
    c = fork(); if (!c) { if (fork()) _exit(0); usleep(50000); _exit(9); }
    code(c); int s; T("inner: orphans come to number 1", waitpid(-1, &s, 0) > 0 && WEXITSTATUS(s) == 9);
    T("inner: no way out to the files", open("/etc/passwd", O_RDONLY) < 0 && open("/proc/self/status", O_RDONLY) < 0);
    T("inner: killing number 1 from inside does nothing", ({ pid_t k = fork(); if (!k) { kill(1, SIGKILL); kill(1, SIGTERM); _exit(3); } code(k) == 3; }));
    return bad;
}
int main(int ac, char **av) {
    (void)av;
    if (!getuid()) { T("become 1000", !setgroups(0, 0) && !setgid(1000) && !setuid(1000)); }
    me = getuid(); mine = getgid(); if (ac > 1) return printf("%d\n", getpid());
    setvbuf(stdout, 0, _IOLBF, 0);
    T("no powers outside", chroot("/tmp") && errno == EPERM && unshare(CLONE_NEWPID) && errno == EPERM);
    T("probes answer as they should", prctl(PR_SET_SECCOMP, 2, 0) == -1 && errno == EFAULT && syscall(SYS_seccomp, 1, 1, 0) == -1 && errno == EFAULT && prctl(PR_GET_SECCOMP) == 0);
    T("a filter needs no_new_privs", FILTER(0, LAST(SECCOMP_RET_ALLOW)) == -1 && errno == EACCES);
    int shm = shmget(4711, 4096, IPC_CREAT | 0600), abs = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un sa = { AF_UNIX, "\0thunder-box" }; bind(abs, (void *)&sa, 14); listen(abs, 1);
    int sv[2]; socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv); int one = 1; setsockopt(sv[0], SOL_SOCKET, SO_PASSCRED, &one, sizeof one);
    pid_t p = fork_ns(CLONE_NEWUSER | CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWIPC);
    if (!p) {
        T("box: number 1, no parent", getpid() == 1 && !getppid());
        T("box: maps", !maps() && put("/proc/self/uid_map", "0 1000 1") && errno == EPERM);
        T("box: no network but its own", ({ int c = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in o = { AF_INET, htons(80), { htonl(0x01010101) } }; connect(c, (void *)&o, sizeof o) && errno == ENETUNREACH; }));
        T("box: outside's hidden sockets are out of sight", ({ int c = socket(AF_UNIX, SOCK_STREAM, 0); connect(c, (void *)&sa, 14) && errno == ECONNREFUSED; }));
        T("box: outside's shared memory is too", shmget(4711, 4096, 0600) < 0 && shmat(shm, 0, 0) == (void *)-1);
        T("box: a second user namespace", !unshare(CLONE_NEWUSER) && !maps());
        char *st = malloc(65536); int s = -1; pid_t h = clone(away, st + 65536 - 16, CLONE_VM | CLONE_VFORK | CLONE_FS | SIGCHLD, 0);
        T("box: files taken away by a helper", h > 1 && waitpid(h, &s, 0) == h && !s && access("/etc", F_OK));
        T("box: all but one power dropped", !caps(1u << CAP_SYS_ADMIN) && chroot("/") && errno == EPERM && caps(1u << CAP_SYS_CHROOT));
        pid_t q = fork_ns(CLONE_NEWPID); if (!q) { char b[1] = { 'x' }; send(sv[1], b, 1, 0); _exit(inner()); }
        T("box: its own child in a deeper one", q > 1 && code(q) == 0);
        q = fork_ns(CLONE_NEWPID); if (!q) { if (!fork()) for (;;) pause(); _exit(0); } code(q);
        _exit(bad);
    }
    char b[8]; char cb[64]; struct iovec v = { b, 8 }; struct msghdr mh = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = cb, .msg_controllen = 64 };
    T("outside sees real numbers in a message", recvmsg(sv[0], &mh, 0) == 1 && ((struct ucred *)CMSG_DATA(CMSG_FIRSTHDR(&mh)))->pid > p);
    int r = code(p); T("the box was fine", r == 0);
    shmctl(shm, IPC_RMID, 0);
    p = fork_ns(CLONE_NEWUSER | CLONE_NEWPID); if (!p) { if (!fork()) { prctl(PR_SET_PDEATHSIG, 0); sleep(30); _exit(0); } prctl(PR_SET_NAME, "boxed"); sleep(30); _exit(0); }
    usleep(100000); kill(p, SIGKILL); T("killing the box from outside", code(p) == 1009);

    p = fork(); if (!p) {
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        struct sigaction a = { .sa_flags = SA_SIGINFO | SA_NODEFER }; a.sa_sigaction = sys; sigaction(SIGSYS, &a, 0);
        T("bad filters are turned away", FILTER(0, NR) == -1 && errno == EINVAL && FILTER(0, BPF_JUMP(BPF_JMP | BPF_JA, 9, 0, 0), LAST(0)) == -1 && FILTER(0, BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 4000), LAST(0)) == -1);
        pthread_t t; pthread_barrier_init(&bar, 0, 2); pthread_create(&t, 0, thr, 0); pthread_barrier_wait(&bar);
        T("filter on every thread", !FILTER(SECCOMP_FILTER_FLAG_TSYNC, NR, ON(SYS_getppid, SECCOMP_RET_ERRNO | 77), ON(SYS_getpgrp, SECCOMP_RET_TRAP), LAST(SECCOMP_RET_ALLOW)) && prctl(PR_GET_SECCOMP) == 2);
        pthread_barrier_wait(&bar); pthread_join(t, 0); T("the other thread has it too", other);
        errno = 0; T("a call can be refused", syscall(SYS_getppid) == -1 && errno == 77);
        T("a call can be trapped and answered", syscall(SYS_getpgrp) == 4242 && trapped == 1 && trapnr == SYS_getpgrp);
        T("the strictest filter wins", !FILTER(0, NR, ON(SYS_getppid, SECCOMP_RET_ALLOW), ON(SYS_getpid, SECCOMP_RET_ERRNO | 5), LAST(SECCOMP_RET_ALLOW)) && syscall(SYS_getppid) == -1 && errno == 77 && syscall(SYS_getpid) == -1 && errno == 5);
        pid_t k = fork(); if (!k) { syscall(SYS_getpid); _exit(errno == 5 ? 0 : 1); } T("children keep it", code(k) == 0);
        k = fork(); if (!k) { FILTER(0, NR, ON(SYS_uname, SECCOMP_RET_KILL_PROCESS), LAST(SECCOMP_RET_ALLOW)); syscall(SYS_uname, b); _exit(0); } T("a forbidden call is the end", code(k) == 1000 + SIGSYS);
        k = fork(); if (!k) { prctl(PR_SET_SECCOMP, 1); syscall(SYS_exit, 7); } T("strict mode", code(k) == 7);
        _exit(bad);
    }
    T("filters", code(p) == 0);

    // Somebody else decides: first a tracer, then a help desk
    { char a[200] = ""; int d = open("/proc/sys/kernel/seccomp/actions_avail", O_RDONLY); if (d >= 0) { if (read(d, a, 199) < 0) a[0] = 0; close(d); } unsigned v[2] = { 0x7FF00000, 0x7FC00000 }; unsigned short z[3] = { 0 };
      T("the list of answers has all of them", strstr(a, "user_notif") && strstr(a, "trace") && !syscall(SYS_seccomp, 2, 0, &v[0]) && !syscall(SYS_seccomp, 2, 0, &v[1]) && !syscall(SYS_seccomp, 3, 0, z) && z[0] == 80 && z[1] == 24 && z[2] == 64); }
    dad = getpid(); p = fork(); if (!p) {
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0); FILTER(0, NR, ON(SYS_getppid, SECCOMP_RET_TRACE | 21), LAST(SECCOMP_RET_ALLOW)); if (syscall(SYS_getppid) != -1 || errno != ENOSYS) _exit(1);
        ptrace(PTRACE_TRACEME, 0, 0, 0); raise(SIGSTOP); if (syscall(SYS_getppid) != 777) _exit(2); if (syscall(SYS_getppid) != getpid()) _exit(3); if (syscall(SYS_getppid) != dad) _exit(4); _exit(9);
    }
    { int s = 0, k = 0, good = 1; waitpid(p, &s, 0); ptrace(PTRACE_SETOPTIONS, p, 0, 0x80); ptrace(PTRACE_CONT, p, 0, 0);
      while (waitpid(p, &s, 0) == p && WIFSTOPPED(s)) {
          struct user_regs_struct r; unsigned long m = 0; if (s >> 8 != (SIGTRAP | 7 << 8)) { good = 0; ptrace(PTRACE_KILL, p, 0, 0); break; }
          ptrace(PTRACE_GETEVENTMSG, p, 0, &m); ptrace(PTRACE_GETREGS, p, 0, &r); good &= m == 21 && r.orig_rax == SYS_getppid;
          if (k == 0) { r.orig_rax = -1; r.rax = 777; } else if (k == 1) r.orig_rax = SYS_getpid;
          ptrace(PTRACE_SETREGS, p, 0, &r); k++; ptrace(PTRACE_CONT, p, 0, 0);
      }
      T("a tracer can answer a call, swap it, or let it through", good && k == 3 && WIFEXITED(s) && WEXITSTATUS(s) == 9); }
    p = fork(); if (!p) {
        int two[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, two); prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        int desk = FILTER(8, NR, ON(SYS_getppid, 0x7FC00000), ON(SYS_getpgrp, 0x7FC00000), ON(SYS_getsid, 0x7FC00000), ON(SYS_dup, 0x7FC00000), LAST(SECCOMP_RET_ALLOW)); T("a filter with a help desk", desk > 2); T("only one desk each", FILTER(8, LAST(SECCOMP_RET_ALLOW)) == -1 && errno == EBUSY);
        pid_t k = fork(); if (!k) {
            close(desk); if (syscall(SYS_getppid) != 1234) _exit(1); if (syscall(SYS_getsid, 0) != -1 || errno != EXDEV) _exit(2); if (syscall(SYS_getpgrp) < 1) _exit(3);
            int f = syscall(SYS_dup, 99); char b[4] = ""; if (f < 3 || read(f, b, 3) != 3 || strcmp(b, "hey")) _exit(4); if (syscall(SYS_getppid) != -1 || errno != ENOSYS) _exit(5); _exit(8);
        }
        struct { unsigned long id; unsigned pid, fl; int nr; unsigned arch; unsigned long ip, a[6]; } q; struct { unsigned long id; long val; int err; unsigned fl; } r; int good = 1, pp[2]; if (pipe(pp) || write(pp[1], "hey", 3) != 3) good = 0;
        for (int i = 0; i < 4; i++) {
            struct pollfd pf = { desk, POLLIN, 0 }; good &= poll(&pf, 1, 5000) == 1; memset(&q, 0, sizeof q); good &= !ioctl(desk, 0xC0502100, &q) && (pid_t)q.pid == k && !ioctl(desk, 0x40082102, &q.id); memset(&r, 0, sizeof r); r.id = q.id;
            if (i == 0) { good &= q.nr == SYS_getppid; r.val = 1234; } if (i == 1) { good &= q.nr == SYS_getsid; r.err = -EXDEV; } if (i == 2) { good &= q.nr == SYS_getpgrp; r.fl = 1; }
            if (i == 3) { struct { unsigned long id; unsigned fl, src, at, cx; } g = { q.id, 2, (unsigned)pp[0], 0, 0 }; good &= q.nr == SYS_dup && q.a[0] == 99 && ioctl(desk, 0x40182103, &g) > 2; } else good &= !ioctl(desk, 0xC0182101, &r);
            good &= ioctl(desk, 0xC0182101, &r) == -1 && errno == ENOENT;
        }
        close(desk); T("the help desk answers, refuses, waves through and hands over a file", good && code(k) == 8);
        _exit(bad);
    }
    T("help desk", code(p) == 0);
    puts(bad ? "some bars are loose" : "all bars hold"); return bad != 0;
}
