// ThunderOS kernel, shared types. One big lock for the slow things, small ones for what every core wants at once. Interrupts are off inside all of them.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "mm.h"
#include "io.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;

#define ARRLEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
#define MAX(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define PG_SZ 4096ull
#define PG_DN(x) ((u64)(x) & ~4095ull)
#define PG_UP(x) (((u64)(x) + 4095ull) & ~4095ull)
#define container_of(p, T, m) ((T *)((char *)(p) - offsetof(T, m)))
#define NORETURN __attribute__((noreturn))

// ---- errno
enum { EPERM = 1, ENOENT, ESRCH, EINTR, EIO, ENXIO, E2BIG, ENOEXEC, EBADF, ECHILD, EAGAIN, ENOMEM,
       EACCES, EFAULT, ENOTBLK, EBUSY, EEXIST, EXDEV, ENODEV, ENOTDIR, EISDIR, EINVAL, ENFILE, EMFILE,
       ENOTTY, ETXTBSY, EFBIG, ENOSPC, ESPIPE, EROFS, EMLINK, EPIPE, EDOM, ERANGE, EDEADLK, ENAMETOOLONG,
       ENOLCK, ENOSYS, ENOTEMPTY, ELOOP };
#define ENODATA 61
#define EPROTO 71
#define EOVERFLOW 75
#define ENOTSOCK 88
#define EDESTADDRREQ 89
#define EMSGSIZE 90
#define EPROTOTYPE 91
#define ENOPROTOOPT 92
#define EPROTONOSUPPORT 93
#define EOPNOTSUPP 95
#define EAFNOSUPPORT 97
#define EADDRINUSE 98
#define EADDRNOTAVAIL 99
#define ENETUNREACH 101
#define ECONNABORTED 103
#define ECONNRESET 104
#define ENOBUFS 105
#define EISCONN 106
#define ENOTCONN 107
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EHOSTUNREACH 113
#define EALREADY 114
#define EINPROGRESS 115
#define EOWNERDEAD 130
#define ERESTART 512          // never leaves the kernel
#define IS_ERR(p) ((u64)(p) >= (u64)-4095)
#define ERR_PTR(e) ((void *)(long)(e))
#define PTR_ERR(p) ((long)(p))

// ---- locking
typedef struct { volatile u32 v; } lk_t;       // the small ones. Never sleep with one, and take them after the big one
void lk(lk_t *l); int lk_try(lk_t *l); static inline void ulk(lk_t *l) { __atomic_store_n(&l->v, 0, __ATOMIC_RELEASE); }
void bkl_lock(void);
void bkl_unlock(void);
void bkl_breath(void);      // in long loops: let others have the lock for a moment. Afterwards anything may have changed
int  bkl_mine(void);
int  runnable(void);
#define IO_OPEN()  do { bkl_unlock(); __asm__ volatile("sti"); } while (0)
#define IO_CLOSE() do { __asm__ volatile("cli"); bkl_lock(); } while (0)

// ---- physical pages
struct inode;
struct page {
    u32 ref;
    u16 flags;
    u8  order, cls;
    struct inode *map;
    u64 index;
    struct page *hnext, *prev, *next;
};
#define PGF_FREE  1
#define PGF_SLAB  2
#define PGF_CACHE 4
#define PGF_DIRTY 8
#define PGF_USED  16      // clock bit
#define PGF_WMAP  32      // some MAP_SHARED writer has it
#define PGF_PIN   64      // tmpfs: the cache is the only copy
#define PGF_RSVD  128
#define PGF_BUSY  256     // being read in
#define PGF_MAG   512     // free, in some CPU's pocket
#define PGF_JNL   1024    // changed, and the journal hasn't written that down yet
#define PGF_SQZ   2048    // cut up into pieces of squeezed pages
#define PGF_WET   4096    // on its file's other list, with what the disk doesn't have yet
extern struct page *g_pages;
extern u64 g_npages, g_free_pages, g_total_pages, g_cache_pages;
u64 anon_pages(void), slab_pages(void);

