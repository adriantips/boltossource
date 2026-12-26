// USB sticks, external disks, card readers and DVD drives. They take one order at a time: what we want, the bytes, how it went.
// One that loses the thread gets its plug reset. One that's pulled out while we need it may come back, and then we carry on where we were.
#include "disk.h"
#include "usb.h"
#include "report.h"
int usb_wait(struct usb_pipe *p, uint8_t **d, u32 ms, const volatile int *off), usb_why(const struct usb_pipe *p), usb_again(struct usbdev *d), mnt_of(u64 rdev, char *path, int cap), bd_ours(struct bdev *w);
void bd_gone(const char *name), bd_lost(struct bdev *b), blk_gone(const char *name), drm_note(const char *a, const char *b), usb_turn(void), usb_done(void);
#define SEATS 8                                                     // usb0 to usb7, that's as far as everybody else counts
enum { FINE, NO, LOST }; enum { SEEN, BEFORE, AFTER };
enum { NOTHING, EMPTY, IN, OUT };                                   // what's in a slot. OUT: it was let go, so leave it alone until it's really gone
struct slot { u8 is, type, rem; char name[32]; };
struct link {                                                       // one plug. A card reader has several slots behind it
    struct usbdev *dev; struct usb_pipe *in, *out; volatile int off; int face, most, nslot, refs, pad, redo, cold; u32 tag, got; u16 vendor, product; u64 who; struct slock lk; struct waitq q; struct slot s[8];
};
struct stick {                                                      // one disk, whatever it's plugged into at the moment
    struct link *l; struct bdev *w; int used, no, lun, ss, cache, dead, new, nmark; u64 n, who, left, wait; u16 vendor, product; u32 nlost, nbad, nback; struct waitq q; char name[8];
    struct { u64 at, sum, next, had[4]; struct bdev *b; } mark[16];       // what some places looked like last time, to tell whether it was somewhere else in between. had: and before that, if it forgot the last thing we told it. b: whose they are, 0 if everything hangs on it
};
static struct link *links[16]; static struct stick st[SEATS]; static struct waitq careq; static u32 scared[8]; static int nscared, odd;      // odd: the one we need came back, but it isn't what it was

static void le32(u8 *p, u32 v) { memcpy(p, &v, 4); } static u32 get32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static void be32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u32 rbe32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 mix(const void *p, u64 n) { const u8 *b = p; u64 h = 0xCBF29CE484222325ull; for (u64 i = 0; i + 8 <= n; i += 8) { u64 v; memcpy(&v, b + i, 8); h = (h ^ v) * 0x100000001B3ull; h ^= h >> 32; } return h | 1; }
static void unref(struct link *l) { if (!--l->refs) kfree(l); }

