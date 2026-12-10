#pragma once
#include <stdint.h>

#define USER_CS 0x23
#define USER_SS 0x1B

#define SYS_READ    0
#define SYS_WRITE   1
#define SYS_OPEN    2
#define SYS_CLOSE   3
#define SYS_FSTAT   5
#define SYS_LSEEK   8
#define SYS_MMAP    9
#define SYS_BRK     12
#define SYS_YIELD   24
#define SYS_GETPID  39
#define SYS_EXIT    60

#define SYS_SOCKET  41
#define SYS_CONNECT 42
#define SYS_ACCEPT  43
#define SYS_LISTEN  50

#define SYS_FBINFO  100
#define SYS_GETKEY  101
#define SYS_HTTPGET 102
#define SYS_FBEND   103
#define SYS_FBPRESENT 104
#define SYS_RESOLVE 105
#define SYS_ABI     106

#define SYS_CONNECT6 107
#define SYS_ACCEPT6  108
#define SYS_RESOLVE6 109

// Plan 9 namespaces (fs/ns.c): flags are MREPL/MBEFORE/MAFTER/MCREATE and RF*
#define SYS_BIND     110
#define SYS_MOUNT    111
#define SYS_UNMOUNT  112
#define SYS_RFORK    113

#define BOLT_ABI_VERSION 1

struct user_fbinfo { uint64_t ptr; uint32_t w, h, pitch_px; };

#define PROT_READ   1
#define PROT_WRITE  2
#define PROT_EXEC   4

void     syscall_init(void);
void     syscall_entry(void);
uint64_t syscall_dispatch(uint64_t num, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5);