#define A_LOW  1          // below 4 GiB, for devices
#define A_ZERO 2
#define A_TRY  4          // don't go reclaiming for this
void mem_init(void *bootinfo);
struct page *alloc_pages(int order, int fl);
void free_pages(struct page *p, int order);
static inline u64   pg_pa(struct page *p) { return (u64)(p - g_pages) << 12; }
static inline void *pg_va(struct page *p) { return P2V(pg_pa(p)); }
static inline struct page *pa_pg(u64 pa) { return &g_pages[pa >> 12]; }
static inline struct page *va_pg(const void *v) { return pa_pg(V2P_DIRECT((void *)v)); }
static inline void pg_get(struct page *p) { __atomic_fetch_add(&p->ref, 1, __ATOMIC_RELAXED); }
static inline void pgf_on(struct page *p, u16 f) { if ((p->flags & f) != f) __atomic_fetch_or(&p->flags, f, __ATOMIC_ACQ_REL); }
static inline void pgf_off(struct page *p, u16 f) { if (p->flags & f) __atomic_fetch_and(&p->flags, (u16)~f, __ATOMIC_ACQ_REL); }
struct cpu; int zstock(struct cpu *c, int n); struct page *zpage(void); void zback(struct page *p);      // pages that are zero already
void pg_put(struct page *p);
void *kmalloc(u64 n);
void *kzalloc(u64 n);
void *krealloc(void *p, u64 n);
void  kfree(void *p);
char *kstrdup(const char *s);
void  zero_page(void *p);
void  copy_page(void *d, const void *s);
u64   page_reclaim(u64 want);
u64   vmm_kernel_pml4(void);
void *map_mmio(u64 pa, u64 len, int wc), *map_pages(u8 **pg, u32 np, int wc);
void *kv_map(const u64 *pa, u64 one, u32 np, u64 fl); void kv_unmap(void *v, u32 np), kv_set(u64 va, u64 pa, u64 fl), *big_alloc(u64 n); void big_free(void *v), tlb_all(void); int kv_has(const void *v);      // see mem.c

// ---- cpu
struct task; struct mm;
struct tss { u32 r0; u64 rsp0, rsp1, rsp2, r1, ist[7], r2; u16 r3, iomap; } __attribute__((packed));
#define MAXCPU 64
struct timer;
struct cpu {
    struct cpu  *self;        // gs:0
    u64          user_rsp;    // gs:8
    u64          kstack;      // gs:16
    struct task *curt;        // gs:24
    struct task *idle;
    int id, idling, resched, pmode; u64 nap;
    u8  apic;
    volatile u32 flush_req, flush_done, online;
    struct mm   *mm;
    u64 slice_end, last, timer_at;
    struct timer **theap; int tn, tcap;
    u64 idle_ns, sys_ns, irqs, gdt[24]; volatile u64 napat; volatile u32 nseq;
    // What this CPU keeps to itself so it needn't ask the others.
    struct page *mag[64], *zed[32]; int nmag, nzed, zwant; void *slab[8]; int nslab[8]; i64 anon, slabn, rssd;
    struct mm *volatile mread; int mheld; volatile u64 tseen; struct task *prev; lk_t tlk; int nofault; struct file *park[64];
    struct tss tss __attribute__((aligned(16)));
};
extern struct cpu g_cpu[MAXCPU];
extern int g_ncpu;
static inline struct cpu *cpu(void) { struct cpu *c; __asm__ volatile("mov %%gs:0, %0" : "=r"(c)); return c; }
#define cur (cpu()->curt)
static inline void wrmsr(u32 m, u64 v) { __asm__ volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }
static inline u64 rdmsr(u32 m) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(m)); return (u64)d << 32 | a; }
static inline void cpuid(u32 l, u32 s, u32 *a, u32 *b, u32 *c, u32 *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(l), "c"(s));
}
#define SEL_KCODE 0x10
#define SEL_KDATA 0x18
#define SEL_UCODE32 0x23
#define SEL_UDATA 0x2B
#define SEL_UCODE 0x33
#define VEC_TIMER 0xEF
#define VEC_RESCHED 0xEE
#define VEC_FLUSH 0xED
void cpu_init_bsp(void);
void cpu_init_aps(void);
void cpu_kick(int id);
void tlb_flush_mm(struct mm *mm, u64 a, u64 b);
void tlb_shove(struct mm *m, u64 gen), tlb_catch_up(struct cpu *c), flush_poll(struct cpu *c); u64 tlb_late(struct mm *m, u64 gen);
void lapic_arm(u64 at_ns);
extern u32 g_xsize;
extern u64 g_xmask;
void fpu_save(void *a);
void fpu_load(const void *a);
extern u8 *g_fpu_clean;

// ---- time
u64  now_ns(void);          // since boot
u64  wall_ns(void);
void wall_set(u64 ns);
struct timer { u64 at; void (*fn)(struct timer *); int cpu, idx, was; };
void timer_add(struct timer *t, u64 at);
void timer_del(struct timer *t);
void timers_run(void);

