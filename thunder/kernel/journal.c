// The journal. What's about to change on the disk gets written down in one place first, so pulling the plug leaves all of it or nothing.
// On the disk it's ext3's, so e2fsck and friends can read it: big numbers first, every block that isn't data starts with MAGIC.
#include "journal.h"
#define MAGIC 0xC03B3998u
#define be32 __builtin_bswap32
enum { DESC = 1, COMMIT, SUPER1, SUPER2, REVOKE };                  // what a block is
enum { ESC = 1, SAME = 2, LAST = 8 };                               // on each tag of a DESC
#define TAGS 500                                                    // blocks behind one DESC
#define TAKES 1020                                                  // numbers in one REVOKE
#define CARRY 1024
#define NT ARRLEN(((struct jnl *)0)->t)
// A copy waiting for the disk keeps its papers in the page's own fields
#define OF(f) ((f)->prev)                                           // the page it's a copy of, later the next one of the same change
#define SEQ(f) (*(u64 *)&(f)->next)
static int upto(u64 a, u32 b) { return (i32)((u32)a - b) <= 0; }

struct page *j_page(struct jnl *j) {
    struct page *p; while (!(p = alloc_pages(0, 0)) && !(p = j->pool)) sleep_for(10000000);
    if (p == j->pool) { j->pool = p->hnext; j->npool--; }
    p->index = 0; p->hnext = p->prev = p->next = 0; return p;
}
void j_unpage(struct jnl *j, struct page *p) {
    p->index = 0; p->prev = p->next = 0; p->hnext = 0;
    if (j->npool < 64) { p->hnext = j->pool; j->pool = p; j->npool++; } else free_pages(p, 0);
}

static void relief(struct jnl *j);
// ---- changing things
void j_begin(struct jnl *j) {
    struct task *t = cur;
    if (t->jn) { if (t->jh != j) kprintf("[journal] two disks in one change\n"); t->jn++; return; }
    for (;;) {
        if (!j->bad && j->nrun + j->nrev > (int)j->max) { j_sync(j); continue; }
        if (!j->bad && j->npool < 32 && j->nrun + j->nhome > 64) { relief(j); continue; }      // memory is that short
        if (!j->closed) break;
        sleep_hard(&j->q);
    }
    j->open++; t->jn = 1; t->jh = j;
}
void j_end(struct jnl *j) { struct task *t = cur; if (--t->jn) return; t->jh = 0; if (!--j->open && j->closed) wq_wake(&j->q, 1); }
int j_full(struct jnl *j) { return cur->jn == 1 && j->nrun + j->nrev > (int)j->max; }
void j_dirty(struct jnl *j, struct page *p) {
    if (p->flags & PGF_JNL) return;
    struct page *f = j_page(j); if (p->flags & PGF_JNL) { j_unpage(j, f); return; }      // somebody else was quicker
    u32 h = p->index & 511; f->index = p->index; OF(f) = p; pg_get(p); pgf_on(p, PGF_JNL); f->hnext = j->run[h]; j->run[h] = f; j->nrun++;
}
void j_forget(struct jnl *j, u32 b) {
    struct page *r = j->rev, *n = r && r->index < TAKES ? 0 : j_page(j);
    if (n) { n->hnext = j->rev; j->rev = r = n; j->nrev++; }
    ((u32 *)pg_va(r))[4 + r->index++] = be32(b);
    for (struct page **q = &j->run[b & 511], *f; (f = *q); q = &f->hnext) if (f->index == b) { *q = f->hnext; pgf_off(OF(f), PGF_JNL); pg_put(OF(f)); j_unpage(j, f); j->nrun--; break; }
}
int j_peek(struct jnl *j, u64 b, void *to) { for (struct page *f = j->home[b & 2047]; f; f = f->hnext) if (f->index == b) { copy_page(to, pg_va(f)); return 1; } return 0; }

