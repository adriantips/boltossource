#pragma once
#include <stdint.h>
#include <stddef.h>
#include "lx.h"
#include "store.h"

#define L_EPERM 1
#define L_ENOENT 2
#define L_EINTR 4
#define L_EIO 5
#define L_EBADF 9
#define L_EAGAIN 11
#define L_ENOMEM 12
#define L_EACCES 13
#define L_EFAULT 14
#define L_EEXIST 17
#define L_EXDEV 18
#define L_ENOTDIR 20
#define L_EISDIR 21
#define L_EINVAL 22
#define L_EMFILE 24
#define L_ENOTTY 25
#define L_ENOSPC 28
#define L_ESPIPE 29
#define L_EROFS 30
#define L_ERANGE 34
#define L_ENAMETOOLONG 36
#define L_ENOSYS 38
#define L_ENOTEMPTY 39
#define L_ENOTSOCK 88
#define L_EDESTADDRREQ 89
#define L_EMSGSIZE 90
#define L_ENOPROTOOPT 92
#define L_EPROTONOSUPPORT 93
#define L_EOPNOTSUPP 95
#define L_EAFNOSUPPORT 97
#define L_EADDRINUSE 98
#define L_EADDRNOTAVAIL 99
#define L_ENETUNREACH 101
#define L_ECONNREFUSED 111
#define L_ETIMEDOUT 110

#define L_O_ACCMODE   3
#define L_O_WRONLY    1
#define L_O_RDWR      2
#define L_O_CREAT     0100
#define L_O_EXCL      0200
#define L_O_TRUNC     01000
#define L_O_APPEND    02000
#define L_O_NONBLOCK  04000
#define L_O_DIRECTORY 040000
#define L_O_CLOEXEC   02000000
#define L_AT_FDCWD    (-100)
#define L_AT_REMOVEDIR 0x200
#define L_AT_EMPTY_PATH 0x1000

#define L_S_IFMT  0170000
#define L_S_IFDIR 0040000
#define L_S_IFREG 0100000
#define L_S_IFCHR 0020000
#define L_S_IFSOCK 0140000

#define LX_PAGE 4096ull
void    *lx_pages(uint64_t bytes);
int      lx_pages_at(uint64_t addr, uint64_t bytes);
void     lx_unpages(uint64_t addr, uint64_t bytes);
int      lx_pages_used(uint64_t addr, uint64_t bytes);
uint64_t lx_mem_free(void);
uint64_t lx_mem_total(void);
int      lx_uok(uint64_t p, uint64_t len);
int      lx_ustr(uint64_t p, char *out, int cap);
void    *lx_kalloc(uint64_t n);
void    *lx_kpages(uint64_t bytes);
void     lx_kunpages(uint64_t addr, uint64_t bytes);
int      lx_pages_force(uint64_t addr, uint64_t bytes);
void     lx_sync_code(uint64_t addr, uint64_t len);

enum { RQ_NONE, RQ_STORE, RQ_FSREAD, RQ_FSWRITE, RQ_MKDIR, RQ_REMOVE, RQ_RENAME, RQ_NET };
typedef struct {
    int      kind;
    int      pack;
    uint64_t off;
    uint32_t len;
    void    *buf;
    char     path[256], path2[256];
    int      result;
    uint8_t  net[64];
} lx_rq_t;
int  lx_request(lx_rq_t *rq);
void lx_net_serve(lx_rq_t *rq);
void lx_net_poll(void);
void lx_net_reset(void);

void lx_out(const char *s, uint64_t n);
void lx_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  lx_stopping(void);
void lx_exit(int code) __attribute__((noreturn));
uint64_t lx_now_ns(void);
uint64_t lx_real_ns(void);
void lx_wait_until(uint64_t ns);

typedef struct {
    uint32_t name, parent, mode, mtime;
    uint64_t a, b;
} lxpak_ent_t;