// ---- waiting
struct wait; struct waitq { struct wait *head; };
struct wait { struct wait *next, *prev; struct waitq *q; struct task *t; void (*fn)(struct wait *, u32); void *arg; u32 excl; };
void wq_add(struct waitq *q, struct wait *w);
void wq_del(struct wait *w);
void wq_wake(struct waitq *q, u32 ev);
void wq_wake_n(struct waitq *q, u32 ev, int n);
#define FOREVER (~0ull)
int  sleep_on(struct waitq *q, u64 deadline);     // 0 woken, -ETIMEDOUT, -ERESTART if a signal is waiting
int  sleep_hard(struct waitq *q);                 // signals can wait
int  sleep_till(struct waitq *q, u64 dl);    // the same, but not longer than that
void sleep_for(u64 ns);                           // no matter what
struct slock { u32 next, now; struct waitq q; };      // first come, first served, and you may sleep with it
void slock(struct slock *l); void sunlock(struct slock *l);
#define WAIT_FOR(q, cond, dl) ({ int _r = 0; while (!(cond)) { _r = sleep_on(q, dl); if (_r) { if (cond) _r = 0; break; } } _r; })

// ---- address spaces
struct file;
struct vma { u64 start, end; u32 prot, flags; struct file *file; u64 off; u64 pfn; u8 cache; struct vma *dead; void *priv; };
#define VMF_SHARED 1
#define VMF_STACK  2
#define VMF_PFN    4
#define VMF_VDSO   8
#define VMF_NORES  16
#define VMF_SEAL   32         // mseal: this mapping stays exactly as it is
int mm_sealed(struct mm *m, u64 a, u64 b); long mm_seal(struct mm *m, u64 a, u64 b);
struct mm {
    int ref, users;
    u64 pml4;
    struct vma **v; int n, cap;
    u64 brk0, brk, ceil, hint, gen, stack_top, arg0, arg1, env0, env1;
    u64 rss, sqz, sqat, vsize, auxv[48]; int seals;
    volatile u64 cpus, tgen;                  // who has it loaded, and how often something was taken out
    lk_t lk; volatile int own, wr; int deep, bf; struct vma *dead; struct bag *bag[2];
    char exe[256];
    struct file *exef;
};
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANON 0x20
#define MAP_32BIT 0x40
#define MAP_GROWSDOWN 0x100
#define MAP_POPULATE 0x8000
#define MAP_FIXED_NOREPLACE 0x100000
#define USER_TOP 0x7FFFFFFFF000ull
struct mm *mm_new(void);
struct mm *mm_fork(struct mm *o);
void mm_put(struct mm *m);
void mm_wipe(struct mm *m);
void mm_use(struct mm *m);
int  mm_fault(struct mm *m, u64 va, int write, int exec);      // under the big lock, may sleep
int  fault_quick(struct mm *m, u64 va, int write, int exec), mm_quick(struct registers *r, long *out);      // without. 0: do it the other way
int  vma_look(struct mm *m, u64 va, struct vma *o), vma_nth(struct mm *m, int i, struct vma *o);            // copies, the real ones move
struct page *mm_page(struct mm *m, u64 va, int write); long mm_brk(struct mm *m, u64 to); void mm_tidy(struct mm *m);
void mlk(struct mm *m), mulk(struct mm *m);
long mm_map(struct mm *m, u64 addr, u64 len, u32 prot, u32 flags, struct file *f, u64 off);
long mm_unmap(struct mm *m, u64 a, u64 b);
long mm_protect(struct mm *m, u64 a, u64 b, u32 prot);
long mm_remap(struct mm *m, u64 old, u64 olen, u64 nlen, int fl, u64 want);
long mm_advise(struct mm *m, u64 a, u64 len, int what);
u64  mm_phys(struct mm *m, u64 va);
int  mm_futex_key(struct mm *m, u64 va, int shared, u64 key[2]);
// ---- when memory runs out, see squeeze.c
#define SQ_ZERO (~0u)
extern u64 g_memmin, g_memlow, g_memhigh, g_pin_pages;
u32 sq_put(const void *pg, int zok); int sq_get(u32 id, void *pg), sq_more(u32 id), sq_full(void); void sq_drop(u32 id);
int mm_squeeze(struct mm *m, int *done); void mm_count(struct mm *m, u64 a, u64 b, u64 *in, u64 *sq); long mm_core(struct mm *m, u64 a, int n, u8 *o);
void squeeze_init(void), mem_short(void), mem_wait(void); int mem_files(void); struct proc; int drm_owner(struct proc *p);