// ---- on the disk
// A sync by somebody else may have heard about the loss already, and it's told only once. So count.
static long torn(struct jnl *j, long r) { return r ? r : j->b->whole->tears != j->tears ? -EIO : 0; }
static long order(struct jnl *j) { return torn(j, bd_order(j->b)); }
long j_firm(struct jnl *j) { return torn(j, bd_barrier(j->b)); }
static long say(struct jnl *j, u32 start) { u32 *s = pg_va(j->sb); s[6] = be32(j->tseq); s[7] = be32(start); void *v = s; long r = bd_rw(j->b, j->map[0], &v, 1, 1); return r ? r : start ? order(j) : j_firm(j); }
static u32 room(struct jnl *j) { u32 n = j->size - j->first; return n - 1 - (j->head + n - j->tail) % n; }
static void put(struct jnl *j, struct bunch *g, void *p) { u32 b = j->map[j->head]; if (++j->head == j->size) j->head = j->first; bunch_add(g, b, p); }
static void drop(struct jnl *j, u64 b, u32 seq) { for (struct page **q = &j->home[b & 2047], *f; (f = *q);) if (f->index == b && upto(SEQ(f), seq)) { *q = f->hnext; j_unpage(j, f); j->nhome--; } else q = &f->hnext; }
// Everything up to number n goes where it belongs, and that part of the log can be used again.
static long carry(struct jnl *j, u32 n) {
    long r;
    for (;;) {
        int k = 0; for (int h = 0; h < 2048; h++) for (struct page *f = j->home[h]; f && k < CARRY; f = f->hnext) if (upto(SEQ(f), n)) j->v[k++] = f;
        if (!k) break;
        page_sort(j->v, k);
        struct bunch g = { .b = j->b, .how = 1 }; for (int i = 0; i < k; i++) bunch_add(&g, j->v[i]->index, pg_va(j->v[i]));
        if ((r = bunch_end(&g)) || (r = order(j))) return r;
        for (int i = 0; i < k; i++) drop(j, j->v[i]->index, n);
    }
    while (j->tn && upto(j->t[j->t0].seq, n)) { j->t0 = (j->t0 + 1) % NT; j->tn--; }
    j->tail = j->tn ? j->t[j->t0].at : j->head; j->tseq = n + 1; return say(j, j->tail);
}
static long commit(struct jnl *j) {
    struct page *list = 0, *rev, *f, *n; int nb = 0, nr; long r = 0;
    j->closed = 1; while (j->open) sleep_hard(&j->q);              // everybody finishes, nobody starts
    if (!j->nrun && !j->nrev) { j->closed = 0; wq_wake(&j->q, 1); r = j->data(j->fs); if (!r) r = j_firm(j); if (r) goto dead; return 0; }
    j->before(j->fs);
    u32 seq = j->seq;
    for (int h = 0; h < 512; h++) { for (f = j->run[h]; f; f = n) {
        struct page *p = OF(f); n = f->hnext; copy_page(pg_va(f), pg_va(p)); pgf_off(p, PGF_JNL); pg_put(p);
        SEQ(f) = seq; u64 k = f->index & 2047; f->hnext = j->home[k]; j->home[k] = f; j->nhome++; OF(f) = list; list = f; nb++;
    } j->run[h] = 0; }
    rev = j->rev; nr = j->nrev; j->rev = 0; j->nrun = j->nrev = 0; j->seq++; j->closed = 0; wq_wake(&j->q, 1);      // and on they go
    r = j->data(j->fs);                                             // what the new blocks point at has to be there first
    u32 need = (u32)(nb + (nb + TAGS - 1) / TAGS + nr + 1);
    if (!r && (room(j) < need || j->tn == NT || j->nhome - nb > 8192)) r = carry(j, j->done);
    if (!r && room(j) < need) { kprintf("[journal] %u blocks in one go, and room for %u\n", need, room(j)); r = -ENOSPC; }
    if (r) goto dead;
    struct bunch g = { .b = j->b, .how = 1 }; u32 at = j->head, *h = pg_va(j->hd), *s = pg_va(j->sc);
    for (f = rev; f; f = f->hnext) { u32 *v = pg_va(f); v[0] = be32(MAGIC); v[1] = be32(REVOKE); v[2] = be32(seq); v[3] = be32(16 + (u32)f->index * 4); put(j, &g, v); }
    for (f = list; f;) {
        if (f != list) bunch_end(&g);                               // h is still on its way
        memset(h, 0, 4096); h[0] = be32(MAGIC); h[1] = be32(DESC); h[2] = be32(seq); int k = 3, c = 0;
        for (n = f; n && c < TAGS; n = OF(n)) { u32 fl = (*(u32 *)pg_va(n) == be32(MAGIC) ? ESC : 0) | (c ? SAME : 0) | (!OF(n) || c == TAGS - 1 ? LAST : 0); h[k++] = be32((u32)n->index); h[k++] = be32(fl); if (!c++) { memcpy(h + k, (u8 *)pg_va(j->sb) + 48, 16); k += 4; } }
        for (put(j, &g, h); f != n; f = OF(f)) {
            u32 *v = pg_va(f); if (*v != be32(MAGIC)) { put(j, &g, v); continue; }
            bunch_end(&g); copy_page(s, v); *s = 0; put(j, &g, s);        // looks like one of ours, so it goes in disguise
        }
    }
    if ((r = bunch_end(&g)) || (r = order(j))) goto dead;
    memset(h, 0, 4096); h[0] = be32(MAGIC); h[1] = be32(COMMIT); h[2] = be32(seq); *(u64 *)(h + 12) = __builtin_bswap64(wall_ns() / 1000000000);
    put(j, &g, h); if ((r = bunch_end(&g)) || (r = j_firm(j))) goto dead;
    j->done = seq; u32 k = (j->t0 + j->tn++) % NT; j->t[k].seq = seq; j->t[k].at = at; j->last = now_ns(); j->commits++; j->blocks += need;
    for (f = list; f; f = n) { n = OF(f); OF(f) = 0; drop(j, f->index, seq - 1); }      // the version before it is history
    for (f = rev; f; f = n) { u32 *v = pg_va(f); for (u64 i = 0; i < f->index; i++) drop(j, be32(v[4 + i]), seq); n = f->hnext; j_unpage(j, f); }
    j->after(j->fs, seq); return 0;
dead:
    kprintf("[journal] %s: the disk won't take it (%d)\n", j->b->name, (int)r); j->bad = 1; j->broke(j->fs); return -EIO;
}
long j_sync(struct jnl *j) {
    u32 want = j->seq; long r = 0; slock(&j->lk);
    if (j->bad) r = -EIO; else if (!upto(want, j->done)) r = commit(j);      // unless somebody ahead in the line did it for us
    sunlock(&j->lk); return r;
}
static void relief(struct jnl *j) { slock(&j->lk); if (!j->bad && !commit(j) && j->tn) carry(j, j->done); sunlock(&j->lk); }
void j_tidy(struct jnl *j) {
    slock(&j->lk);
    if (!j->bad && j->tn) {
        if (now_ns() - j->last > 20000000000ull) carry(j, j->done);
        else if (room(j) < (j->size - j->first) / 2 || j->nhome > 4096) carry(j, j->t[(j->t0 + (j->tn - 1) / 2) % NT].seq);
    }
    sunlock(&j->lk);
}

