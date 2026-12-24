#pragma once
#include "k.h"
#include "blk.h"
struct ramhdr { char magic[8]; u64 size; u32 chunk, pad; u64 nchunk; u8 rest[32]; };   // then nchunk + 1 offsets
struct ramimg; struct jnl; struct keep; struct trip; struct dops;
struct piece { u64 at, st, n; };         // blocks at.. of a file start at sector st of the partition it's on
struct bdev {
    char name[20], label[40]; blkdev_t *d; struct bdev *whole; struct ramimg *ram; u64 start, nsec, rdev; struct inode *in; struct slock lk; u8 *bounce; int clean, knum; struct keep *keep;      // keep: the USB edition's memory, and which of its two disks this is
    int gone, torn;                // gone: pulled out. Whatever comes back is a different disk. torn: it was without power for a moment, so what it only had in its head is gone
    unsigned blinks, tears;        // how often that may have happened, and how often something really got lost
    int shy, ro, ss, slow;         // shy: the driver shares state with an interrupt handler, so keep the big lock. ss: sectors are 512 << ss. slow: it has to spin
    u64 nrd, nwr, safe; u64 wb; int wn, wout, werr; void *wv[64]; struct waitq wq;      // safe: nwr when the disk last promised it's all on there. The rest is a batch being packed, and how much is on its way
    const struct dops *ops; void *drv, **vv; struct trip *fly, *last, *hold; int nfly, nw[2], deep, most, open, busy, poll, deaf, hurt, dead, row, ticking; u8 gen; u32 nirq, sirq, nback; u64 pos, cost, wt; u32 wpg; struct load ld; struct waitq room, work; struct timer tick;      // see disk.c
    struct piece *pc; int npc; u32 pin;                     // not a real partition, but a file in pieces. pin: on the partition, the file ThunderOS runs from
    struct jnl *j; int users, excl; u32 seen;                     // a journal with newer versions of some blocks. Mounted, so hands off
};
#define NBDEV 64
int bd_busy(struct bdev *b); int fat_iso(struct bdev *b, const char *made, struct piece **pc, u64 *size, u32 *first);
#define BI2(f) ((struct bdev *)(f)->priv)
extern struct bdev *g_bdev[NBDEV]; extern int g_nbdev; extern struct waitq g_diskq;      // g_diskq: a new one showed up
long bd_rw(struct bdev *b, u64 blk, void **va, int n, int wr);
void bd_send(struct bdev *b, u64 blk, void **va, int n, int how, void (*say)(void *arg, void **va, int n, long err), void *arg);      // nobody waits. say hears how it went, possibly in several parts
struct bunch { struct bdev *b; int how, n, out; u64 at; long r; struct waitq q; void *v[64]; };      // many at once, and one wait for all of them. r: the first thing that went wrong
void bunch_add(struct bunch *g, u64 at, void *p); long bunch_end(struct bunch *g);
int bd_later(struct bdev *b, u64 blk, void **va, int n, void (*say)(void *arg, void **va, int n, long err), void *arg);      // reading, by somebody else. 0: do it yourself
long disk_rw(struct bdev *b, u64 blk, void **va, int n, int wr), disk_barrier(struct bdev *b); void disk_rest(struct bdev *w);
long bd_barrier(struct bdev *b); void bd_settle(void);                // everything written so far is on the disk for good
long bd_order(struct bdev *b);                  // or just: nothing from now on gets there before it
int j_peek(struct jnl *j, u64 b, void *to);
void bd_scan(void), usbdisk_mark(struct bdev *w, u64 at);
struct inode *live_find(int toram, const char *iso), *keep_find(int *news);
int cd_init(void);
struct inode *blockdev_inode(u64 rdev);
struct page *ahead_claim(struct inode *i, u64 x); void ahead_done(struct page *p, int bad), ahead_told(void *arg, void **va, int n, long err);
void cache_forget(struct inode *i, u64 x);