// ---- user memory
static inline int uok(u64 p, u64 n) { return p < USER_TOP && n <= USER_TOP - p; }
// i if it's below n, 0 if not, without a branch. A CPU that guesses its way past the check doesn't get anywhere with it.
static inline u64 below(u64 i, u64 n) { u64 m; __asm__("cmp %2, %1; sbb %0, %0" : "=r"(m) : "r"(i), "rm"(n) : "cc"); return i & m; }
int  copy_in(void *d, u64 u, u64 n);
int  copy_out(u64 u, const void *s, u64 n);
int  zero_out(u64 u, u64 n);
long str_in(char *d, u64 u, u64 cap);     // length, -EFAULT or -ENAMETOOLONG
#define GET(x, u) copy_in(&(x), (u64)(u), sizeof(x))
#define PUT(u, x) copy_out((u64)(u), &(x), sizeof(x))
struct iov { u64 base, len; };
struct uio { struct iov *v; int n, i; u64 off, left; int kern; };
void uio_one(struct uio *u, struct iov *slot, void *p, u64 n, int kern);
long uio_put(struct uio *u, const void *s, u64 n);    // kernel -> caller
long uio_get(struct uio *u, void *d, u64 n);          // caller -> kernel
long uio_dry(struct uio *u, void *k, u64 n, int in);   // the same with a spinlock held: stops where it would have to fault
int uio_ready(struct uio *u, u64 n, int in);           // and this brings in the pages it stopped at, without the lock
long uio_zero(struct uio *u, u64 n);
int  uio_user(struct uio *u, struct iov *tmp, int cap, u64 iov, int n);

// ---- files
typedef struct { u64 sec, nsec; } tspec;
struct kstat {
    u64 dev, ino, nlink; u32 mode, uid, gid, pad; u64 rdev; i64 size, blksize, blocks;
    tspec atime, mtime, ctime; i64 un[3];
};
#define S_IFMT 0170000
#define S_IFSOCK 0140000
#define S_IFLNK 0120000
#define S_IFREG 0100000
#define S_IFBLK 0060000
#define S_IFDIR 0040000
#define S_IFCHR 0020000
#define S_IFIFO 0010000
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define O_ACC 3
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_EXCL 0200
#define O_NOCTTY 0400
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_NONBLOCK 04000
#define O_DIRECT 040000
#define O_DIRECTORY 0200000
#define O_NOFOLLOW 0400000
#define O_CLOEXEC 02000000
#define O_PATH 010000000
#define O_TMPFILE 020000000

struct dentry; struct sb; struct file; struct dirctx;
struct iops {
    long (*lookup)(struct inode *d, const char *n, struct inode **out);
    long (*create)(struct inode *d, const char *n, u32 mode, u64 rdev, const char *link, struct inode **out);
    long (*link)(struct inode *d, const char *n, struct inode *i);
    long (*unlink)(struct inode *d, const char *n, struct inode *i);
    long (*rename)(struct inode *od, const char *on, struct inode *nd, const char *nn, struct inode *i, struct inode *victim);
    long (*readlink)(struct inode *i, char *b, u64 n);
    long (*readdir)(struct file *f, struct dirctx *c);
    long (*fill)(struct inode *i, u64 idx, void *pg);
    long (*store)(struct inode *i, u64 idx, void *pg);
    void (*ahead)(struct inode *i, u64 idx, int n);  // optional: read a run in one go
    long (*sync)(struct inode *i);                  // after a batch of stores. Says whether they all made it
    void (*look)(struct inode *i);                  // optional: bring the numbers up to date before a stat
    long (*trunc)(struct inode *i, u64 size);
    long (*touch)(struct inode *i);                 // metadata changed, write it back some day
    void (*evict)(struct inode *i);                 // last reference is gone
    long (*open)(struct inode *i, struct file *f);
    struct dentry *(*follow)(struct inode *i);      // /proc magic links
};
struct fops {
    long (*read)(struct file *f, struct uio *u, u64 *pos);
    long (*write)(struct file *f, struct uio *u, u64 *pos);
    u32  (*poll)(struct file *f, struct waitq **q);  // q[0] and q[1] may be filled in
    long (*ioctl)(struct file *f, u32 cmd, u64 arg);
    long (*mmap)(struct file *f, struct vma *v);
    void (*close)(struct file *f);
    long (*readdir)(struct file *f, struct dirctx *c);
    long (*seek)(struct file *f, i64 off, int wh);
    void (*vma_dup)(struct vma *v); void (*vma_drop)(struct vma *v);
    u64  (*pfn)(struct vma *v, u64 n);                // VMF_PFN pages that aren't in a row: which one is n?
};
struct inode {
    struct dentry *al;                  // a folder's names, one for each mount that shows it
    int ref; u32 mode, uid, gid; u64 ino, size, nlink, rdev, blocks;
    tspec at, mt, ct;
    struct sb *sb; const struct iops *op; const struct fops *fop;
    struct page *pages, *wet, *wetl; u32 npages, nwet, wmaps; u64 top; int dirty, dead, flushing;   // wet: what the disk doesn't have yet, oldest first. top: no page beyond this. dirty: 1 on the list, 2 on it and being written out
    void *priv; struct inode *hnext, *dprev, *dnext; u32 syncgen, dgen; struct slock wr; struct load *ld; u64 sa, sz; int emptied, werr;      // wr: one writer at a time. emptied: cut to nothing, and hopefully about to be filled again. werr: a write that failed later on. sa, sz: pages that couldn't be fetched together, so one by one
    void *sock, *pipe; struct waitq lockq; void *locks;
    struct watch *watches; int seals, flk_ex, flk_sh; struct file *flk_own;
};
#define SEALABLE 0x100          // a memfd. The low bits are F_SEAL_*: 1 seal, 2 shrink, 4 grow, 8 and 16 write
struct load { u64 n, lim; struct waitq q; };     // pages that still have to go to a disk, and how many of those are fine
struct bdev;
struct sb { const char *type; char src[64]; u64 dev; struct bdev *disk; struct dentry *root; int ro, nocache; void *priv; struct inode *dl, *dt; u32 wbgen; struct task *fl; struct waitq fq; struct slock wlk; int stop;      // dl: files with something to write, oldest first. fl: whoever brings that to the disk
            long (*statfs)(struct sb *, u64 out[16]); long (*sync)(struct sb *); struct sb *next; int nm; void (*bye)(struct sb *);
            long (*fsync)(struct sb *, struct inode *, int lazy), (*again)(struct sb *, int how); };      // lazy: the times on it can wait. how: 1 read only, 2 even if it's damaged