// ---- one order, start to finish. Whoever calls this has the plug to themselves and doesn't hold the big lock
static void spread(void **va, u32 at, u8 *b, u32 n, int in) { for (u32 k = 0; k < n;) { u32 o = (at + k) & 4095, m = MIN(4096 - o, n - k); u8 *p = (u8 *)va[(at + k) >> 12] + o; if (in) memcpy(p, b + k, m); else memcpy(b + k, p, m); k += m; } }
static int talk(struct link *l, int lun, const u8 *c, int cl, int in, void **va, u32 len, u32 ms) {
    u8 end[13] = { 0 }, *d, *b = usb_txbuf(l->out); u32 tag = ++l->tag, at = 0; int r, have = 0; l->got = 0;
    if (l->off || !b || usb_inflight(l->in) || usb_inflight(l->out)) return LOST;
    memset(b, 0, 31); memcpy(b, "USBC", 4); le32(b + 4, tag); le32(b + 8, len); b[12] = in ? 0x80 : 0; b[13] = (u8)lun; b[14] = (u8)(l->pad && cl < 12 ? 12 : cl); memcpy(b + 15, c, (u64)cl);
    if (usb_submit(l->out, 0, 31) || usb_wait(l->out, &d, 10000, &l->off) != 31) return LOST;
    if (len && in) {                                                // all of it at once, but not the answer yet. Nobody else asks for that early, and QEMU's stick loses it
        int cut = 0; for (u32 k = 0; k < len && !usb_submit(l->in, 0, MIN(len - k, 65536u));) k += 65536;
        for (u32 k = 0; usb_inflight(l->in); k += 65536) {
            r = usb_wait(l->in, &d, ms, &l->off);
            if (r < 0) { if (r == USB_EAGAIN || usb_why(l->in) != 6) return LOST; usb_pipe_reset(l->in); break; }      // "that's all I have"
            if (cut) { if (r != 13) return LOST; memcpy(end, d, 13); have = 1; if (usb_inflight(l->in)) usb_pipe_reset(l->in); break; }      // it had less than we wanted, so the answer took one of the seats
            spread(va, at, d, (u32)r, 1); at += (u32)r; cut = (u32)r < MIN(len - k, 65536u);
        }
    }
    if (len && !in) {
        for (u32 k = 0; k < len; k += 65536) { u32 n = MIN(len - k, 65536u); if (!(b = usb_txbuf(l->out))) return LOST; spread(va, k, b, n, 0); if (usb_submit(l->out, 0, n)) break; }
        while (usb_inflight(l->out)) { r = usb_wait(l->out, &d, ms, &l->off); if (r < 0) { if (r == USB_EAGAIN || usb_why(l->out) != 6) return LOST; usb_pipe_reset(l->out); break; } at += (u32)r; }
    }
    for (int go = 0; go < 3 && !have; go++) {
        if (usb_submit(l->in, 0, usb_mps(l->in))) return LOST;
        r = usb_wait(l->in, &d, ms, &l->off); if (r == USB_EIO && usb_why(l->in) == 6) { usb_pipe_reset(l->in); continue; }
        if (r && r != 13) return LOST; if (r) { memcpy(end, d, 13); have = 1; }                                        // some send an empty letter first
    }
    if (!have || memcmp(end, "USBS", 4) || get32(end + 4) != tag || end[12] > 1) return LOST;
    l->got = at; return end[12] ? NO : FINE;
}
// The same, and when it says no, why: kind << 16 | what exactly. -1: lost
static int order(struct link *l, int lun, const u8 *c, int cl, int in, void **va, u32 len, u32 ms) {
    int r = talk(l, lun, c, cl, in, va, len, ms); if (r == FINE) return 0; if (r == LOST) return -1;
    u8 s[18] = { 0 }, q[6] = { 3, 0, 0, 0, 18, 0 }; void *v[1] = { s }; if (talk(l, lun, q, 6, 1, v, 18, 10000) == LOST) return -1;
    int k = s[0] & 0x7F; k = k == 0x72 || k == 0x73 ? (s[1] & 15) << 16 | s[2] << 8 | s[3] : (s[2] & 15) << 16 | s[12] << 8 | s[13]; return k ? k : 1 << 24;
}
static void lost(struct link *l) { if (l->off) return; l->off = 1; l->redo = 1; wq_wake(&careq, 1); }      // nothing it says makes sense any more. Somebody else pulls the plug, so to speak
static int ask(struct link *l, int lun, const u8 *c, int cl, int in, void *buf, u32 len, u32 ms) {
    u32 all = c[0] == 0x12 || c[0] == 0x1A ? 1 : c[0] == 0x9E ? 12 : len;       // only these two may be shorter than we'd like
    slock(&l->lk); int r = -1; if (!l->off) { IO_OPEN(); r = order(l, lun, c, cl, in, &buf, len, ms); IO_CLOSE(); if (r < 0) lost(l); else if (!r && in && l->got < all) r = 1 << 24; } sunlock(&l->lk); return r;
}

