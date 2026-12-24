// What the box is made of, in our own words. No outside headers.
#pragma once
struct sock_filter { unsigned short code; unsigned char jt, jf; unsigned k; };
struct sock_fprog { unsigned short len; struct sock_filter *filter; };
struct seccomp_data { int nr; unsigned arch; unsigned long long instruction_pointer, args[6]; };
struct cap_head { unsigned version; int pid; };
struct cap_data { unsigned effective, permitted, inheritable; };
enum { BPF_LD = 0, BPF_W = 0, BPF_K = 0, BPF_JA = 0, BPF_JMP = 5, BPF_RET = 6, BPF_JEQ = 0x10, BPF_ABS = 0x20 };
enum { CAP_SYS_CHROOT = 18, CAP_SYS_ADMIN = 21, CAP_V3 = 0x20080522 };
#define BPF_STMT(c, k) { (unsigned short)(c), 0, 0, k }
#define BPF_JUMP(c, k, t, f) { (unsigned short)(c), t, f, k }
#define AUDIT_ARCH_X86_64 0xC000003Eu
#define SECCOMP_SET_MODE_FILTER 1
#define SECCOMP_FILTER_FLAG_TSYNC 1
#define SECCOMP_RET_KILL_PROCESS 0x80000000u
#define SECCOMP_RET_TRACE 0x7ff00000u
#define SECCOMP_RET_TRAP 0x00030000u
#define SECCOMP_RET_ERRNO 0x00050000u
#define SECCOMP_RET_ALLOW 0x7FFF0000u
