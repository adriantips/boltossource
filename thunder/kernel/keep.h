#pragma once
#include "block.h"
struct keep;
long keep_rw(struct bdev *b, u64 blk, void **va, int n, int wr); long keep_barrier(struct bdev *b); void keep_drop(struct bdev *b, u64 blk, u64 n);
u64 keep_left(struct bdev *b);                                      // blocks that can still be written, whatever the filesystem believes
long keep_make(struct bdev *d, struct bdev *base); struct bdev *keep_open(struct bdev *d, struct bdev *base, int *news); void keep_stop(void), keep_tell(struct bdev *b), keep_tell_(struct bdev *b, u64 *o);
struct bdev *keep_on(struct bdev *b);                               // the stick it's really on
int keep_can(void), keep_ready(void); long keep_okay(u32 on, u32 off); const char *live_on(void); struct bdev *bd_disk(const char *name, u64 nsec, const char *label);