// ---- reading and writing
static struct link *hold(struct stick *s) {                         // waits for it to come back, if it's worth waiting for
    for (;;) {
        if (s->dead) return 0; if (!s->l) { sleep_hard(&s->q); continue; }
        struct link *l = s->l; l->refs++; slock(&l->lk); int ok = s->l == l && !l->off; if (ok) return l;
        sunlock(&l->lk); unref(l); if (s->l == l) sleep_till(&s->q, now_ns() + 20000000);
    }
}
static void let(struct link *l) { sunlock(&l->lk); unref(l); }
// Keeps the marks up to date. While a write is out there nobody knows what's on the stick, and if the page changed in the meantime, we don't know what it got either.
static void note(struct stick *s, u64 lba, u32 secs, void **va, int how) {
    for (int i = 0; i < s->nmark; i++) {
        u64 at = s->mark[i].at; if (at + 8 <= lba || at >= lba + secs) continue; int whole = at >= lba && !((at - lba) & 7) && at + 8 <= lba + secs; u64 v = whole ? mix(va[(at - lba) >> 3], 4096) : 0;
        if (how == BEFORE) { u64 *h = s->mark[i].had; if (s->mark[i].sum) { h[3] = h[2]; h[2] = h[1]; h[1] = h[0]; h[0] = s->mark[i].sum; } s->mark[i].next = v; s->mark[i].sum = 0; } else if (how == AFTER) s->mark[i].sum = v == s->mark[i].next ? v : 0; else if (whole) s->mark[i].sum = v;
    }
}
static int rw_order(u8 *c, int ss, u64 lba, u32 secs, int wr) {
    memset(c, 0, 16); lba >>= ss; secs >>= ss;
    if (lba >> 32) { c[0] = wr ? 0x8A : 0x88; be32(c + 2, (u32)(lba >> 32)); be32(c + 6, (u32)lba); be32(c + 10, secs); return 16; }
    c[0] = wr ? 0x2A : 0x28; be32(c + 2, (u32)lba); c[7] = (u8)(secs >> 8); c[8] = (u8)secs; return 10;
}
// Still getting going. The first time, some have to be told to. 0: ask again
static int warm(struct stick *s, int r, u64 *t0) {
    u8 q[6] = { 0x1B, 0, 0, 0, 1, 0 }; struct link *l = s->l; if (!*t0) { *t0 = now_ns(); if ((r & 0xFFFF) == 0x0402 && l) { l->refs++; ask(l, s->lun, q, 6, 0, 0, 0, 30000); unref(l); } }
    if (now_ns() - *t0 > 30000000000ull) return -1; sleep_for(200000000); return 0;
}
static void blink(struct stick *s) { if (s->w) s->w->blinks++; if (s->cache && s->w) disk_torn(s->w); }
static void woke(struct stick *s, int r) { if (r >> 16 == 6 && (r >> 8 & 255) == 0x29) blink(s); }      // it started over all by itself, and forgot what it hadn't saved
static int us_rw(struct bdev *w, u64 lba, u32 secs, void **va, int n, int wr) {
    struct stick *s = w->drv; int bad = 0, gone = 0; u64 t0 = 0; (void)n;
    while (secs) {
        struct link *l = hold(s); if (!l) return -1; u32 k = MIN(secs, (u32)l->most * 8), len = k * 512; u8 c[16]; int cl = rw_order(c, s->ss, lba, k, wr), lun = s->lun;
        if (wr && s->nmark) note(s, lba, k, va, BEFORE); IO_OPEN(); int r = order(l, lun, c, cl, !wr, va, len, 30000); IO_CLOSE(); u32 got = l->got; if (r < 0) lost(l); let(l);
        if (r < 0) { s->nlost++; if (++gone > 4) return -1; continue; }
        int key = r >> 16, what = r >> 8 & 255;
        if ((!r || key == 1) && (r || got == len)) { if (s->nmark) note(s, lba, k, va, wr ? AFTER : SEEN); lba += k; secs -= k; va += k >> 3; bad = gone = 0; continue; }
        s->nbad++; if (key == 7) { if (!w->ro) kprintf("[usb] %s is write-protected\n", s->name); w->ro = 1; return -1; }
        if ((key == 2 && what == 0x3A) || (key == 6 && what == 0x28)) { s->left = 1; wq_wake(&careq, 1); return -1; }      // the card is out, or it's another one
        if (key == 2) { if (warm(s, r, &t0)) return -1; continue; }
        woke(s, r); if (key == 5 || ++bad > 3) return -1; if (key != 6) sleep_for(20000000);
    }
    return 0;
}
static int us_flush(struct bdev *w) {
    struct stick *s = w->drv; u8 c[10] = { 0x35 }; u64 t0 = 0;
    for (int go = 0; go < 4; go++) {
        struct link *l = hold(s); if (!l) return -1; int lun = s->lun; IO_OPEN(); int r = order(l, lun, c, 10, 0, 0, 0, 60000); IO_CLOSE(); if (r < 0) lost(l); let(l);
        int key = r >> 16; if (!r || key == 1) return 0; if (r < 0) continue;
        if (key == 2) { if (warm(s, r, &t0)) return -1; go--; } else if (key == 0xB) sleep_for(20000000); else if (key != 6) return -1; else woke(s, r);        // B: it didn't quite catch that
    }
    return -1;
}
static void us_meet(struct bdev *w) { struct stick *s = w->drv; s->w = w; w->most = s->l ? s->l->most : 30; }
const struct dops usb_ops = { .max = 224, .meet = us_meet, .rw = us_rw, .flush = us_flush };