struct proc; struct task;
// One place where a filesystem, or a corner of one, hangs in the tree. See mnt.c
struct mnt { int id, fl, set, lock, dead, hid, ord; struct mns *ns; struct mnt *up, *next, *copy; struct sb *sb; struct dentry *root, *at; const char *sub, *ty; char src[64]; };
struct mns { int ref, id; struct userns *un; struct mnt *list; struct dentry *root; struct mns *next, *late; };
extern struct sb g_nsfs; struct dentry *ns_file(struct proc *q, int k, const char *name); long do_setns(struct file *f, int fl);
struct dentry { int ref, cls; struct dentry *parent, *hnext, *kids, *sib, *sibp, *lprev, *lnext; struct inode *i; struct dentry *mnt, *covered, *anext; struct sb *sb; struct mnt *m; u32 hash; char name[]; };
struct ra { u32 n, any; u64 next, mark, end; };      // reading ahead: how much at a time, where the reader should turn up next, when it's time for more, and how far that already goes. any: they said it'll be all over the place
struct file {
    int ref; u32 flags; u64 pos; struct inode *i; struct dentry *d; const struct fops *op; void *priv;
    struct epitem *eps; int owner; struct ra ra, mra; int pidns, excl; struct flk *fl;
};
struct dirctx { struct uio *u; u64 cap; int full, any, compat; };
int  dir_emit(struct dirctx *c, const char *n, int len, u64 ino, u64 nextpos, u32 mode);

