// What a filesystem does between j_begin and j_end happens completely or not at all, whatever the power does.
#pragma once
#include "block.h"
struct jnl {
    struct bdev *b; u32 *map, size, first, max;      // map[k]: where the log's k-th block is on the disk. max: a change this big gets written down first
    u32 head, tail, tseq, seq, done;                 // next free block, the oldest that still matters and its number, the number being filled, the last one that's safe
    int open, closed, bad; u32 tears; struct waitq q; struct slock lk;      // tears: how often the disk had lost something when we started. One more, and it's over
    struct page *run[512], *rev, *home[2048], *pool; int nrun, nrev, nhome, npool;      // being changed. taken back. safe, but not where it belongs yet. spares
    struct { u32 seq, at; } t[1024]; u32 t0, tn;     // where in the log each change starts
    struct page *sb, *hd, *sc, **v; u64 last, commits, blocks;
    void *fs; void (*before)(void *fs); long (*data)(void *fs); void (*after)(void *fs, u32 seq); void (*broke)(void *fs);
};
struct jnl *j_open(struct bdev *b, u32 *map, u32 n, int *ran);      // brings home whatever the last session left behind. ran: how many changes, or -1 if it went down with an error
long j_start(struct jnl *j), j_stop(struct jnl *j); void j_free(struct jnl *j);
void j_begin(struct jnl *j), j_end(struct jnl *j);                  // they nest. Not while something someone inside could need is locked
int  j_full(struct jnl *j);                                         // inside: time to end it and begin again, if there's a good place for it
void j_dirty(struct jnl *j, struct page *p);                        // this block changed
void j_forget(struct jnl *j, u32 b);                                // this one is free again, and no old copy may come back over what goes there next
long j_sync(struct jnl *j);                                         // not inside. Everything so far is safe when it returns
long j_firm(struct jnl *j);                                         // everything written so far is on there, and nothing got lost since the start
void j_tidy(struct jnl *j);                                         // now and then, when nobody's waiting
int  j_peek(struct jnl *j, u64 b, void *to);                        // newer than what the disk has at home?
struct page *j_page(struct jnl *j); void j_unpage(struct jnl *j, struct page *p);      // a page, even when there are none
void j_make(void *first, u32 n, const u8 *uuid, u32 seq);           // a fresh log's first block