// ---- coming and going
static int ours(struct stick *s) { char at[8]; struct bdev *w = s->w; if (!w) return 0; if (bd_ours(w)) return 1; for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == w && mnt_of(g_bdev[i]->rdev, at, 8) && !strcmp(at, "/")) return 1; return 0; }
static int needed(struct stick *s) { struct bdev *w = s->w; if (!w) return 0; if (w->nfly || ours(s)) return 1; for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == w && (g_bdev[i]->users || g_bdev[i]->excl)) return 1; return 0; }
static void bury(struct stick *s) { s->dead = 1; wq_wake(&s->q, 1); if (s->new) return; bd_gone(s->name); blk_gone(s->name); s->used = 0; s->w = 0; }
// Pulled out, or about to get its plug reset. The controller's own thread calls this, and after it nobody touches the device again.
int usbdisk_gone(struct usbdev *d, int pulled) {
    for (int i = 0; i < SEATS && pulled; i++) if (st[i].used && !st[i].dead && !st[i].l) blink(&st[i]);        // it may have been one that was just starting over. Asking twice is better than not at all
    struct link *l = 0; for (int i = 0; i < 16; i++) if (links[i] && links[i]->dev == d) { l = links[i]; links[i] = 0; } if (!l) return 0;
    l->off = 1; slock(&l->lk); u64 n = now_ns();                    // whoever is talking to it right now finds out within 20 ms
    for (int i = 0; i < SEATS; i++) if (st[i].used && st[i].l == l) {
        struct stick *s = &st[i]; s->l = 0; s->left = n; s->wait = ours(s) ? 0 : pulled ? 2500000000ull : 40000000000ull; if (pulled) blink(s);
        if (!needed(s)) { sunlock(&l->lk); bury(s); slock(&l->lk); } else if (pulled && !s->wait) kprintf("[usb] ThunderOS runs from %s. Waiting for it to come back\n", s->name);
    }
    sunlock(&l->lk); wq_wake(&l->q, 1); wq_wake(&careq, 1); unref(l); return 1;
}
static int away(u64 n, u64 *next) {                                 // the one we run from is out. After a moment that's worth a word
    int r = 0; for (int i = 0; i < SEATS; i++) { struct stick *s = &st[i]; if (!s->used || s->l || s->dead || !s->left || s->wait) continue; if (n - s->left > 1500000000) r = 1; else *next = MIN(*next, s->left + 1501000000); } return r ? 1 + odd : 0;
}
// Looks after the ones that are away, and the ones that stopped making sense.
static void carer(void *a) {
    (void)a; int told = 0;
    for (;;) {
        u64 n = now_ns(), next = FOREVER; int w = away(n, &next);
        if (w != told) { told = w; if (w == 2) drm_note("Something on this stick was changed", "Please hold the power button, then start again."); else drm_note(w ? "Please plug the ThunderOS stick back in" : 0, "Everything stays as it is until then."); }
        for (int i = 0; i < 16; i++) { struct link *l = links[i]; if (!l || l->redo != 1) continue; int r = usb_again(l->dev); if (r > 0) { l->redo = 2; continue; }
            next = MIN(next, n + (r < 0 ? 50000000 : 5000000000ull)); if (!r) for (int k = 0; k < SEATS; k++) if (st[k].used && st[k].l == l && !st[k].new && !ours(&st[k])) { kprintf("[usb] giving up on %s\n", st[k].name); st[k].left = 1; st[k].wait = 1; } }
        for (int i = 0; i < SEATS; i++) { struct stick *s = &st[i]; if (!s->used || !s->left) continue; if (s->left == 1 || (s->wait && n > s->left + s->wait)) { s->left = 0; struct link *l = s->l; if (l) { l->s[s->lun].is = EMPTY; s->l = 0; } bury(s); if (l) wq_wake(&l->q, 1); } else if (s->wait) next = MIN(next, s->left + s->wait + 1000000); }
        sleep_till(&careq, next);
    }
}

