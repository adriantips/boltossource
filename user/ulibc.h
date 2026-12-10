#pragma once
#include <stdint.h>
#include <stddef.h>

#include "syscall.h"

#define O_RDONLY 0x000
#define O_WRONLY 0x001
#define O_RDWR   0x002
#define O_CREAT  0x040
#define O_TRUNC  0x200
#define O_APPEND 0x400

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

typedef struct { uint64_t size; uint64_t is_dir; } stat_t;

long  sys_read (int fd, void *buf, unsigned long len);
long  sys_write(int fd, const void *buf, unsigned long len);
int   open (const char *path, int flags);
int   close(int fd);
long  read (int fd, void *buf, unsigned long len);
long  write(int fd, const void *buf, unsigned long len);
long  lseek(int fd, long off, int whence);
int   fstat(int fd, stat_t *st);
void *mmap (void *addr, unsigned long len, int prot, int flags, int fd);
void *sbrk_brk(void *addr);
int   getpid(void);
int   bolt_abi(void);
void  yield(void);
void  exit(int code) __attribute__((noreturn));

int   fb_map(struct user_fbinfo *fi);
void  fb_release(void);
void  fb_present(const void *buf);
int   getkey(void);
long  http_get_u(const char *url, char *buf, unsigned long cap, int *status);

#define AF_INET     2
#define AF_INET6   10
#define SOCK_STREAM 1
int   socket(int domain, int type);
int   connect_ip(int fd, uint32_t ip, uint16_t port, uint32_t timeout_ms);
int   connect_ip6(int fd, const uint8_t addr[16], uint16_t port, uint32_t timeout_ms);
int   listen_port(int fd, uint16_t port);
int   accept_conn(int fd, uint32_t *peer_ip, uint16_t *peer_port, uint32_t timeout_ms);
int   accept_conn6(int fd, uint8_t peer[16], uint16_t *peer_port, uint32_t timeout_ms);
int   resolve_host(const char *name, uint32_t *ip_out);
int   resolve_host6(const char *name, uint8_t out[16]);

// Plan 9 namespaces: see SDK.md
#define MREPL    0x0000
#define MBEFORE  0x0001
#define MAFTER   0x0002
#define MCREATE  0x0004
#define RFNAMEG  (1 << 0)
#define RFCNAMEG (1 << 10)
#define RFNOMNT  (1 << 14)
int   bind(const char *new_path, const char *old_path, int flags);
int   mount(const char *src, const char *old_path, int flags, const char *aname);
int   unmount(const char *new_path, const char *old_path);
int   rfork(int flags);

void *malloc(unsigned long n);
void *calloc(unsigned long nm, unsigned long sz);
void *realloc(void *p, unsigned long n);
void  free(void *p);

#include "stdio.h"
#include "stdlib.h"