// ---- after the lights went out
struct win { u8 *w; u32 at, n; };
static u8 *peek(struct jnl *j, struct win *w, u32 k) {              // block k of the log, read 32 at a time
    if (k < w->at || k >= w->at + w->n) {
        void *v[32]; u32 n = 0; while (n < 32 && k + n < j->size && j->map[k + n] == j->map[k] + n) { v[n] = w->w + n * 4096; n++; }
        w->n = 0; if (bd_rw(j->b, j->map[k], v, (int)n, 0)) return 0; w->at = k; w->n = n;
    }
    return w->w + (k - w->at) * 4096;
}
struct took { u32 b, seq; };
static struct took *took(struct took *t, u32 cap, u32 b) { u32 k = b * 2654435761u >> 7 & (cap - 1); while (t[k].b && t[k].b != b) k = (k + 1) & (cap - 1); return &t[k]; }
static long replay(struct jnl *j, u32 start, u32 seq0) {            // how many changes it found
    u32 end = seq0, cap = 1024, nt = 0; struct took *t = kzalloc(cap * sizeof *t); struct page *wp = alloc_pages(5, 0), *dp = alloc_pages(0, 0), *bp = alloc_pages(0, 0); long r = 0;
    if (!t || !wp || !dp || !bp) { r = -ENOMEM; goto out; }
    struct win w = { .w = pg_va(wp) }; u32 *d = pg_va(dp); void *buf = pg_va(bp);
    for (int pass = 0; pass < 3 && !r; pass++) {                    // where does it end, what was taken back, and then for real
        u32 k = start, seq = seq0, left = j->size;
#define STEP() do { if (++k == j->size) k = j->first; if (!left--) goto next; } while (0)
        while (!pass || seq != end) {
            u32 *h = (void *)peek(j, &w, k); if (!h) { r = -EIO; break; }
            if (h[0] != be32(MAGIC) || h[2] != be32(seq)) break;
            u32 ty = be32(h[1]); if (ty != DESC && ty != COMMIT && ty != REVOKE) break;
            memcpy(d, h, 4096); STEP();
            if (ty == COMMIT) { seq++; if (!pass) end = seq; }
            if (ty == REVOKE && pass == 1) for (u32 n = MIN(be32(d[3]), 4096u) / 4, i = 4; i < n; i++) {
                if (nt * 2 > cap) { struct took *o = t; t = kzalloc(cap * 2 * sizeof *t); if (!t) { t = o; r = -ENOMEM; break; } cap *= 2; for (u32 q = 0; q < cap / 2; q++) if (o[q].b) *took(t, cap, o[q].b) = o[q]; kfree(o); }
                struct took *x = took(t, cap, be32(d[i])); if (!x->b) { nt++; x->b = be32(d[i]); x->seq = seq; } else if (!upto(seq, x->seq)) x->seq = seq;
            }
            if (ty == DESC) for (u32 i = 3; i + 2 <= 1024;) {
                u32 b = be32(d[i]), fl = be32(d[i + 1]) & 0xFFFF; i += fl & SAME ? 2 : 6;
                struct took *x = pass == 2 ? took(t, cap, b) : 0;
                if (x && !(x->b && upto(seq, x->seq))) {
                    void *s = peek(j, &w, k); if (!s) { r = -EIO; break; } memcpy(buf, s, 4096); if (fl & ESC) *(u32 *)buf = be32(MAGIC);
                    if (b >= j->b->nsec / 8) { r = -EIO; break; } if ((r = bd_rw(j->b, b, &buf, 1, 1))) break;
                }
                STEP(); if (fl & LAST) break;
            }
            if (r) break;
        }
next:;
    }
out:
    kfree(t); if (wp) free_pages(wp, 5); if (dp) free_pages(dp, 0); if (bp) free_pages(bp, 0); if (r) return r;
    j->seq = end + 1; return (long)(end - seq0);                    // one number skipped, in case half of the next change is still lying around
}
void j_free(struct jnl *j) {
    for (int h = 0; h < 512; h++) for (struct page *f = j->run[h], *n; f; f = n) { n = f->hnext; pgf_off(OF(f), PGF_JNL); pg_put(OF(f)); free_pages(f, 0); }
    for (int h = 0; h < 2048; h++) for (struct page *f = j->home[h], *n; f; f = n) { n = f->hnext; free_pages(f, 0); }
    for (struct page *f = j->rev, *n; f; f = n) { n = f->hnext; free_pages(f, 0); }
    for (struct page *f = j->pool, *n; f; f = n) { n = f->hnext; free_pages(f, 0); }
    if (j->sb) free_pages(j->sb, 0); if (j->hd) free_pages(j->hd, 0); if (j->sc) free_pages(j->sc, 0); kfree(j->v); kfree(j->map); kfree(j);
}
struct jnl *j_open(struct bdev *b, u32 *map, u32 n, int *ran) {
    struct jnl *j = kzalloc(sizeof *j); if (!j) { kfree(map); return ERR_PTR(-ENOMEM); }
    j->b = b; j->tears = b->whole->tears; j->map = map; j->v = kmalloc(CARRY * 8); j->sb = alloc_pages(0, 0); j->hd = alloc_pages(0, 0); j->sc = alloc_pages(0, 0); long r = -ENOMEM; if (!j->v || !j->sb || !j->hd || !j->sc) goto no;
    for (int i = 0; i < 64; i++) { struct page *p = alloc_pages(0, 0); if (!p) goto no; j_unpage(j, p); }
    u32 *s = pg_va(j->sb); void *v = s; if ((r = bd_rw(b, map[0], &v, 1, 0))) goto no;
    u32 ty = be32(s[1]); j->size = be32(s[4]); j->first = be32(s[5]); r = -EINVAL;
    if (s[0] != be32(MAGIC) || (ty != SUPER1 && ty != SUPER2) || be32(s[3]) != 4096 || j->size > n || !j->first || j->first + 256 > j->size) goto no;
    if (ty == SUPER2 && be32(s[10]) & ~1u) { kprintf("[journal] %s: features %x, not one of ours\n", b->name, be32(s[10])); goto no; }
    j->seq = be32(s[6]); *ran = 0;
    if (s[7]) {
        u32 at = be32(s[7]); if (at < j->first || at >= j->size) goto no;
        if ((r = replay(j, at, j->seq)) < 0) goto no; *ran = (int)r;
        if ((r = j_firm(j))) goto no;
    }
    if (s[8]) { *ran = -1; s[8] = 0; }
    j->max = MIN((j->size - j->first) / 4, 2048u); j->done = j->seq - 1; j->tseq = j->seq; j->head = j->tail = j->first;
    if (be32(s[7]) && (r = say(j, 0))) goto no;
    return j;
no: j_free(j); return ERR_PTR(r);
}
long j_start(struct jnl *j) {
    u32 *s = pg_va(j->sb); if (s[1] != be32(SUPER2)) { memset(s + 9, 0, 4096 - 36); s[1] = be32(SUPER2); s[16] = be32(1); } s[9] = 0; s[10] |= be32(1);      // we do take things back
    j->head = j->tail = j->first; j->tn = 0; j->tseq = j->seq; return say(j, j->first);
}
long j_stop(struct jnl *j) {
    slock(&j->lk); long r = j->bad ? -EIO : commit(j); if (!r) r = carry(j, j->done); if (!r) r = say(j, 0);
    sunlock(&j->lk); return r;
}
void j_make(void *first, u32 n, const u8 *uuid, u32 seq) { u32 *s = first; memset(s, 0, 4096); s[0] = be32(MAGIC); s[1] = be32(SUPER2); s[3] = be32(4096); s[4] = be32(n); s[5] = be32(1); s[6] = be32(seq); s[16] = be32(1); memcpy(s + 12, uuid, 16); }