struct inode *inode_new(struct sb *sb, u32 mode, const struct iops *op, const struct fops *fop);
void inode_get(struct inode *i);
void inode_put(struct inode *i);
void inode_dirty(struct inode *i);
void inode_stat(struct inode *i, struct kstat *st);
struct page *cache_get(struct inode *i, u64 idx);                 // referenced and filled, or ERR_PTR
struct page *cache_peek(struct inode *i, u64 idx);                // referenced or 0
struct page *cache_new(struct inode *i, u64 idx, int zero);       // 0 without memory, -EEXIST if there is one by now
void cache_dirty(struct page *p), cache_shared(struct page *p);      // shared: a program writes to it whenever it likes
void cache_drop(struct inode *i, u64 from);
long cache_flush(struct inode *i); int cache_has(struct inode *i, u64 x); u64 cache_waiting(void);
void cache_ahead(struct inode *i, u64 idx, int n), cache_let(struct inode *i, u64 a, u64 z); struct page *cache_near(struct inode *i, struct ra *r, u64 x); void cache_empty(void);      // near: for a mapped file
long gen_read(struct file *f, struct uio *u, u64 *pos);
long gen_write(struct file *f, struct uio *u, u64 *pos);
long file_kread(struct file *f, u64 off, void *b, u64 n);
long file_kwrite(struct file *f, u64 off, const void *b, u64 n);
extern const struct fops reg_fops, dir_fops;
int  may(struct inode *i, int mask);        // 4 read, 2 write, 1 exec; 0 or -EACCES
void d_drop(struct dentry *d);
struct dentry *d_attach(struct dentry *par, const char *name, struct inode *i);
extern struct sb *g_sbs, g_bsb; struct load *load_of(struct inode *i); void sb_writeback(struct sb *s, int maps), sb_watch(struct sb *s), sb_leave(struct sb *s);      // g_bsb: the disks themselves, as files
extern struct sb *g_sbs; extern struct slock g_sbl;      // the lock is for walking the list, since a sync takes its time
extern volatile u64 d_seq;                 // odd while the tree of names is being rearranged. st_quick looks before and after
#define D_MOVE() __atomic_add_fetch(&d_seq, 1, __ATOMIC_SEQ_CST)
void vfs_init(void);
void vfs_sync(void);
void vfs_writeback(int maps);              // maps: also files someone has mapped and may be scribbling on
long vfs_fsync(struct inode *i, int lazy), vfs_trunc(struct inode *i, u64 n);
void page_sort(struct page **a, int n);
#define AT_FDCWD (-100)
// openat2: how far a path may wander. 1 stay on this mount, 2 no magic links, 4 no links at all, 8 never above top, 16 top is the root
struct fence { struct dentry *top; struct mnt *m; u32 how; };
#define LK_NOFOLLOW 1
#define LK_PARENT 2       // stop at the parent, last name in *last
struct dentry *path_walk(struct dentry *at, const char *path, int fl, char *last);
struct dentry *path_at(int dfd, const char *path, int fl, char *last);
struct dentry *d_lookup(struct dentry *d, const char *name);
void d_get(struct dentry *d);
void d_put(struct dentry *d);
int  d_path(struct dentry *d, char *out, int cap), d_path_in(struct dentry *d, struct dentry *root, char *out, int cap);      // the second says no if d isn't under root
static inline int d_ro(struct dentry *d) { return d->sb && (d->sb->ro || (d->m && d->m->fl & 1)); }
void d_name(struct dentry *d, struct inode *i), d_stale(struct dentry *p, const char *n);      // it exists now. / what others remember about p's n is out of date
extern struct dentry *g_root; extern struct mns *g_mns;
void mnt_free(struct mnt *m), mns_put(struct mns *n), mns_copy(struct proc *p), vfs_forget(struct mnt *m), un_put(struct userns *u);
long do_mount(const char *s, const char *t, const char *ty, u32 fl, const char *op), do_umount(const char *t, u32 fl), do_pivot(const char *a, const char *b);
struct sb *tmpfs_new(u32 mode), *procfs_new(void), *sysfs_new(void), *devfs_new(void), *ext2_mount(struct inode *bi, int how);
u32 uid_in(u32 v), gid_in(u32 v), uid_out(u32 v), gid_out(u32 v); int ns_cap(int c), can_peek(struct proc *q);
struct pidns; int ns_pid_at(struct proc *p, struct pidns *n), ns_tid_at(struct task *t, struct pidns *n), ns_num_at(int id, struct pidns *n); void ns_hold(struct pidns *n), ns_put(struct pidns *n);      // numbers as somebody else sees them
struct proc *proc_at(int id, struct pidns *n); struct task *task_at(int id, struct pidns *n);
struct file *file_new(struct inode *i, struct dentry *d, const struct fops *op, u32 fl);
struct file *file_open(struct dentry *at, const char *path, u32 fl, u32 mode);
void file_get(struct file *f);
void file_put(struct file *f);
long vfs_mknod(struct dentry *at, const char *path, u32 mode, u64 rdev, const char *link);
long vfs_mount(struct sb *sb, const char *at);
struct inode *tmpfs_file(const char *name, u64 size);    // nameless, for memfd and friends
struct sb *fat_mount(struct inode *bdev, int ro, const char *opts);
void dev_add(const char *path, u32 mode, u64 rdev, const struct fops *op, void *priv);
void sys_dev(const char *path, const char *sub, const char *name, u64 rdev, const char *node, const char *db);
void sys_add(const char *path, const char *text);
void sys_link(const char *path, const char *to);
const struct fops *dev_fops(u64 rdev, void **priv, u32 mode);
#define EBADFD 77
#define MKDEV(a, b) (((u64)(a) << 8 & 0xfff00) | ((b) & 0xff) | ((u64)((b) & ~0xffu) << 12))
void notify_ev(struct inode *dir, const char *name, u32 mask, struct inode *self);
void notify_at(struct dentry *x, u32 mask);
void notify_gone(struct inode *i);

