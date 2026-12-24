// Disks. Everything above this talks in 4 KiB blocks.
#include "k.h"
#include "disk.h"
#include "keep.h"
#include "timeout.h"

struct bdev *g_bdev[NBDEV]; int g_nbdev;
static long b_fsync(struct sb *s, struct inode *i, int lazy) { (void)s; (void)lazy; long r = cache_flush(i), k = bd_barrier(i->priv); return r ? r : k; }
struct sb g_bsb = { .type = "bdev", .dev = 3, .fsync = b_fsync };

void slock(struct slock *l) { u32 me = l->next++; while (l->now != me) sleep_hard(&l->q); if (cur) cur->held++; }
void sunlock(struct slock *l) { l->now++; if (cur) cur->held--; wq_wake(&l->q, 1); }

// ---- LZ4 blocks, for the live image
int unlz4(const u8 *s, u32 n, u8 *d, u32 cap) {
    const u8 *e = s + n; u8 *o = d, *oe = d + cap;
    while (s < e) {
        u32 t = *s++, l = t >> 4;
        if (l == 15) { u8 c; do { if (s >= e) return -1; c = *s++; l += c; } while (c == 255); }
        if (l > (u32)(e - s) || l > (u32)(oe - o)) return -1;
        memcpy(o, s, l); s += l; o += l;
        if (s >= e) break;
        u32 off = s[0] | (u32)s[1] << 8; s += 2; l = t & 15;
        if (!off || off > (u32)(o - d)) return -1;
        if (l == 15) { u8 c; do { if (s >= e) return -1; c = *s++; l += c; } while (c == 255); }
        l += 4; if (l > (u32)(oe - o)) return -1;
        const u8 *m = o - off;
        if (off >= 8) { while (l >= 8) { *(u64 *)o = *(const u64 *)m; o += 8; m += 8; l -= 8; } }
        while (l--) *o++ = *m++;
    }
    return (int)(o - d);
}
// The live system: packed chunks on the stick (or in memory), and whatever has been written since, kept in memory.
#define BIG (4ull << 20)
#define RAW 64                                                      // pages of packed stuff in one trip. That's about eight chunks
struct slot { u8 *b; u64 idx, used; int busy; };                    // an unpacked chunk. busy: somebody is still at it
struct ramimg { u8 **base; struct bdev *src; struct ramhdr *h; const u64 *off; struct slot c[32]; u8 *raw[3]; int inuse[3]; u64 clk; void ***ov; struct slock lk; struct waitq q; };
static struct slot *slot_of(struct ramimg *r, u64 ch) { for (u32 k = 0; k < ARRLEN(r->c); k++) if (r->c[k].idx == ch) return &r->c[k]; return 0; }
static long unpack(struct ramimg *r, u64 ch, u64 last) {            // this chunk, and those behind it that are wanted too. Nobody has to wait who doesn't want one of these
    int w = 0, k = 0; while (w < 3 && r->inuse[w]) w++; if (w == 3) { sleep_hard(&r->q); return 0; }
    struct slot *s[RAW / 4]; u64 a = r->off[ch] & ~4095ull; u32 z = r->h->chunk; long e = 0;
    for (; k < (int)ARRLEN(s); k++) {
        u64 c = ch + (u64)k; struct slot *o = 0; if (k && (c > last || c >= r->h->nchunk || r->off[c] == r->off[c + 1] || r->off[c + 1] - a > RAW * 4096 || slot_of(r, c))) break;
        for (u32 i = 0; i < ARRLEN(r->c); i++) if (!r->c[i].busy && (!o || r->c[i].used < o->used)) o = &r->c[i];
        if (!o) break; o->idx = c; o->busy = 1; o->used = ++r->clk; s[k] = o;
    }
    if (!k) { sleep_hard(&r->q); return 0; }
    r->inuse[w] = 1; u8 *raw = r->raw[w]; u64 end = r->off[ch + (u64)k]; int bad = 0;
    if (!r->base) { void *v[RAW]; int n = 0; for (u64 x = a; x < end; x += 4096) { v[n] = raw + n * 4096; n++; } e = bd_rw(r->src, a >> 12, v, n, 0); }
    IO_OPEN();
    for (int i = 0; i < k && !e; i++) {
        u64 x = r->off[ch + (u64)i], y = r->off[ch + (u64)i + 1]; const u8 *p = raw + (x - a);
        if (r->base) { p = r->base[x / BIG] + x % BIG; if (x / BIG != (y - 1) / BIG) { u64 m = BIG - x % BIG; memcpy(raw, p, m); memcpy(raw + m, r->base[x / BIG + 1], y - x - m); p = raw; } }
        if (y - x == z) memcpy(s[i]->b, p, z); else if (unlz4(p, (u32)(y - x), s[i]->b, z) != (int)z) { bad = i + 1; e = -EIO; }
    }
    IO_CLOSE();
    if (bad) kprintf("[live] chunk %lu is damaged\n", ch + (u64)bad - 1);
    for (int i = 0; i < k; i++) { s[i]->busy = 0; if (e) s[i]->idx = ~0ull, s[i]->used = 0; } r->inuse[w] = 0; wq_wake(&r->q, 1); return e;
}
static long ram_read(struct bdev *b, u64 blk, void **va, int n) {
    struct ramimg *r = b->ram; u32 per = r->h->chunk / 4096; long e = 0; int c = 0;
    for (int i = 0; i < n && !e;) {
        u64 x = blk + (u64)i, ch = x / per; void **l1 = b->clean ? 0 : r->ov[x >> 9]; struct slot *s;
        if (l1 && l1[x & 511]) copy_page(va[i++], l1[x & 511]);
        else if (ch >= r->h->nchunk || r->off[ch] == r->off[ch + 1]) zero_page(va[i++]);
        else if (!(s = slot_of(r, ch))) { e = unpack(r, ch, (blk + (u64)n - 1) / per); continue; }
        else if (s->busy) { sleep_hard(&r->q); continue; }
        else { s->used = ++r->clk; copy_page(va[i++], s->b + x % per * 4096); }
        if (!(++c & 31)) bkl_breath();
    }
    return e;
}
static long ram_write(struct bdev *b, u64 blk, void **va, int n) {
    struct ramimg *r = b->ram; long e = 0; if (b->clean) return -EROFS;
    slock(&r->lk);
    for (int i = 0; i < n && !e; i++, blk++) {
        void ***l1 = &r->ov[blk >> 9]; struct page *p;
        if (!*l1) { if (!(p = alloc_pages(0, A_ZERO))) { e = -ENOSPC; break; } *l1 = pg_va(p); }
        if (!(*l1)[blk & 511]) { if (!(p = alloc_pages(0, 0))) { e = -ENOSPC; break; } pgf_on(p, PGF_PIN); copy_page(pg_va(p), va[i]); (*l1)[blk & 511] = pg_va(p); } else copy_page((*l1)[blk & 511], va[i]);
    }
    sunlock(&r->lk); return e;
}