typedef struct memf memf_t;
enum { FD_NONE, FD_PAK, FD_MEM, FD_DIR, FD_FB, FD_EVDEV, FD_CON, FD_TTY, FD_NULL, FD_ZERO,
       FD_RANDOM, FD_SOCK, FD_SYN };
typedef struct {
    uint8_t  kind, cloexec;
    uint32_t flags;
    uint64_t pos;
    int      pack;
    uint32_t ent;
    uint64_t off, size;
    memf_t  *mf;
    int      sock;
    const char *syn;
    uint64_t ino;
    char     path[256];
} lxfd_t;
#define LX_MAXFD 256
extern lxfd_t *lx_fd;

int  lxfs_init(const lx_config_t *c, char *why, int cap);
void lxfs_free(void);
int  lxfs_path(int dirfd, const char *in, char *out);
int  lxfs_open(const char *path, int flags, int mode, lxfd_t *fd);
int64_t lxfs_read(lxfd_t *f, void *buf, uint64_t n, uint64_t at);
int64_t lxfs_write(lxfd_t *f, const void *buf, uint64_t n, uint64_t at);
int  lxfs_close(lxfd_t *f);
int  lxfs_sync(lxfd_t *f);
int  lxfs_stat(const char *path, uint8_t *st);
int  lxfs_fstat(lxfd_t *f, uint8_t *st);
int  lxfs_getdents(lxfd_t *f, uint8_t *buf, uint64_t cap);
int  lxfs_mkdir(const char *path);
int  lxfs_unlink(const char *path, int dir);
int  lxfs_rename(const char *from, const char *to);
int  lxfs_truncate(lxfd_t *f, uint64_t size);
int  lxfs_access(const char *path);
int  lxfs_readlink(const char *path, char *out, int cap);
const char *lxfs_where(uint64_t pc, uint64_t *off);
void lxfs_note_map(const char *path, uint64_t base, uint64_t len);
int  lxfs_debug(char *out, int cap);
int  lxfs_flush_all(void);
uint64_t lxfs_size(lxfd_t *f);
void lxfs_dup(const lxfd_t *from, lxfd_t *to);
int  lxfs_chdir(const char *path);
const char *lxfs_cwd(void);

int     lxdev_init(int w, int h);
int     lxdev_open(const char *path, lxfd_t *fd);
int64_t lxdev_read(lxfd_t *f, void *buf, uint64_t n);
int64_t lxdev_write(lxfd_t *f, const void *buf, uint64_t n);
int     lxdev_ioctl(lxfd_t *f, uint64_t cmd, uint64_t arg);
int     lxdev_ready(lxfd_t *f);
uint64_t lxdev_fb_addr(uint64_t *len);
int     lxdev_list(const char *dir, void (*fn)(void *ctx, const char *name, int isdir), void *ctx);

int     lxnet_socket(int domain, int type, int proto);
int     lxnet_close(int s);
int     lxnet_bind(int s, const uint8_t *sa, int len);
int     lxnet_connect(int s, const uint8_t *sa, int len);
int64_t lxnet_sendto(int s, const void *buf, uint64_t n, const uint8_t *sa, int salen, int nonblock);
int64_t lxnet_recvfrom(int s, void *buf, uint64_t n, uint8_t *sa, uint32_t *salen, int nonblock, int peek);
int     lxnet_getsockname(int s, uint8_t *sa, uint32_t *len);
int     lxnet_getpeername(int s, uint8_t *sa, uint32_t *len);
int     lxnet_setsockopt(int s, int level, int opt, const void *v, int len);
int     lxnet_getsockopt(int s, int level, int opt, void *v, uint32_t *len);
int     lxnet_ready(int s);
int     lxnet_writable(int s);
void    lxnet_set_nonblock(int s, int on);

int64_t lx_syscall(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);
void    lxsys_reset(void);
extern uint64_t lx_brk_lo, lx_brk_cur, lx_brk_hi;
extern char lx_exe[256];