#define POLLIN 1
#define POLLPRI 2
#define POLLOUT 4
#define POLLERR 8
#define POLLHUP 16
#define POLLNVAL 32
#define POLLRDHUP 0x2000

// ---- fd tables
struct fdt { int ref, cap; struct file **f; u8 *cx; void *old; lk_t l; };      // l: for changing it
struct file *fd_grab(struct fdt *t, int fd); int rd_quick(struct registers *r, long *out), pp_quick(struct registers *r, long *out), op_quick(struct registers *r, long *out), cl_quick(int fd, long *out), fd_swap(struct file *f, int n, int cx), st_quick(struct registers *r, long *out);
struct file *fd_file(int fd);                        // borrowed ref is taken: file_put it
int  fd_install(struct file *f, int from, int cloexec);
long fd_close(int fd);
struct fdt *fdt_clone(struct fdt *o);
void fdt_put(struct fdt *t);
void fdt_cloexec(struct fdt *t);

// ---- processes
#define NSIG 64
struct ksigact { u64 fn, flags, rest, mask; };
struct sighand { int ref; struct ksigact a[NSIG]; };
struct siginfo { int signo, err, code, pad; union { struct { int pid; u32 uid; u64 val; i64 ut, st; } k; struct { u64 addr; } f; u8 raw[112]; }; };
#define NSDEEP 6
struct pidns { int ref, lvl, next, dead, id; struct pidns *up; struct proc *init; };
struct idmap { int n; struct { u32 in, out, n; } e[5]; };
struct userns { int ref, nogrp, id, cnt, max; struct userns *up; u32 uid, gid; struct idmap u, g; };
struct uts { int ref, id; char n[65]; };
struct filter;
struct sigq { struct sigq *next; struct siginfo si; };
struct proc {
    int pid, ppc, pgid, sid, nthreads, exiting, code, zombie, stopped, stop_note, cont_note, vforked;
    struct proc *parent, *kids, *sib, *hnext;
    struct task *threads, *leader;
    struct dentry *cwd, *root; u32 umask; int nnp; u32 persona;
    u32 uid, euid, suid, gid, egid, sgid; u32 groups[32]; int ngroups, oom, oomlo;
    u64 pending; struct sigq *sq;
    struct waitq waitq, exitq, vforkq;
    struct tty *tty; int exit_signal, dumpable, subreaper, ptid;        // ptid: which of the parent's threads made it
    u64 rlim[16][2], start_ns, utime, stime, cutime, cstime, minflt; int keepcaps, capk;
    struct timer itimer; u64 it_next, it_int;
    struct ptimer *ptimers;
    char comm[16];
    // Which box it lives in, see sandbox.c. v[] is its number at every level, upid the one it sees itself.
    struct pidns *ns, *kidns; struct userns *un; int v[NSDEEP], upid, net, ipc, fsg, cgn; u64 cap[2]; struct mns *mns; struct uts *uts;
    struct proc *trby; struct ptnote { struct ptnote *next; int tid, code; } *notes;
};
enum { T_RUN, T_SLEEP, T_HARD, T_STOP, T_DEAD };
struct task {
    u64 rsp; u8 *kstack; struct registers *regs;
    int state, tid, oncpu, lastcpu, onq, resched, wok, killed, kthread;
    struct proc *p; struct mm *mm; struct fdt *fd; struct sighand *sh;
    struct task *tnext, *hnext, *qn, *qp;
    u64 fsb, gsb; u8 *fpu;
    u64 mask, savedmask, pending; int restoremask; struct sigq *sq; struct fence *fence;
    u64 alt_sp, alt_sz; u32 alt_fl;
    u64 ctid, robust; u32 robust_len;
    u64 vrun, ran, utime, stime, mark; int nice;
    struct timer tm; int timed;
    int exit_code; void (*kfn)(void *); void *karg;
    u64 fx_key[2]; u32 fx_bits; struct task *fxn; volatile int fx_woken;
    char comm[16]; u64 lastsys; int err_no; u64 tls32[3]; u16 fs, gs, ds, es; struct waitq dummyq;
    u32 pdeath, seccomp; u64 rseq; struct filter *sec; int v[NSDEEP], utid;
    int tail; u32 flt;                        // a quick call that ended up waiting after all
    struct jnl *jh; int jn, held;             // in the middle of a change to this disk, so many deep. How many slow locks it has
    u64 redo, until;                          // a timed wait cut short by a stop picks up with the time it had left
    struct proc *trp; u32 topt; int seized, tst, trep, tsig, tmode, tintr, tsys, tiret, insys; u64 tmsg; struct siginfo tsi;      // being traced, see ptrace.c
};
int pt_stop(int sig, int ev, struct siginfo *si), pt_enter(struct registers *r), pt_clone(struct task *t, u64 fl, int exitsig), pt_wait(struct proc *me, int pid, int keep, int *st, int *any), pt_tracer(struct proc *p);
void pt_leave(void), pt_exec(void), pt_exit(int code), pt_proc_gone(struct proc *p);
long do_ptrace(int op, int pid, u64 addr, u64 data);
int mm_poke(struct mm *m, u64 va, void *buf, u64 n, int wr);
extern struct proc *g_init;
struct task *task_new_kernel(void (*fn)(void *), void *arg, const char *name);
struct task *task_find(int tid);
struct proc *proc_find(int pid);
struct proc *proc_next(int pid);          // the one after pid, for /proc
// The same, by the numbers the caller goes by.
struct proc *proc_see(int id); struct task *task_see(int id); int ns_pid(struct proc *p), ns_tid(struct task *t), ns_num(int id), ns_glob(int id), ns_is_init(struct proc *p), ns_cap(int c);
void ns_number(struct task *t), ns_leave(struct proc *p), ns_free(struct proc *p), fs_shared(void); struct proc *ns_heir(struct proc *p);
long ns_check(u64 fl), ns_clone(struct proc *p, struct proc *from, u64 fl), do_unshare(u64 fl), do_seccomp(u32 op, u32 fl, u64 arg);
int sec_ok(struct registers *r), sec_enter(struct registers *r); void sec_get(struct filter *f), sec_put(struct filter *f); int sec_count(struct filter *f);
void sched_init(void);
void sched(void);
void sched_wake(struct task *t), prod(struct task *t), arrive(void);
int doze(volatile int *woken, u64 dl);
void sched_yield_now(void);
NORETURN void idle_loop(void); u64 idle_time(int i);
NORETURN void task_exit(int code);
NORETURN void proc_exit(int code);
long do_clone(struct registers *r, u64 fl, u64 sp, u64 ptid, u64 ctid, u64 tls, u64 pidfd, int exitsig);
long do_exec(struct registers *r, struct file *f, const char *path, char **argv, char **envp);
long do_wait4(int pid, u64 st, int opt, u64 ru, struct siginfo *si);
long futex_wake_addr(struct mm *m, u64 va, int n);
long do_futex(u64 va, int op, u32 val, u64 to, u64 va2, u32 val3);
struct proc *user_boot(const char *path, char **argv, char **envp);