// ---- everything ends up here
long bd_rw(struct bdev *b, u64 blk, void **va, int n, int wr) {
    if (blk + (u64)n > (b->nsec + 7) / 8) return -EIO;
    if (b->keep) return keep_rw(b, blk, va, n, wr);
    if (b->ram) return wr ? ram_write(b, blk, va, n) : ram_read(b, blk, va, n);
    return disk_rw(b, blk, va, n, wr);
}
// Some disks can't send anything off, they have to look things up or unpack them. A few hands do the waiting for whoever is in a hurry.
struct job { struct job *next; struct bdev *b; u64 blk; int n; void (*say)(void *, void **, int, long), *arg; void *va[]; };
static struct job *jobs, **jobz = &jobs; static struct waitq jobq; static int nhand, nfree;
static void fetcher(void *a) {
    (void)a; for (;;) { struct job *j = jobs; if (!j) { nfree++; sleep_hard(&jobq); nfree--; continue; } if (!(jobs = j->next)) jobz = &jobs; long r = bd_rw(j->b, j->blk, j->va, j->n, 0); j->say(j->arg, j->va, j->n, r); kfree(j); }
}
int bd_later(struct bdev *b, u64 blk, void **va, int n, void (*say)(void *arg, void **va, int n, long err), void *arg) {
    struct job *j = b->keep || b->ram ? kmalloc(sizeof *j + (u64)n * 8) : 0; if (!j) return 0;
    *j = (struct job){ .b = b, .blk = blk, .n = n, .say = say, .arg = arg }; memcpy(j->va, va, (u64)n * 8); *jobz = j; jobz = &j->next;
    if (nfree) wq_wake(&jobq, 1); else if (nhand < 3) { nhand++; task_new_kernel(fetcher, 0, "fetch"); } return 1;
}
// Lots of blocks from all over the place. They go off as they come, and what lies next to each other goes together.
static void g_told(void *arg, void **va, int n, long err) { struct bunch *g = arg; (void)va; if (err && !g->r) g->r = err; if (!(g->out -= n)) wq_wake(&g->q, 1); }
static void g_go(struct bunch *g) { void *v[ARRLEN(g->v)]; int n = g->n; if (!n) return; memcpy(v, g->v, (u64)n * 8); g->n = 0; g->out += n; bd_send(g->b, g->at, v, n, g->how, g_told, g); }
void bunch_add(struct bunch *g, u64 at, void *p) { if (g->n && (at != g->at + (u64)g->n || g->n == ARRLEN(g->v))) g_go(g); if (!g->n) g->at = at; g->v[g->n++] = p; }
long bunch_end(struct bunch *g) { g_go(g); while (g->out) sleep_hard(&g->q); return g->r; }
// What has been written, wherever, is now really there.
void bd_settle(void) { for (int i = 0; i < g_nbdev; i++) { struct bdev *w = g_bdev[i]; if (w->whole == w && !w->gone && !w->ram && !w->keep && w->safe != w->nwr) bd_barrier(w); } }
// Everything a file has to write goes on the bill of the disk it's on.
struct load *load_of(struct inode *i) { static struct load any; struct bdev *b = i->sb == &g_bsb ? i->priv : i->sb->disk; if (b && b->keep) b = keep_on(b); if (!any.lim) any.lim = g_total_pages / 8; return b && b->whole->ops ? &b->whole->ld : &any; }
long bd_barrier(struct bdev *b) { return b->gone ? -EIO : b->keep ? keep_barrier(b) : b->ram ? 0 : disk_barrier(b); }
long bd_order(struct bdev *b) { return b->keep ? 0 : bd_barrier(b); }      // a log can't get out of order