// ---- getting to know them
static int nope(struct blkdev *b, u64 l, u32 n, void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int nopew(struct blkdev *b, u64 l, u32 n, const void *p) { (void)b; (void)l; (void)n; (void)p; return -1; } static int yes(struct blkdev *b) { (void)b; return 0; }
static void words(char *o, const u8 *w, int n) { int k = 0; for (int i = 0; i < n; i++) { char c = w[i] < 33 || w[i] > 126 ? ' ' : (char)w[i]; if (c == ' ' && (!k || o[k - 1] == ' ')) continue; o[k++] = c; } while (k && o[k - 1] == ' ') k--; o[k] = 0; }
static int same(struct link *l, int i, struct stick *s) {           // is that the one that left, and nobody changed anything on it?
    void *v = pg_va(alloc_pages(0, 0)); int ok = 1, no = 0; struct bdev *other[16];
    for (int k = 0; k < s->nmark && ok; k++) {
        if (!s->mark[k].sum) continue; u8 c[16]; int cl = rw_order(c, s->ss, s->mark[k].at, 8, 0), r = 1; for (int go = 0; go < 3 && r; go++) r = ask(l, i, c, cl, 1, v, 4096, 30000);
        u64 is = r ? 0 : mix(v, 4096), *h = s->mark[k].had; if (r) ok = 0; else if (is == s->mark[k].sum || is == h[0] || is == h[1] || is == h[2] || is == h[3]) continue; else if (s->mark[k].b) other[no++] = s->mark[k].b; else ok = 0;
    }
    free_pages(va_pg(v), 0); if (l->off) return 0; if (ok) for (int k = 0; k < no; k++) { kprintf("[usb] somebody changed %s while it was away\n", other[k]->name); bd_lost(other[k]); } return ok;
}
static void mark(struct stick *s, u64 at, struct bdev *b, void *v) {
    int k = 0; while (k < s->nmark && s->mark[k].at != at) k++; if (k == 16 || at & ((1u << s->ss) - 1)) return; if (k == s->nmark) { memset(&s->mark[k], 0, sizeof s->mark[k]); s->nmark++; } s->mark[k].at = at; s->mark[k].b = b;
    disk_rw(s->w, at / 8, &v, 1, 0);
}
// The first page of everything on it. note() keeps them up to date from here on.
static void marks(struct stick *s) {
    s->nmark = 0; struct bdev *w = s->w; if (!w) return; void *v = pg_va(alloc_pages(0, 0));
    for (int i = 0; i < g_nbdev; i++) { struct bdev *b = g_bdev[i]; if (b->whole == w && !b->gone && b->nsec >= 8) mark(s, b->start, b == w ? 0 : b, v); }
    free_pages(va_pg(v), 0);
}
// ThunderOS runs from here, so this has to be the same when it comes back
void usbdisk_mark(struct bdev *w, u64 at) { struct stick *s = w->drv; if (w->ops != &usb_ops || !s || s->w != w) return; void *v = pg_va(alloc_pages(0, 0)); mark(s, at, 0, v); free_pages(va_pg(v), 0); }
static void appear(struct link *l, int i, u64 n, int ss, int ro, int cache) {
    struct slot *t = &l->s[i]; t->is = IN;
    for (int k = 0; k < SEATS; k++) { struct stick *s = &st[k]; if (!s->used || s->l || s->dead || s->vendor != l->vendor || s->product != l->product || s->who != l->who || s->lun != i || s->n != n || s->ss != ss) continue;
        if (!same(l, i, s)) { if (!l->off) { kprintf("[usb] %s is back, but something on it changed\n", s->name); if (s->wait) s->left = 1; else odd = 1; wq_wake(&careq, 1); } continue; }
        if (l->off || s->dead) return; if (l->cold) blink(s); s->l = l; s->left = 0; odd = 0; s->nback++; kprintf("[usb] %s is back\n", s->name); wq_wake(&s->q, 1); wq_wake(&careq, 1); return; }
    struct stick *s = 0; for (int k = 0; k < SEATS && !s; k++) if (!st[k].used) s = &st[k]; if (!s) { kprintf("[usb] no seat left for %s\n", t->name); return; }
    int no = (int)(s - st); memset(s, 0, sizeof *s); s->used = s->new = 1; s->l = l; s->no = no; s->lun = i; s->ss = ss; s->n = n; s->who = l->who; s->vendor = l->vendor; s->product = l->product; s->cache = cache; snprintf(s->name, 8, "usb%d", no);
    blkdev_t d = { .sectors = n, .sector_size = 512u << ss, .is_ssd = t->type != 5, .drv = s, .read = nope, .write = ro ? 0 : nopew, .flush = cache ? yes : 0 }; strlcpy(d.name, s->name, 16); strlcpy(d.model, t->name[0] ? t->name : "USB disk", 48);
    if (blk_register(&d) < 0) { s->used = 0; return; }
    bd_scan(); marks(s); s->new = 0; if (s->dead || (!s->l && !needed(s))) bury(s);
}
static int shy_of(struct link *l) { for (int i = 0; i < 8; i++) if (scared[i] == ((u32)l->vendor << 16 | l->product)) return 1; return 0; }      // that question knocked it over last time
// Is there something in it? If so, how big is it, and may we write to it?
static int medium(struct link *l, int i, u64 patience) {
    u8 c[16], b[192]; u64 t0 = now_ns(), last; int r, odd = 0, ro = 0, cache; u32 z;
    for (;;) {
        memset(c, 0, 16); r = ask(l, i, c, 6, 0, 0, 0, 10000); if (r <= 0) break; int key = r >> 16; if (r == 0x62901) l->cold = 1; if (key == 2 && (r >> 8 & 255) == 0x3A) return 0;
        if (key == 2 && (r & 0xFFFF) == 0x0402) { c[0] = 0x1B; c[4] = 1; if (ask(l, i, c, 6, 0, 0, 0, 30000) < 0) return -1; }      // somebody has to tell it to start
        if (key != 6 && key != 2 && ++odd > 5) break; if (now_ns() - t0 > patience) return 0; sleep_for(key == 6 ? 1000000 : 100000000);
    }
    if (r < 0) return -1;
    memset(c, 0, 16); c[0] = 0x25; for (int go = 0; go < 5; go++) { if ((r = ask(l, i, c, 10, 1, b, 8, 10000)) <= 0) break; sleep_for(50000000); } if (r) return r < 0 ? -1 : 0;
    last = rbe32(b); z = rbe32(b + 4); if (last == 0xFFFFFFFF) { memset(c, 0, 16); c[0] = 0x9E; c[1] = 0x10; c[13] = 32; if ((r = ask(l, i, c, 16, 1, b, 32, 10000))) return r < 0 ? -1 : 0; last = (u64)rbe32(b) << 32 | rbe32(b + 4); z = rbe32(b + 8); }
    if (!z) z = l->s[i].type == 5 ? 2048 : 512; int ss = 0; while (512u << ss < z) ss++; if (512u << ss != z || ss > 3 || !last) { kprintf("[usb] %s has sectors of %u bytes. Can't do that\n", l->s[i].name, z); l->s[i].is = OUT; return 0; }
    cache = !l->s[i].rem && l->s[i].type != 5;                      // a real disk keeps things to itself for a while unless it says otherwise. Sticks don't
    if (l->s[i].type == 5) ro = 1;
    else if (!shy_of(l)) { memset(c, 0, 16); memset(b, 0, 192); c[0] = 0x1A; c[2] = 0x3F; c[4] = 192; r = ask(l, i, c, 6, 1, b, 192, 10000); if (r < 0) { if (l->redo) scared[nscared++ & 7] = (u32)l->vendor << 16 | l->product; return -1; } if (!r && b[0] > 2) { ro = b[2] >> 7; int end = MIN(b[0] + 1, 192); for (int at = 4 + b[3]; at + 3 <= end; at += b[at + 1] + 2) if ((b[at] & 63) == 8 && b[at + 1] >= 1) cache = b[at + 2] >> 2 & 1; } }
    appear(l, i, last + 1, ss, ro, cache); return 1;
}
static void greet(void *a) {
    struct link *l = a; u8 m = 0, d[18] = { 0 }; char sn[80] = { 0 }; usb_turn(); usb_done();      // whoever found it may still be talking to it
    if (l->vendor == 0x0BDA && l->product == 0x1A2B) {      // a Wi-Fi stick dressed up as a CD with Windows drivers on it. Eject that, and it comes back as itself
        u8 c[6] = { 0x1E }, e[6] = { 0x1B, 0, 0, 0, 2, 0 }; kprintf("[usb] a Wi-Fi stick pretending to be a CD, asking it to stop\n"); ask(l, 0, c, 6, 0, 0, 0, 10000); ask(l, 0, e, 6, 0, 0, 0, 10000); while (!l->off) sleep_till(&l->q, FOREVER); unref(l); return;
    }
    slock(&l->lk); if (!l->off) {
        if (usb_control(l->dev, 0xA1, 0xFE, 0, (u16)l->face, &m, 1) == 1 && m < 8) l->nslot = m + 1;
        if (usb_control(l->dev, 0x80, 6, 0x100, 0, d, 18) == 18 && d[16] && usb_string(l->dev, d[16], sn, 80) > 0) l->who = mix(sn, 80);
    } sunlock(&l->lk);
    for (int i = 0; i < l->nslot && !l->off; i++) {
        struct slot *s = &l->s[i]; u8 b[36] = { 0 }, c[6] = { 0x12, 0, 0, 0, 36, 0 }; int r = 1; for (int go = 0; go < 4 && r > 0; go++) r = ask(l, i, c, 6, 1, b, 36, 10000);
        s->type = b[0] & 31; if (r || b[0] >> 5 || (s->type && s->type != 5 && s->type != 7 && s->type != 14)) continue; s->is = EMPTY; s->rem = b[1] >> 7; words(s->name, b + 8, 24);
    }
    for (int n = 0; !l->off; n++) {
        int look = 0, busy; for (int i = 0; i < l->nslot && !l->off; i++) {
            struct slot *s = &l->s[i]; if (s->is == NOTHING) continue; u8 c[6] = { 0 };
            if (s->is == EMPTY) { if (medium(l, i, n ? 3000000000ull : 30000000000ull) != 1 && s->is == EMPTY) look = 1; continue; }
            if (l->nslot == 1 && s->type != 5) continue;            // a stick is always in there. A card may be taken out without a word
            look = 1; struct stick *k = 0; for (int q = 0; q < SEATS; q++) if (st[q].used && st[q].l == l && st[q].lun == i) k = &st[q]; busy = k && k->w && (k->w->nfly || k->w->busy); if (busy) continue;
            int r = ask(l, i, c, 6, 0, 0, 0, 10000); if (r <= 0 || ((r >> 8 & 255) != 0x3A && (r >> 8) != 0x628)) continue;
            if (s->is == OUT) s->is = EMPTY; else if (k) { k->left = 1; wq_wake(&careq, 1); }
        }
        if (!l->off) sleep_till(&l->q, look ? now_ns() + (n < 8 ? 700000000 : 2000000000) : FOREVER);
    }
    unref(l);
}
static int probe(const struct usb_iface *f, const struct usb_id *id) {
    int k = 0; while (k < 16 && links[k]) k++; if (k == 16) return -1; static int up; if (!up) { up = 1; task_new_kernel(carer, 0, "sticks"); }
    struct usb_ep e[4], w[2]; int n = usb_find_eps(f, f->num, 0, e, 4); struct usb_ep *bi = usb_pick_ep(e, n, 2, 1), *bo = usb_pick_ep(e, n, 2, 0); if (!bi || !bo) return -1;
    int fast = bi->mps >= 1024, ok = 0, d; static const u8 deep[] = { 15, 7, 3, 2 };       // the more fits, the better, but memory may be in small pieces by now
    for (int i = fast ? 0 : 2; i < 4 && !ok; i++) { w[0] = *bi; w[1] = *bo; w[0].depth = w[1].depth = (u8)(d = deep[i]); w[0].bufsz = w[1].bufsz = 65536; ok = !usb_open(f->dev, w, 2); } if (!ok) return -1;
    struct link *l = kzalloc(sizeof *l); l->dev = f->dev; l->in = w[0].pipe; l->out = w[1].pipe; l->face = f->num; l->vendor = f->vendor; l->product = f->product; l->pad = f->sub != 6; l->nslot = 1; l->refs = 2;
    l->most = MIN(d * 16, fast ? 224 : 30); links[k] = l; task_new_kernel(greet, l, "stick"); (void)id; return 0;      // older sticks get 120 KB at a time. They've never seen more, and some fall over
}
static const struct usb_id ids[] = { { USB_ANY, USB_ANY, 8, 6, 0x50, 0 }, { USB_ANY, USB_ANY, 8, 2, 0x50, 0 }, { USB_ANY, USB_ANY, 8, 5, 0x50, 0 } };
const struct usb_driver usbstor_driver = { "usbstor", ids, 3, probe };

// Out of the mailbox, onto the shelf, lights off. Some don't know these words, and those don't keep anything back either.
int usbdisk_off(struct bdev *w) {
    struct stick *s = w->drv; struct link *l = s->used && s->w == w ? hold(s) : 0; if (!l) return -1; u8 sync[10] = { 0x35 }, stop[6] = { 0x1B, 0, 0, 0, 2, 0 };
    IO_OPEN(); int r = order(l, s->lun, sync, 10, 0, 0, 0, 60000); if (r >= 0) r = order(l, s->lun, stop, 6, 0, 0, 0, 30000); IO_CLOSE();
    l->s[s->lun].is = OUT; s->l = 0; let(l); bury(s); return 0;
}
void usbdisk_tell(void) {
    for (int k = 0; k < 16; k++) { struct link *l = links[k]; if (!l) continue; say("plug %04x:%04x, %d KB at a time, %d slots%s\n", l->vendor, l->product, l->most * 4, l->nslot, l->off ? ", lost" : ""); for (int i = 0; i < l->nslot; i++) if (l->s[i].is) say("  slot %d: %s, kind %d%s, %s\n", i, l->s[i].name, l->s[i].type, l->s[i].rem ? ", comes out" : "", l->s[i].is == IN ? "in use" : l->s[i].is == EMPTY ? "empty" : "let go"); }
    for (int i = 0; i < SEATS; i++) { struct stick *s = &st[i]; if (s->used) say("%s: %lu sectors of %u, cache %d, lost %u, refused %u, back %u, %s\n", s->name, s->n, 512u << s->ss, s->cache, s->nlost, s->nbad, s->nback, s->l ? "here" : "away"); }
}