// ---- signals
enum { SIGHUP = 1, SIGINT, SIGQUIT, SIGILL, SIGTRAP, SIGABRT, SIGBUS, SIGFPE, SIGKILL, SIGUSR1, SIGSEGV, SIGUSR2,
       SIGPIPE, SIGALRM, SIGTERM, SIGSTKFLT, SIGCHLD, SIGCONT, SIGSTOP, SIGTSTP, SIGTTIN, SIGTTOU, SIGURG, SIGXCPU,
       SIGXFSZ, SIGVTALRM, SIGPROF, SIGWINCH, SIGIO, SIGPWR, SIGSYS };
#define SBIT(n) (1ull << ((n) - 1))
int  sig_waiting(struct task *t);
void sig_send_proc(struct proc *p, int n, struct siginfo *si);
void sig_send_task(struct task *t, int n, struct siginfo *si);
void sig_send_pgrp(int pg, int n);
void sig_fault(int n, int code, u64 addr, struct registers *r);
void sig_deliver(struct registers *r, int insys);
long sig_return(struct registers *r);
void sig_flush(struct sigq **q);

// ---- odds and ends
long sys_dispatch(struct registers *r);
u32  krand(void);
void krand_bytes(void *b, u64 n);
void klog_read(char *b, u64 *n); int klog_line(u64 *at, char *b, int max);
long pty_open_master(struct file *f);
struct tty;
void inet_init(void);
void inet_poll(void);
void input_init(void);
void drm_init(void);
void snd_init(void);
void blockdev_init(void);
void input_poll(void);
struct file *unix_socket(int type);
long sock_create(int dom, int type, int proto, struct file **out);
u32  crc32c(u32 c, const void *p, u64 n);
extern char g_cmdline[256];
extern int  g_trace;
int  pipe_make(struct file **r, struct file **w, u32 fl);