// ---- the device as one long file
static struct bdev *BI(struct inode *i) { return i->priv; }
static long b_fill(struct inode *i, u64 x, void *p) { struct bdev *b = BI(i); return b->j && j_peek(b->j, x, p) ? 0 : bd_rw(b, x, &p, 1, 0); }
// Blocks that lie next to each other are packed together. A batch that's full goes on its way, and nobody waits for it before b_sync.
#define BATCH ARRLEN(((struct bdev *)0)->wv)
static void b_told(void *arg, void **va, int n, long err) { struct bdev *b = arg; for (int k = 0; k < n; k++) pg_put(va_pg(va[k])); if (err) b->werr = (int)err; if (!(b->wout -= n)) wq_wake(&b->wq, 1); }
static void b_go(struct bdev *b) { void *v[BATCH]; int n = b->wn; if (!n) return; memcpy(v, b->wv, (u64)n * 8); b->wn = 0; b->wout += n; bd_send(b, b->wb, v, n, WRITE, b_told, b); }
static long b_store(struct inode *i, u64 x, void *p) {
    struct bdev *b = BI(i); if (b->whole->ro) return -EROFS;
    while (b->wn && (x != b->wb + (u64)b->wn || b->wn == BATCH)) b_go(b);
    if (!b->wn) b->wb = x;
    pg_get(va_pg(p)); b->wv[b->wn++] = p;
    return 0;
}
static long b_sync(struct inode *i) { struct bdev *b = BI(i); b_go(b); while (b->wout) sleep_hard(&b->wq); long r = b->werr; b->werr = 0; return r; }
static void b_ahead(struct inode *i, u64 x, int n) {
    struct bdev *b = BI(i);
    while (n > 0) {
        void *v[64]; int k = 0;
        while (k < 64 && k < n) { struct page *p = ahead_claim(i, x + (u64)k); if (!p) break; v[k++] = pg_va(p); }
        if (!k) return;
        for (int a = 0, m; a < k; a = m + 1) {      // some of it may only be in the journal yet
            for (m = a; m < k && !(b->j && j_peek(b->j, x + (u64)m, v[m])); m++) ;
            if (m < k) ahead_done(va_pg(v[m]), 0);
            if (m > a) bd_send(b, x + (u64)a, v + a, m - a, READ, ahead_told, 0);
        }
        x += (u64)k; n -= k;
    }
}
static long b_trunc(struct inode *i, u64 n) { (void)i; (void)n; return 0; }
static const struct iops bd_iops = { .fill = b_fill, .store = b_store, .sync = b_sync, .ahead = b_ahead, .trunc = b_trunc };
static long bf_rd(struct file *f, struct uio *u, u64 *pos) { struct file t = *f; t.i = BI2(f)->in; long r = gen_read(&t, u, pos); f->ra = t.ra; return r; }
static long bf_wr(struct file *f, struct uio *u, u64 *pos) {
    struct file t = *f; t.i = BI2(f)->in; t.flags &= ~(u32)O_APPEND; if (*pos >= t.i->size) return u->left ? -ENOSPC : 0;
    if (u->left > t.i->size - *pos) u->left = t.i->size - *pos;
    long r = gen_write(&t, u, pos); if (r > 0 && (f->flags & (O_DIRECT | 04010000))) cache_flush(t.i); return r;
}
static int bd_parts(struct bdev *w);
static long bf_ioctl(struct file *f, u32 c, u64 a) {
    struct bdev *b = BI2(f); int v = 0; u64 q;
    switch (c) {
    case 0x80081272: q = b->nsec * 512; return PUT(a, q);
    case 0x1260: q = b->nsec; return PUT(a, q);
    case 0x1268: v = 512 << b->whole->ss; return PUT(a, v);
    case 0x80081270: case 0x127B: case 0x1278: v = 4096; return PUT(a, v);
    case 0x125E: v = b->whole->ro; return PUT(a, v);
    case 0x1279: case 0x127A: case 0x127C: return PUT(a, v);
    case 0x127E: { u16 z = 0; return PUT(a, z); }
    case 0x1261: v = (int)cache_flush(b->in); return v ? v : bd_barrier(b);
    case 0x125F: if (b->whole != b) return -EINVAL; for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == b && g_bdev[i]->users) return -EBUSY; cache_flush(b->in); return bd_parts(b);
    case 0x1269: return b->whole == b ? (cache_flush(b->in), bd_parts(b), 0) : -EINVAL;
    case 0x301: { struct { u8 h, s; u16 c; u64 st; } g = { 255, 63, (u16)MIN(b->nsec / 16065, 65535ull), b->start }; return PUT(a, g); }
    case 0x1277: case 0x127D: return -EOPNOTSUPP;
    }
    return -ENOTTY;
}
static long bf_mmap(struct file *f, struct vma *v) { inode_put(f->i); f->i = BI2(f)->in; inode_get(f->i); (void)v; return 0; }
static long bf_seek(struct file *f, i64 off, int wh) { i64 n = wh == 0 ? off : wh == 1 ? (i64)f->pos + off : wh == 2 ? (i64)(BI2(f)->nsec * 512) + off : -1; if (n < 0) return -EINVAL; f->pos = (u64)n; return n; }
// Somebody wants a disk for themselves: a mount, or a program that opened it with O_EXCL. That's how mkfs and fsck know when to keep their hands off.
int bd_busy(struct bdev *b) { for (int i = 0; i < g_nbdev; i++) { struct bdev *o = g_bdev[i]; if (o->whole == b->whole && (o == b || o == o->whole || b == b->whole) && (o->users || o->excl)) return 1; } return 0; }
long bd_claim(struct file *f) { struct bdev *b = BI2(f); if (bd_busy(b)) return -EBUSY; b->excl++; f->excl = 1; return 0; }
static void bf_close(struct file *f) { if (f->excl) BI2(f)->excl--; if (f->flags & O_ACC) cache_flush(BI2(f)->in); }
static const struct fops bd_fops = { .read = bf_rd, .write = bf_wr, .ioctl = bf_ioctl, .mmap = bf_mmap, .seek = bf_seek, .close = bf_close };

static struct bdev *bd_new(const char *name, u64 start, u64 nsec, int minor) {
    struct bdev *b = 0;
    for (int i = 0; i < g_nbdev; i++) if (!strcmp(g_bdev[i]->name, name)) b = g_bdev[i];
    if (!b) {
        if (g_nbdev >= NBDEV) return 0;
        b = kzalloc(sizeof *b); g_bdev[g_nbdev++] = b; strlcpy(b->name, name, 20);
        b->in = inode_new(&g_bsb, S_IFBLK | 0660, &bd_iops, 0); b->in->priv = b; b->in->ino = b->rdev = MKDEV(8, minor);
        char p[32]; snprintf(p, 32, "/dev/%s", name); dev_add(p, S_IFBLK | 0660, b->rdev, &bd_fops, b);
    } else if (b->gone) {
        // Same name, different disk. Anything still holding on to the old one must never reach this one.
        void dev_priv(u64, void *); struct bdev *o = b; b = kzalloc(sizeof *b); strlcpy(b->name, name, 20); b->bounce = o->bounce; o->bounce = 0;
        b->in = inode_new(&g_bsb, S_IFBLK | 0660, &bd_iops, 0); b->in->priv = b; b->in->ino = b->rdev = o->rdev; dev_priv(o->rdev, b);
        for (int i = 0; i < g_nbdev; i++) if (g_bdev[i] == o) g_bdev[i] = b;
    } else if (b->users) { if (b->start != start || b->nsec != nsec) kprintf("[disk] %s is in use, so it stays the way it was\n", name); return b; }
    else { cache_flush(b->in); cache_drop(b->in, 0); }
    b->start = start; b->nsec = nsec; b->in->size = nsec * 512;
    return b;
}
static void sysblk(struct bdev *b, struct bdev *w, int part) {
    char d[96], p[128], t[64];
    if (part) snprintf(d, 96, "/sys/devices/virtual/block/%s/%s", w->name, b->name); else snprintf(d, 96, "/sys/devices/virtual/block/%s", b->name);
#define A1(n, ...) do { snprintf(p, 128, "%s/%s", d, n); snprintf(t, 64, __VA_ARGS__); sys_add(p, t); } while (0)
    A1("dev", "%lu:%lu\n", b->rdev >> 8, b->rdev & 255); A1("size", "%lu\n", b->nsec); A1("ro", "%d\n", w->ro);
    A1("uevent", "MAJOR=%lu\nMINOR=%lu\nDEVNAME=%s\nDEVTYPE=%s\n", b->rdev >> 8, b->rdev & 255, b->name, part ? "partition" : "disk");
    if (part) { A1("partition", "%d\n", part); A1("start", "%lu\n", b->start); }
    else { A1("removable", "%d\n", b->name[0] == 'u'); A1("queue/rotational", "%d\n", b->slow); A1("queue/logical_block_size", "%d\n", 512 << b->ss); A1("queue/physical_block_size", "4096\n"); A1("device/model", "%s\n", b->d ? b->d->model : "Live image"); }
    snprintf(p, 128, "/sys/class/block/%s", b->name); snprintf(d + strlen(d), 2, "%s", ""); char l[128]; snprintf(l, 128, "../..%s", d + 4); sys_link(p, l);
    if (!part) { snprintf(p, 128, "/sys/block/%s", b->name); snprintf(l, 128, "..%s", d + 4); sys_link(p, l); }
    snprintf(p, 128, "/sys/dev/block/%lu:%lu", b->rdev >> 8, b->rdev & 255); snprintf(l, 128, "../..%s", d + 4); sys_link(p, l);
}
static void part(struct bdev *w, int n, u64 st, u64 cnt, const char *label, int hid) {
    char nm[24]; u64 l = strlen(w->name); int dig = w->name[l - 1] >= '0' && w->name[l - 1] <= '9';
    snprintf(nm, 24, "%s%s%d", w->name, dig ? "p" : "", n);
    struct bdev *b = bd_new(nm, st, cnt, (int)(w->rdev & 255) + n); if (!b) return;
    b->d = w->d; b->whole = w; b->seen = w->seen; if (label) strlcpy(b->label, label, 40);
    kprintf("[disk]   %s: %lu MB %s\n", nm, cnt >> 11, b->label); sysblk(b, w, n); char p[96]; snprintf(p, 96, "/sys/devices/virtual/block/%s/%s/hidden", w->name, nm); sys_add(p, hid ? "1\n" : "0\n");
}
static void table(struct bdev *w) {
    struct page *p = cache_get(w->in, 0); if (IS_ERR(p)) return;
    u8 *s = pg_va(p); u64 z = 512;
    if (s[510] != 0x55 || s[511] != 0xAA || !memcmp(s + 3, "EXFAT", 5) || !memcmp(s + 54, "FAT", 3) || !memcmp(s + 82, "FAT32", 5)) { pg_put(p); return; }     // the last three: a filesystem with no table around it
    struct page *h = p; u8 *g = s + 512; pg_get(p); if (w->ss && memcmp(g, "EFI PART", 8)) { z = 512ull << w->ss; pg_put(h); h = cache_get(w->in, z >> 12); if (IS_ERR(h)) { pg_put(p); return; } g = (u8 *)pg_va(h) + (z & 4095); }      // the table counts in the disk's own sectors
    if (!memcmp(g, "EFI PART", 8)) {
        u64 tab = *(u64 *)(g + 72); u32 n = *(u32 *)(g + 80), sz = *(u32 *)(g + 84);
        for (u32 i = 0; i < n && i < 15 && sz >= 128 && sz <= 4096; i++) {
            u64 at = tab * z + i * sz; struct page *q = cache_get(w->in, at >> 12); if (IS_ERR(q)) break;
            u8 *e = (u8 *)pg_va(q) + (at & 4095); u64 a = *(u64 *)(e + 32), y = *(u64 *)(e + 40); char nm[37] = { 0 };
            for (int k = 0; k < 36; k++) nm[k] = (char)e[56 + k * 2];
            int used = 0, hid = e[55] >> 6 || !memcmp(e, "\x28\x73\x2A\xC1\x1F\xF8\xD2\x11", 8); for (int k = 0; k < 16; k++) used |= e[k];      // marked hidden or not for mounting, or the one PCs start from
            pg_put(q); if (used && y >= a && y < w->nsec / (z / 512)) part(w, (int)i + 1, a * (z / 512), (y - a + 1) * (z / 512), nm, hid);
        }
    } else for (int i = 0; i < 4; i++) { u8 *e = s + 446 + i * 16; u64 a = *(u32 *)(e + 8), c = *(u32 *)(e + 12); if (e[4] && c && a) part(w, i + 1, a * (z / 512), c * (z / 512), 0, e[4] == 0xEF); }
    pg_put(h); pg_put(p);
}
static int bd_parts(struct bdev *w) {
    w->seen++; table(w);
    for (int i = 0; i < g_nbdev; i++) {                              // whatever isn't in the table any more is gone. Unless somebody's living there
        struct bdev *b = g_bdev[i]; if (b->whole != w || b == w || b->seen == w->seen || b->users || !b->nsec) continue;
        char p[96]; b->nsec = 0; b->in->size = 0; cache_drop(b->in, 0); snprintf(p, 96, "/sys/devices/virtual/block/%s/%s/size", w->name, b->name); sys_add(p, "0\n");
    }
    return 0;
}
void bd_lost(struct bdev *b) {               // this one, and never again. Nobody's on the way to it any more
    char p[96]; struct bdev *w = b->whole; b->gone = 1; b->nsec = 0; b->in->size = 0; for (int k = 0; k < b->wn; k++) pg_put(va_pg(b->wv[k])); b->wn = 0; cache_drop(b->in, 0);
    snprintf(p, 96, b == w ? "/sys/devices/virtual/block/%s/size" : "/sys/devices/virtual/block/%s/%s/size", w->name, b->name); sys_add(p, "0\n");
}
void bd_gone(const char *name) {
    struct bdev *w = 0; for (int i = 0; i < g_nbdev; i++) if (!strcmp(g_bdev[i]->name, name)) w = g_bdev[i];
    if (!w) return;
    for (int i = 0; i < g_nbdev; i++) if (g_bdev[i] == w || g_bdev[i]->whole == w) g_bdev[i]->gone = 1;
    wq_wake(&w->room, 1); wq_wake(&w->work, 1); if (w->ops) disk_rest(w); slock(&w->lk); sunlock(&w->lk);          // whoever was reading gets to find out first
    for (int i = 0; i < g_nbdev; i++) if (g_bdev[i] == w || g_bdev[i]->whole == w) bd_lost(g_bdev[i]);
}
int bd_ours(struct bdev *w) { for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->ram && g_bdev[i]->ram->src && !g_bdev[i]->ram->base && g_bdev[i]->ram->src->whole == w) return 1; return 0; }          // the packed system lives on it
static int ndisk; struct waitq g_diskq;
void bd_scan(void) {          // picks up anything the drivers registered since last time
    extern unsigned g_blkfresh;
    for (int n = 0; n < blk_count(); n++) {
        if (!(g_blkfresh >> n & 1)) continue;
        g_blkfresh &= ~(1u << n); blkdev_t *d = blk_get(n);
        int ss = 0; while (512u << ss < d->sector_size) ss++; if (ss > 3 || d->sector_size != 512u << ss || d->sectors << ss < 16) { kprintf("[disk] %s has sectors of %u bytes. Can't do that\n", d->name, d->sector_size); continue; }
        struct bdev *b = bd_new(d->name, 0, d->sectors << ss, ndisk++ * 16); if (!b) return;
        b->d = d; b->whole = b; b->ss = ss; b->ro = !d->write; b->slow = !d->is_ssd; b->drv = d->drv; b->shy = d->name[0] == 'a' || d->name[0] == 'u'; if (!b->ld.lim) b->ld.lim = g_total_pages / (d->name[0] == 'u' ? 32 : 8);
        b->ops = d->name[0] == 'n' ? &nvme_ops : !strncmp(d->name, "sd", 2) ? &sata_ops : d->name[0] == 'u' ? &usb_ops : &old_ops;
        if (b->ops == &old_ops && !b->bounce) b->bounce = pg_va(alloc_pages(5, A_LOW));
        if (!b->open) { b->open = 1; disk_open(b); }
        kprintf("[disk] %s: %s, %lu MB\n", d->name, d->model, b->nsec >> 11);
        sysblk(b, b, 0); bd_parts(b); wq_wake(&g_diskq, 1);
    }
}
// Look for the packed system on every disk and partition. toram: read the whole thing in, so the stick can come out.
// iso: it's inside an ISO that lies on the stick as a plain file, the one made at that time.
struct inode *live_find(int toram, const char *iso) {
    for (int i = 0; i < g_nbdev; i++) {
        struct bdev *b = g_bdev[i], *on = b; if (b->ram || b->nsec < 128) continue;
        if (iso) {
            struct bdev *f = kzalloc(sizeof *f); u64 z = 0; u32 c = 0; f->npc = fat_iso(b, iso, &f->pc, &z, &c); if (!f->npc) { kfree(f); continue; }
            snprintf(f->name, 20, "%s", b->name); f->d = b->d; f->whole = b->whole; f->start = b->start; f->nsec = (z + 511) / 512; f->shy = b->shy; b->pin = c; b = f;
        }
        void *v0 = pg_va(alloc_pages(0, 0)); struct ramhdr h = { 0 }; if (!bd_rw(b, 0, &v0, 1, 0)) h = *(struct ramhdr *)v0; free_pages(va_pg(v0), 0); if (memcmp(h.magic, "THUNLIVE", 8) || h.chunk != 65536 || h.nchunk > 1 << 20) continue;
        struct ramimg *r = kzalloc(sizeof *r); u64 idx = 64 + (h.nchunk + 1) * 8; int o = 0; while ((PG_SZ << o) < idx + 4096) o++;
        u8 *t = pg_va(alloc_pages(o, 0)); for (u64 k = 0; k * 4096 < idx; k++) { void *v = t + k * 4096; if (bd_rw(b, k, &v, 1, 0)) return 0; }
        r->h = (void *)t; r->off = (void *)(t + 64); r->src = b; u64 end = r->off[h.nchunk]; for (int k = 0; k < 3; k++) r->raw[k] = pg_va(alloc_pages(6, 0)); for (u32 k = 0; k < ARRLEN(r->c); k++) { r->c[k].b = pg_va(alloc_pages(4, 0)); r->c[k].idx = ~0ull; }
        if (toram && g_free_pages * PG_SZ < end + (600ull << 20)) kprintf("[live] not enough memory to load everything, staying on the stick\n");
        else if (toram) {
            u8 **m = kzalloc((end / BIG + 2) * 8);
            for (u64 k = 0; k * 4096 < end; k += 32) {
                u64 g = k * 4096 / BIG; if (!m[g] && !(m[g] = pg_va(alloc_pages(10, 0)))) return 0;
                void *v[32]; int n = 0; while (n < 32 && (k + (u64)n) * 4096 < end) { v[n] = m[g] + (k + (u64)n) * 4096 % BIG; n++; }
                if (bd_rw(b, k, v, n, 0)) return 0;
            }
            r->base = m; kprintf("[live] loaded %lu MB, the stick can come out\n", end >> 20);
        }
        u64 n1 = (h.size >> 21) + 2; for (o = 0; (PG_SZ << o) < n1 * 8;) o++;
        r->ov = pg_va(alloc_pages(o, A_ZERO));
        struct bdev *l = 0; for (int c = 1; c >= 0; c--) { l = bd_new(c ? "base0" : "live0", 0, h.size / 512, ndisk++ * 16); l->ram = r; l->whole = l; l->clean = c; strcpy(l->label, c ? "pristine" : "live"); sysblk(l, l, 0); }
        if (!r->base) { on->users++; usbdisk_mark(b->whole, b->start + (b->npc ? b->pc[0].st : 0)); } else on->pin = 0;
        sys_add("/sys/devices/virtual/block/live0/backing", b->name);
        kprintf("[live] running from %s%s: %lu MB packed into %lu MB\n", iso ? "an ISO on " : "", b->name, h.size >> 20, end >> 20); if (b->npc > 1) kprintf("[live] that file is in %d pieces\n", b->npc);
        return l->in;
    }
    return 0;
}
// The USB edition: the packed system plus everything that changed since, from the rest of the same stick.
static struct bdev *named(const char *n) { for (int i = 0; i < g_nbdev; i++) if (!strcmp(g_bdev[i]->name, n) && g_bdev[i]->nsec) return g_bdev[i]; return 0; }
struct bdev *bd_disk(const char *name, u64 nsec, const char *label) { struct bdev *b = bd_new(name, 0, nsec, ndisk++ * 16); if (!b) return 0; b->whole = b; strlcpy(b->label, label, 40); sysblk(b, b, 0); return b; }
const char *live_on(void) { struct bdev *b = named("base0"); return b && b->ram->src ? b->ram->src->whole->name : 0; }
struct inode *keep_find(int *news) {
    struct bdev *base = named("base0"); if (!base || !live_on()) return 0;
    for (int i = 0; i < g_nbdev; i++) { struct bdev *b = g_bdev[i]; if (b->ram || b->keep || b == b->whole || b->whole != base->ram->src->whole || b->nsec < 1 << 21) continue; struct bdev *k = keep_open(b, base, news); if (!IS_ERR(k)) return keep_ready() ? k->in : 0; if (k != ERR_PTR(-ENOENT)) *news = -1; }      // not all set up yet? Then init has something to do first
    return 0;
}
void blockdev_init(void) { bd_scan(); }
struct inode *blockdev_inode(u64 rdev) { for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->rdev == rdev && g_bdev[i]->nsec) return g_bdev[i]->in; return 0; }
