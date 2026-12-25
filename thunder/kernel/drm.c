// A KMS device on top of whatever framebuffers the firmware set up. Up to four screens, a cursor each, dumb buffers.
#include "loader.h"
#include "block.h"
#include "gpu.h"

extern u8 *g_fb; extern u32 g_fbw, g_fbh, g_fbp; extern int g_fbcon, g_quiet, g_fbswap, g_fbhold; extern u64 g_fbpa;
#define CRTC 10
#define ENC  11
#define CONN 12
#define PRI  13
#define CUR  14
enum { P_TYPE = 20, P_FB, P_CRTC, P_CX, P_CY, P_CW, P_CH, P_SX, P_SY, P_SW, P_SH, P_DMG, P_ACT, P_MODE, P_DPMS, P_LINK, P_END };
static const struct { const char *n; u32 fl; u64 lo, hi; } props[] = {
    { "type", 8 | 4, 0, 0 }, { "FB_ID", 0x80000000u | 64, 0xfbfbfbfb, 0 }, { "CRTC_ID", 0x80000000u | 64, 0xcccccccc, 0 }, { "CRTC_X", 0x80000000u | 128, (u64)-2147483648ll, 2147483647 }, { "CRTC_Y", 0x80000000u | 128, (u64)-2147483648ll, 2147483647 },
    { "CRTC_W", 0x80000002u, 0, 2147483647 }, { "CRTC_H", 0x80000002u, 0, 2147483647 }, { "SRC_X", 0x80000002u, 0, 4294967295 }, { "SRC_Y", 0x80000002u, 0, 4294967295 }, { "SRC_W", 0x80000002u, 0, 4294967295 }, { "SRC_H", 0x80000002u, 0, 4294967295 },
    { "FB_DAMAGE_CLIPS", 0x80000010u, 0, 0 }, { "ACTIVE", 0x80000002u, 0, 1 }, { "MODE_ID", 0x80000010u, 0, 0 }, { "DPMS", 8, 0, 0 }, { "link-status", 8, 0, 0 } };
struct minfo { u32 clock; u16 hd, hs, he, ht, sk, vd, vs, ve, vt, sc; u32 rf, fl, ty; char nm[32]; };
struct fbo { struct fbo *next; int id, ref; struct inode *bo; u32 w, h, pitch, fmt, off, np; u8 **pg; void *own; struct gfb g; };
struct blob { struct blob *next; int id; u32 n; u8 d[]; };
struct evb { u32 type, len; u64 ud; u32 sec, usec, seq, crtc; };
struct cl { struct inode *h[512]; struct evb q[32]; u32 qh, qt; struct waitq w; int uni, atomic; };
struct st { int active, mode; int fb, cfb; i32 cx, cy; };
// A screen and everything that hangs off it. The first one is the one the kernel itself writes on, so its picture lives in the globals.
struct head { struct st s; struct minfo mode, modes[32]; int nmode, lit, hwcur, pend, own; struct cl *fcl; u64 fud; struct timer vbt; u8 **fb; u32 *w, *h, *p; int *swap; };
static struct head hd[4]; static int nhead = 1; int g_head; struct pic g_pic[4];
static int off(struct head *h) { return h == hd ? 0 : 20 + 10 * (int)(h - hd); }        // 10 to 14 for the first, 40 to 44, 50 to 54, 60 to 64
static struct head *hof(u32 id, u32 *k) { for (int i = 0; i < nhead; i++) { u32 o = (u32)off(&hd[i]); if (id >= CRTC + o && id <= CUR + o) { *k = id - o; return &hd[i]; } } return 0; }
static struct gpu *gp(struct head *h) { return h == hd || (g_gpu && g_gpu->many) ? g_gpu : 0; }
#define TURN(h) (g_head = (int)((h) - hd))        // which one the card's driver should mean. Only with blk held
static struct fbo *fbs; static struct blob *blobs; static int nid = 100;
static struct cl *master;
#define FRAME 16666667ull
static u32 vbseq(void) { return (u32)(now_ns() / FRAME); }
static struct slock blk;

static struct fbo *fbf(int id) { for (struct fbo *f = fbs; f; f = f->next) if (f->id == id) return f; return 0; }
static struct blob *blf(int id) { for (struct blob *b = blobs; b; b = b->next) if (b->id == id) return b; return 0; }
static void fb_unref(struct fbo *f) { if (--f->ref) return; struct fbo **q = &fbs; while (*q && *q != f) q = &(*q)->next; if (*q) *q = f->next; if (f->g.res) { slock(&blk); g_gpu->forget(&f->g); sunlock(&blk); } for (u32 i = 0; i < f->np; i++) pg_put(va_pg(f->pg[i])); kfree(f->pg); inode_put(f->bo); kfree(f); }

// ---- pixels to the screen, with the cursor drawn on the way
static void row(struct fbo *f, u32 y, u32 x0, u32 x1, u32 *out) {
    u64 a = f->off + (u64)y * f->pitch + x0 * 4ull, n = (x1 - x0) * 4ull; u8 *o = (u8 *)out;
    while (n) { u64 k = MIN(n, 4096 - (a & 4095)); if (a >> 12 >= f->np) { memset(o, 0, n); return; } memcpy(o, f->pg[a >> 12] + (a & 4095), k); a += k; o += k; n -= k; }
}
static void swaprb(u32 *p, u32 n) { for (u32 i = 0; i < n; i++) p[i] = (p[i] & 0xFF00FF00) | (p[i] >> 16 & 255) | (p[i] & 255) << 16; }
static void blit(struct head *h, struct fbo *f, struct fbo *c, i32 cx, i32 cy, i32 x0, i32 y0, i32 x1, i32 y1) {
    static u32 line[8192], cl[512];
    x0 = MAX(x0, 0); y0 = MAX(y0, 0); x1 = MIN(x1, (i32)MIN(*h->w, f->w)); y1 = MIN(y1, (i32)MIN(*h->h, f->h));
    if (x0 >= x1) return;
    for (i32 y = y0; y < y1; y++) {
        u32 *scr = (u32 *)(*h->fb + (u64)y * *h->p) + x0;
        int hit = c && y >= cy && y < cy + (i32)c->h && cx < x1 && cx + (i32)c->w > x0;
        if (!hit && !*h->swap) { row(f, (u32)y, (u32)x0, (u32)x1, scr); continue; }
        row(f, (u32)y, (u32)x0, (u32)x1, line);
        if (hit) {
            u32 cw = MIN(c->w, 512u); row(c, (u32)(y - cy), 0, cw, cl);
            for (i32 k = 0; k < (i32)cw; k++) {
                i32 x = cx + k; if (x < x0 || x >= x1) continue;
                u32 s = cl[k], a = s >> 24, *d = &line[x - x0]; if (!a) continue;
                if (a == 255) { *d = s; continue; }
                u32 ia = 255 - a, rb = (*d & 0xFF00FF) * ia, g = (*d >> 8 & 255) * ia;
                rb = ((rb + 0x800080 + (rb >> 8 & 0xFF00FF)) >> 8) & 0xFF00FF; g = (g + 128 + (g >> 8)) >> 8; *d = s + rb + (g << 8);
            }
        }
        if (*h->swap) swaprb(line, (u32)(x1 - x0));
        memcpy(scr, line, (u64)(x1 - x0) * 4);
    }
}
// ---- a word from the kernel, on top of everything. For when the desktop can't say it itself
static const char *said[2]; void splash_say(const char *t), text_at(int x, int y, const char *t, int z, u32 bg, u32 fg); int text_w(const char *t);
static void sign(i32 r[4]) { int z = g_fbh >= 1800 ? 2 : 1, w = MIN((MAX(text_w(said[0]), text_w(said[1])) + 80) * z, (int)g_fbw), h = MIN(138 * z, (int)g_fbh); r[0] = ((i32)g_fbw - w) / 2; r[1] = ((i32)g_fbh - h) / 2; r[2] = r[0] + w; r[3] = r[1] + h; }
static void speak(void) {              // blk is ours, the big lock isn't
    i32 r[4]; sign(r); int z = g_fbh >= 1800 ? 2 : 1; for (i32 y = r[1]; y < r[3]; y++) for (i32 x = r[0]; x < r[2]; x++) { int edge = x < r[0] + z || y < r[1] + z || x >= r[2] - z || y >= r[3] - z; ((u32 *)(g_fb + (u64)y * g_fbp))[x] = edge ? g_fbswap ? 0x635A54 : 0x545A63 : g_fbswap ? 0x2A231F : 0x1F232A; }
    for (int i = 0; i < 2; i++) text_at(((i32)g_fbw - text_w(said[i]) * z) / 2, r[1] + (34 + i * 42) * z, said[i], z, 0x1F232A, i ? 0x9CA1AC : 0xF2F3F5);
    if (g_gpu && g_gpu->show) g_gpu->show(r[0], r[1], r[2] - r[0], r[3] - r[1]); if (g_gpu && g_gpu->turn) g_gpu->turn();
}
static void put_rects(struct head *h, int fbid, int cfb, i32 cx, i32 cy, i32 (*r)[4], int n) {
    struct fbo *f = fbf(fbid), *c = cfb ? fbf(cfb) : 0; if (!f) return;
    f->ref++; if (c) c->ref++;
    slock(&blk); TURN(h); if (h == hd) g_fbcon = 0; struct gpu *g = gp(h); int done = 0, talk = h == hd && said[0]; IO_OPEN();
    if (g && g->direct && !talk && !c && !f->off && !(f->pitch & 3) && !*h->swap) { if (!f->g.pg) f->g = (struct gfb){ 0, f->pitch / 4, f->h, f->np, f->pg }; done = !g->direct(&f->g, *h->w, *h->h, r, n); }
    while (__atomic_load_n(&g_fbhold, __ATOMIC_SEQ_CST)) cpu_pause();      // the card is waking up and wants its memory to itself
    for (int i = 0; i < n && !done; i++) if (g && g->show) { i32 x = MAX(r[i][0], 0), y = MAX(r[i][1], 0), x1 = MIN(r[i][2], (i32)*h->w), y1 = MIN(r[i][3], (i32)*h->h); if (x < x1 && y < y1) { blit(h, f, c, cx, cy, x, y, x1, y1); g->show(x, y, x1 - x, y1 - y); } } else blit(h, f, c, cx, cy, r[i][0], r[i][1], r[i][2], r[i][3]);
    if (g && g->turn && !done) g->turn(); if (talk) speak();
    IO_CLOSE(); sunlock(&blk);
    fb_unref(f); if (c) fb_unref(c);
}
void drm_note(const char *a, const char *b) {
    struct st *S = &hd->s; if (g_fbcon || !S->active) { splash_say(a ? a : ""); return; } if (!g_fb) return;
    i32 r[1][4]; if (a) { slock(&blk); g_head = 0; said[0] = a; said[1] = b; IO_OPEN(); speak(); IO_CLOSE(); sunlock(&blk); return; }
    if (!said[0]) return; sign(r[0]); said[0] = 0; if (S->fb) put_rects(hd, S->fb, hd->hwcur ? 0 : S->cfb, S->cx, S->cy, r, 1);
}
static void vblank(struct timer *t) {
    struct head *h = 0; for (int i = 0; i < nhead; i++) if (&hd[i].vbt == t) h = &hd[i];
    if (!h || !h->pend) return;
    h->pend = 0; struct cl *c = h->fcl; if (!c) return;
    u64 n = now_ns(); if (c->qh - c->qt < 32) c->q[c->qh++ & 31] = (struct evb){ 2, 32, h->fud, (u32)(n / 1000000000), (u32)(n / 1000 % 1000000), vbseq(), (u32)(CRTC + off(h)) };
    wq_wake(&c->w, POLLIN);
}
static void arm(struct head *h, struct cl *c, u64 ud, int want) { if (want) { h->pend = 1; h->fcl = c; h->fud = ud; } timer_del(&h->vbt); timer_add(&h->vbt, (now_ns() / FRAME + 1) * FRAME); }

static void mkmode(struct minfo *m, u32 w, u32 h) { memset(m, 0, sizeof *m); m->hd = (u16)w; m->hs = (u16)(w + 48); m->he = (u16)(w + 80); m->ht = (u16)(w + 160); m->vd = (u16)h; m->vs = (u16)(h + 3); m->ve = (u16)(h + 8); m->vt = (u16)(h + 30); m->rf = 60; m->clock = m->ht * m->vt * 60u / 1000; m->fl = 9; m->ty = 0x40; snprintf(m->nm, 32, "%ux%u", w, h); }
static int known(struct head *o, u32 w, u32 h) { for (int i = 0; i < o->nmode; i++) if (o->modes[i].hd == w && o->modes[i].vd == h) return 1; return 0; }
static int setmode(struct head *o, u32 w, u32 h) {      // also the first time round, when the card may still be showing what the firmware left
    struct gpu *g = gp(o); if (w == *o->w && h == *o->h && o->lit) return 0;
    if (!g || !g->mode) { o->lit = 1; return w == *o->w && h == *o->h ? 0 : -EINVAL; }
    slock(&blk); TURN(o); u32 ow = *o->w, oh = *o->h; IO_OPEN(); int e = g->mode(w, h); if (e && (ow != w || oh != h)) g->mode(ow, oh); IO_CLOSE(); sunlock(&blk);
    if (!e) { o->lit = 1; mkmode(&o->mode, w, h); } return e;
}
// The cursor as the card likes it, 64 by 64. 0: we'll draw it ourselves
static int hw(struct head *h, struct fbo *c, i32 x, i32 y, int fresh) {
    static u32 px[4096]; struct gpu *g = gp(h); if (!g || !g->cursor || (c && (c->w > 64 || c->h > 64))) { if (h->hwcur && g) { h->hwcur = 0; slock(&blk); TURN(h); IO_OPEN(); g->cursor(px, 0); IO_CLOSE(); sunlock(&blk); } return 0; }
    slock(&blk); TURN(h); int e = 0; IO_OPEN();
    if (c && (fresh || !h->hwcur)) { memset(px, 0, sizeof px); for (u32 i = 0; i < c->h; i++) row(c, i, 0, c->w, px + i * 64); g->at(x, y); e = g->cursor(px, 1); } else if (c) g->at(x, y); else if (h->hwcur) e = g->cursor(px, 0);
    IO_CLOSE(); sunlock(&blk); h->hwcur = c && !e; return !e;
}

static long commit(struct head *h, struct cl *c, struct st *nw, i32 (*dm)[4], int nd, int newfb, u64 ud, int ev) {
    struct st old = h->s; i32 r[18][4]; int n = 0; i32 W = (i32)*h->w, H = (i32)*h->h;
    struct fbo *keep = nw->fb && nw->fb != old.fb ? fbf(nw->fb) : 0, *kc = nw->cfb && nw->cfb != old.cfb ? fbf(nw->cfb) : 0;
    if (keep) keep->ref++;
    if (kc) kc->ref++;
    h->s = *nw; struct st S = h->s;
    if (old.fb && old.fb != S.fb) { struct fbo *f = fbf(old.fb); if (f) fb_unref(f); }
    struct fbo *hc = S.cfb ? fbf(S.cfb) : 0; int was = h->hwcur, card = S.active && (S.cfb || h->hwcur) ? hw(h, hc, S.cx, S.cy, old.cfb != S.cfb) : 0;
    int cm = old.cfb != S.cfb || old.cx != S.cx || old.cy != S.cy; struct fbo *oc = old.cfb ? fbf(old.cfb) : 0, *ncur = S.cfb ? fbf(S.cfb) : 0;
    if (card && was) cm = 0;
    if (S.active && S.fb) {
        if (!old.active || !old.fb || newfb > 1) { r[0][0] = r[0][1] = 0; r[0][2] = W; r[0][3] = H; n = 1; }
        else {
            if (newfb && nd < 0) { r[n][0] = r[n][1] = 0; r[n][2] = W; r[n++][3] = H; }
            for (int i = 0; i < nd && n < 16; i++) memcpy(r[n++], dm[i], 16);
            if (cm || newfb) { if (oc && cm) { r[n][0] = old.cx; r[n][1] = old.cy; r[n][2] = old.cx + (i32)oc->w; r[n++][3] = old.cy + (i32)oc->h; } if (ncur && cm) { r[n][0] = S.cx; r[n][1] = S.cy; r[n][2] = S.cx + (i32)ncur->w; r[n++][3] = S.cy + (i32)ncur->h; } }
        }
        if (n) put_rects(h, S.fb, card ? 0 : S.cfb, S.cx, S.cy, r, n);
    } else if (old.active && !S.active) {
        struct gpu *g = gp(h); slock(&blk); TURN(h); IO_OPEN(); for (i32 y = 0; y < H; y++) memset(*h->fb + (u64)y * *h->p, 0, (u64)W * 4);
        if (g && g->show) g->show(0, 0, W, H); if (g && g->turn) g->turn(); IO_CLOSE(); sunlock(&blk);
    }
    if (oc && old.cfb != S.cfb) fb_unref(oc);
    arm(h, c, ud, ev);
    return 0;
}

static int newh(struct cl *c, struct inode *i) { for (int k = 1; k < 512; k++) if (!c->h[k]) { c->h[k] = i; return k; } return 0; }
static struct inode *H(struct cl *c, u32 h) { return h < 512 ? c->h[h] : 0; }
static long addfb(struct cl *c, u32 w, u32 h, u32 pitch, u32 fmt, u32 off, u32 hd) {
    struct inode *b = H(c, hd); if (!b) return -ENOENT;
    if (!w || !h || w > 8192 || h > 8192 || pitch < w * 4 || off + (u64)pitch * h > PG_UP(b->size)) return -EINVAL;
    struct fbo *f = kzalloc(sizeof *f); inode_get(b); f->bo = b; f->w = w; f->h = h; f->pitch = pitch; f->fmt = fmt; f->off = off; f->ref = 1; f->own = c; f->id = nid++;
    f->np = (u32)(PG_UP(b->size) >> 12); f->pg = kmalloc(f->np * 8ull);
    for (u32 i = 0; i < f->np; i++) { struct page *p = cache_get(b, i); if (IS_ERR(p)) { f->np = i; f->next = 0; fb_unref(f); return -ENOMEM; } f->pg[i] = pg_va(p); }
    f->next = fbs; fbs = f; return f->id;
}
static void rmfb(int id) { struct fbo *f = fbf(id); if (!f || !f->own) return; f->own = 0; for (struct head *h = hd; h < hd + nhead; h++) if (h->s.fb == id || h->s.cfb == id) { struct st n = h->s; if (n.fb == id) { n.fb = 0; n.active = 0; } if (n.cfb == id) n.cfb = 0; commit(h, 0, &n, 0, 0, 0, 0, 0); } fb_unref(f); }

static int objp(u32 id0, u32 *id, u64 *v) {
    int n = 0; u32 o = 0; struct head *h = hof(id0, &o); if (!h) return 0;
#define PP(a, b) (id[n] = a, v[n++] = (u64)(b))
    struct st S = h->s; struct fbo *cf = S.cfb ? fbf(S.cfb) : 0; int cr = CRTC + off(h);
    if (o == PRI) { PP(P_TYPE, 1); PP(P_FB, S.fb); PP(P_CRTC, S.fb ? cr : 0); PP(P_CX, 0); PP(P_CY, 0); PP(P_CW, *h->w); PP(P_CH, *h->h); PP(P_SX, 0); PP(P_SY, 0); PP(P_SW, (u64)*h->w << 16); PP(P_SH, (u64)*h->h << 16); PP(P_DMG, 0); }
    if (o == CUR) { PP(P_TYPE, 2); PP(P_FB, S.cfb); PP(P_CRTC, S.cfb ? cr : 0); PP(P_CX, (i64)S.cx); PP(P_CY, (i64)S.cy); PP(P_CW, cf ? cf->w : 0); PP(P_CH, cf ? cf->h : 0); PP(P_SX, 0); PP(P_SY, 0); PP(P_SW, cf ? (u64)cf->w << 16 : 0); PP(P_SH, cf ? (u64)cf->h << 16 : 0); }
    if (o == CRTC) { PP(P_ACT, S.active); PP(P_MODE, S.mode); }
    if (o == CONN) { PP(P_CRTC, S.active ? cr : 0); PP(P_DPMS, S.active ? 0 : 3); PP(P_LINK, 0); }
    return n;
}
static int list(u64 up, u32 have, const u32 *v, u32 n) { return up && have >= n && n ? copy_out(up, v, n * 4ull) : 0; }

// Everything for every screen comes in one go, and it's all of it or none of it.
static long atomic(struct cl *c, u64 a) {
    struct { u32 fl, no; u64 ob, cp, pr, va, rs, ud; } q; if (GET(q, a)) return -EFAULT;
    if (!c->atomic || q.no > 32) return -EINVAL;
    struct want { struct st n; u32 nw, nh, pw, ph; int in, dm, pf; i32 pcrtc, ccrtc; } w[4]; u32 ob[32], cp[32]; if (copy_in(ob, q.ob, q.no * 4ull) || copy_in(cp, q.cp, q.no * 4ull)) return -EFAULT;
    if ((q.fl & 1) && !(q.fl & 0x100)) for (u32 i = 0; i < q.no; i++) { u32 o; struct head *h = hof(ob[i], &o); if (!h || !h->pend) continue; if (q.fl & 0x200) return -EBUSY; while (h->pend) sleep_on(0, now_ns() + 1000000); }
    for (int i = 0; i < nhead; i++) w[i] = (struct want){ .n = hd[i].s, .nw = *hd[i].w, .nh = *hd[i].h, .pcrtc = -1, .ccrtc = -1 };
    int k = 0;
    for (u32 i = 0; i < q.no; i++) for (u32 j = 0; j < cp[i]; j++, k++) {
        u32 p, o; u64 v; if (GET(p, q.pr + (u64)k * 4) || GET(v, q.va + (u64)k * 8)) return -EFAULT;
        struct head *h = hof(ob[i], &o); if (!h) return -ENOENT; struct want *t = &w[h - hd]; struct st *n = &t->n; t->in = 1; if (p == P_CRTC && v && v != (u64)(CRTC + off(h))) return -EINVAL;
        if (o == CRTC) { if (p == P_ACT) n->active = !!v; else if (p == P_MODE) { if (v && !blf((int)v)) return -EINVAL; if (v) { if (blf((int)v)->n < sizeof(struct minfo)) return -EINVAL; if (memcmp(blf((int)v)->d + 4, (u8 *)&h->mode + 4, 16)) { struct minfo *mi = (void *)blf((int)v)->d; if (!known(h, mi->hd, mi->vd)) return -EINVAL; t->nw = mi->hd; t->nh = mi->vd; } } n->mode = (int)v; } else return -ENOENT; }
        else if (o == PRI) { switch (p) { case P_FB: if (v && !fbf((int)v)) return -ENOENT; n->fb = (int)v; t->pf = 1; break; case P_CRTC: t->pcrtc = (i32)v; break; case P_DMG: t->dm = (int)v; break; case P_CX: case P_CY: case P_SX: case P_SY: if (v) return -EINVAL; break; case P_CW: t->pw = (u32)v; break; case P_CH: t->ph = (u32)v; break; case P_SW: case P_SH: break; default: return -ENOENT; } }
        else if (o == CUR) { switch (p) { case P_FB: if (v && !fbf((int)v)) return -ENOENT; n->cfb = (int)v; break; case P_CRTC: t->ccrtc = (i32)v; break; case P_CX: n->cx = (i32)v; break; case P_CY: n->cy = (i32)v; break; case P_CW: case P_CH: case P_SX: case P_SY: case P_SW: case P_SH: break; default: return -ENOENT; } }
        else if (o == CONN) { if (p != P_CRTC && p != P_LINK && p != P_DPMS) return -ENOENT; }
        else return -ENOENT;
    }
    for (int i = 0; i < nhead; i++) if (w[i].in) {
        struct want *t = &w[i]; if (t->pcrtc == 0) t->n.fb = 0;
        if (t->ccrtc == 0) t->n.cfb = 0;
        if ((t->pw && t->pw != t->nw) || (t->ph && t->ph != t->nh)) return -EINVAL;
        if (t->n.fb) { struct fbo *f = fbf(t->n.fb); if (!f || f->w < t->nw || f->h < t->nh) return -EINVAL; }
        if (t->n.cfb && (!fbf(t->n.cfb) || fbf(t->n.cfb)->w > 256)) return -EINVAL;
    }
    if (q.fl & 0x100) return 0;
    for (int i = 0; i < nhead; i++) if (w[i].in) {
        struct want *t = &w[i]; struct head *h = &hd[i];
        if (t->n.active && (t->nw != *h->w || t->nh != *h->h || !h->lit)) { int e = setmode(h, t->nw, t->nh); if (e) return e; t->pf = 2; t->dm = 0; }
        i32 r[16][4]; int nd = -1; struct blob *b = t->dm ? blf(t->dm) : 0; if (b) { nd = (int)(b->n / 16); if (nd > 16) nd = -1; else memcpy(r, b->d, (u64)nd * 16); }
        long e = commit(h, c, &t->n, r, nd, t->pf, q.ud, q.fl & 1); if (e) return e;
    }
    return 0;
}

static int painter; int drm_owner(struct proc *p) { return p->pid == painter; }        // whoever draws the screen, the one program that has to stay
static long d_ioctl(struct file *f, u32 cmd, u64 a) {
    struct cl *c = f->priv; u32 nr = cmd & 0xFF, o; struct head *h; static const u32 fm[2] = { 0x34325258, 0x34325241 };
    if ((cmd >> 8 & 0xFF) != 'd') return -ENOTTY;
    if (nr == 0xBC || nr == 0xB0 || nr == 0xA2) painter = cur->p->pid;
    switch (nr) {
    case 0x00: { struct { int v[3], p; u64 nl, n, dl, d, el, e; } v; if (GET(v, a)) return -EFAULT; static const char *nm = "thunder", *dt = "20261221", *ds = "ThunderOS display"; v.v[0] = 1; v.v[1] = v.v[2] = 0; if (v.n) copy_out(v.n, nm, MIN(v.nl, 7ull)); if (v.d) copy_out(v.d, dt, MIN(v.dl, 8ull)); if (v.e) copy_out(v.e, ds, MIN(v.el, 17ull)); v.nl = 7; v.dl = 8; v.el = 17; return PUT(a, v); }
    case 0x01: { u64 v[2]; if (GET(v, a)) return -EFAULT; v[0] = 0; return PUT(a, v); }
    case 0x02: { u32 m = 1; return PUT(a, m); }
    case 0x07: case 0x11: case 0x1E: master = c; return 0;
    case 0x1F: if (master == c) master = 0; return 0;
    case 0x0C: { u64 v[2]; if (GET(v, a)) return -EFAULT; switch (v[0]) { case 1: v[1] = 1; break; case 3: v[1] = 24; break; case 4: v[1] = 0; break; case 5: v[1] = 3; break; case 6: v[1] = 1; break; case 7: v[1] = 0; break; case 8: case 9: v[1] = 64; break; case 0x10: v[1] = 0; break; case 0x12: v[1] = 1; break; case 0x11: case 0x13: case 0x14: case 0x15: case 2: v[1] = 0; break; default: return -EINVAL; } return PUT(a, v); }
    case 0x0D: { u64 v[2]; if (GET(v, a)) return -EFAULT; if (v[0] == 2) c->uni = (int)v[1]; else if (v[0] == 3) { c->atomic = (int)v[1]; c->uni = 1; } else if (v[0] == 4) ; else return -EINVAL; return 0; }
    case 0x09: case 0xB4: { u32 h; if (GET(h, a)) return -EFAULT; if (!H(c, h)) return -EINVAL; inode_put(c->h[h]); c->h[h] = 0; return 0; }
    case 0x2D: { struct { u32 h, fl; int fd; } v; if (GET(v, a)) return -EFAULT; struct inode *b = H(c, v.h); if (!b) return -ENOENT; inode_get(b); inode_get(b); struct file *n = file_new(b, d_attach(0, "/dmabuf:", b), &reg_fops, O_RDWR); v.fd = fd_install(n, 0, !!(v.fl & O_CLOEXEC)); return v.fd < 0 ? v.fd : PUT(a, v); }
    case 0x2E: { struct { u32 h, fl; int fd; } v; if (GET(v, a)) return -EFAULT; struct file *g = fd_file(v.fd); if (!g) return -EBADF; if (g->op != &reg_fops) { file_put(g); return -EINVAL; } v.h = 0; for (u32 k = 1; k < 512; k++) if (c->h[k] == g->i) v.h = k; if (!v.h) { inode_get(g->i); v.h = (u32)newh(c, g->i); } file_put(g); return PUT(a, v); }
    case 0x3A: {     // wait for a refresh. WebKit paces itself with this, and answering early makes it spin
        u32 v[6]; if (copy_in(v, a, 24)) return -EFAULT; if (v[0] & 0x4000000) return -EINVAL;
        u32 s = vbseq(), to = v[0] & 1 ? s + v[1] : v[1]; if ((v[0] & 0x10000000) && (i32)(to - s) <= 0) to = s + 1;
        if ((i32)(to - s) > 600) return -EINVAL;
        if ((i32)(to - s) > 0) { int w = sleep_on(0, (now_ns() / FRAME + (to - s)) * FRAME); if (w && w != -ETIMEDOUT) return -EINTR; }
        u64 n = now_ns() / FRAME * FRAME; v[1] = vbseq(); *(u64 *)(v + 2) = n / 1000000000; *(u64 *)(v + 4) = n / 1000 % 1000000; return copy_out(a, v, 24); }
    case 0xA0: { struct { u64 p[4]; u32 n[4], lim[4]; } v; if (GET(v, a)) return -EFAULT; u32 l[3][4], nh = (u32)nhead; for (int i = 0; i < nhead; i++) for (int j = 0; j < 3; j++) l[j][i] = (u32)(off(&hd[i]) + (j == 0 ? CRTC : j == 1 ? CONN : ENC)); if (list(v.p[1], v.n[1], l[0], nh) || list(v.p[2], v.n[2], l[1], nh) || list(v.p[3], v.n[3], l[2], nh)) return -EFAULT; v.n[0] = 0; v.n[1] = v.n[2] = v.n[3] = nh; v.lim[0] = v.lim[2] = 16; v.lim[1] = v.lim[3] = 8192; return PUT(a, v); }
    case 0xA1: case 0xA2: {
        struct { u64 cp; u32 nc, id, fb, x, y, gs, mv; struct minfo m; } v; if (GET(v, a)) return -EFAULT; h = hof(v.id, &o); if (!h || o != CRTC) return -ENOENT;
        if (nr == 0xA1) { v.fb = (u32)h->s.fb; v.x = v.y = v.gs = 0; v.mv = (u32)h->s.active; v.m = h->mode; return PUT(a, v); }
        struct st n = h->s; n.active = v.mv && v.fb; n.fb = v.mv ? (int)v.fb : 0; if (v.mv && v.fb && !fbf((int)v.fb)) return -ENOENT; if (n.active) { if (!known(h, v.m.hd, v.m.vd)) return -EINVAL; struct fbo *x = fbf((int)v.fb); if (x->w < v.m.hd || x->h < v.m.vd) return -EINVAL; int e = setmode(h, v.m.hd, v.m.vd); if (e) return e; } return commit(h, c, &n, 0, -1, 2, 0, 0); }
    case 0xA3: case 0xBB: { struct { u32 fl, cr; i32 x, y; u32 w, h, hd; } v; if (GET(v, a)) return -EFAULT; h = hof(v.cr, &o); if (!h || o != CRTC) return -ENOENT; struct st n = h->s; if (v.fl & 1) { int old = h->own; h->own = 0; n.cfb = 0; if (v.hd) { long r = addfb(c, v.w, v.h, v.w * 4, fm[1], 0, v.hd); if (r < 0) return r; n.cfb = h->own = (int)r; } if (v.fl & 2) { n.cx = v.x; n.cy = v.y; } long r = commit(h, c, &n, 0, 0, 0, 0, 0); if (old) rmfb(old); return r; } n.cx = v.x; n.cy = v.y; return commit(h, c, &n, 0, 0, 0, 0, 0); }
    case 0xA4: case 0xA5: return -EINVAL;
    case 0xA6: { u32 v[5]; if (copy_in(v, a, 20)) return -EFAULT; h = hof(v[0], &o); if (!h || o != ENC) return -ENOENT; v[1] = 5; v[2] = (u32)(CRTC + off(h)); v[3] = 1u << (h - hd); v[4] = 0; return copy_out(a, v, 20); }
    case 0xA7: {
        struct { u64 ep, mp, pp, vp; u32 nm, np, ne, enc, id, ty, tid, con, mw, mh, sp, pad; } v; if (GET(v, a)) return -EFAULT; h = hof(v.id, &o); if (!h || o != CONN) return -ENOENT;
        u32 id[16], en = (u32)(ENC + off(h)); u64 pv[16]; int n = objp(v.id, id, pv);
        if (v.nm >= (u32)h->nmode && v.mp && copy_out(v.mp, h->modes, (u64)h->nmode * sizeof h->mode)) return -EFAULT;
        if (v.np >= (u32)n && v.pp) { copy_out(v.pp, id, (u64)n * 4); copy_out(v.vp, pv, (u64)n * 8); }
        if (list(v.ep, v.ne, &en, 1)) return -EFAULT;
        v.nm = (u32)h->nmode; v.np = (u32)n; v.ne = 1; v.enc = en; v.ty = 15; v.tid = (u32)(h - hd) + 1; v.con = 1; v.mw = *h->w * 254 / 960; v.mh = *h->h * 254 / 960; v.sp = 1; v.pad = 0; return PUT(a, v); }
    case 0xAA: {
        struct { u64 vp, ep; u32 id, fl; char nm[32]; u32 nv, ne; } v; if (GET(v, a)) return -EFAULT; if (v.id < P_TYPE || v.id >= P_END) return -ENOENT;
        int i = (int)v.id - P_TYPE; u64 r[4] = { props[i].lo, props[i].hi, 2, 3 }; u32 nv = props[i].fl & 0x10 ? 0 : props[i].fl & 64 ? 1 : 2, ne = 0;
        struct { u64 v; char n[32]; } e[4]; memset(e, 0, sizeof e); static const char *const en[3][4] = { { "Overlay", "Primary", "Cursor" }, { "On", "Standby", "Suspend", "Off" }, { "Good", "Bad" } };
        if (props[i].fl & 8) { int w = v.id == P_TYPE ? 0 : v.id == P_DPMS ? 1 : 2; while (ne < 4 && en[w][ne]) { e[ne].v = ne; r[ne] = ne; strcpy(e[ne].n, en[w][ne]); ne++; } nv = ne; }
        if (v.vp && v.nv >= nv && nv && copy_out(v.vp, r, nv * 8)) return -EFAULT;
        if (v.ep && v.ne >= ne && ne && copy_out(v.ep, e, ne * 40)) return -EFAULT;
        v.fl = props[i].fl; memset(v.nm, 0, 32); strcpy(v.nm, props[i].n); v.nv = nv; v.ne = ne; return PUT(a, v); }
    case 0xAB: { return 0; }
    case 0xBA: return 0;
    case 0xAC: { struct { u32 id, n; u64 d; } v; if (GET(v, a)) return -EFAULT; struct blob *b = blf((int)v.id); if (!b) return -ENOENT; if (v.n >= b->n && copy_out(v.d, b->d, b->n)) return -EFAULT; v.n = b->n; return PUT(a, v); }
    case 0xBD: { struct { u64 d; u32 n, id; } v; if (GET(v, a)) return -EFAULT; if (!v.n || v.n > 65536) return -EINVAL; struct blob *b = kmalloc(sizeof *b + v.n); b->id = nid++; b->n = v.n; if (copy_in(b->d, v.d, v.n)) { kfree(b); return -EFAULT; } b->next = blobs; blobs = b; v.id = (u32)b->id; return PUT(a, v); }
    case 0xBE: { int id; if (GET(id, a)) return -EFAULT; for (struct blob **q = &blobs; *q; q = &(*q)->next) if ((*q)->id == id) { struct blob *b = *q; *q = b->next; kfree(b); return 0; } return -ENOENT; }
    case 0xAE: { u32 v[7]; if (copy_in(v, a, 28)) return -EFAULT; if (v[4] != 32) return -EINVAL; long r = addfb(c, v[1], v[2], v[3], v[5] == 32 ? fm[1] : fm[0], 0, v[6]); if (r < 0) return r; v[0] = (u32)r; return copy_out(a, v, 28); }
    case 0xB8: { struct { u32 id, w, h, fmt, fl, hd[4], pt[4], of[4]; u32 pad; u64 md[4]; } v; if (GET(v, a)) return -EFAULT; if (v.fmt != fm[0] && v.fmt != fm[1]) return -EINVAL; if ((v.fl & 2) && v.md[0]) return -EINVAL; long r = addfb(c, v.w, v.h, v.pt[0], v.fmt, v.of[0], v.hd[0]); if (r < 0) return r; v.id = (u32)r; return PUT(a, v); }
    case 0xAF: case 0xD0: { int id; if (GET(id, a)) return -EFAULT; if (!fbf(id)) return -ENOENT; if (nr == 0xD0) { struct fbo *x = fbf(id); if (x->own) { x->own = 0; fb_unref(x); } return 0; } rmfb(id); return 0; }
    case 0xB0: { struct { u32 cr, fb, fl, rs; u64 ud; } v; if (GET(v, a)) return -EFAULT; if (!fbf((int)v.fb)) return -ENOENT; h = hof(v.cr, &o); if (!h || o != CRTC) return -ENOENT; if (h->pend) return -EBUSY; struct st n = h->s; n.fb = (int)v.fb; return commit(h, c, &n, 0, -1, 1, v.ud, v.fl & 1); }
    case 0xB1: { struct { u32 fb, fl, co, n; u64 cp; } v; if (GET(v, a)) return -EFAULT; i32 r[16][4]; int n = 0; if (v.n && v.n <= 16) for (u32 i = 0; i < v.n; i++) { u16 k[4]; if (copy_in(k, v.cp + i * 8, 8)) return -EFAULT; for (int j = 0; j < 4; j++) r[n][j] = k[j]; n++; } else { r[0][0] = r[0][1] = 0; r[0][2] = r[0][3] = 8192; n = 1; } for (h = hd; h < hd + nhead; h++) if (h->s.fb == (int)v.fb) put_rects(h, h->s.fb, h->hwcur ? 0 : h->s.cfb, h->s.cx, h->s.cy, r, n); return 0; }
    case 0xB2: { struct { u32 h, w, bpp, fl, hd, pt; u64 sz; } v; if (GET(v, a)) return -EFAULT; if (!v.w || !v.h || v.w > 16384 || v.h > 16384 || v.bpp > 32) return -EINVAL; v.pt = (v.w * ((v.bpp + 7) / 8) + 63) & ~63u; v.sz = PG_UP((u64)v.pt * v.h); struct inode *b = tmpfs_file("dumb", v.sz); if (!b) return -ENOMEM; v.hd = (u32)newh(c, b); if (!v.hd) { inode_put(b); return -ENOMEM; } return PUT(a, v); }
    case 0xB3: { struct { u32 h, p; u64 of; } v; if (GET(v, a)) return -EFAULT; if (!H(c, v.h)) return -ENOENT; v.of = (u64)v.h << 32; return PUT(a, v); }
    case 0xB5: { struct { u64 p; u32 n, pad; } v; if (GET(v, a)) return -EFAULT; u32 l[8]; for (int i = 0; i < nhead; i++) l[i * 2] = (u32)(PRI + off(&hd[i])), l[i * 2 + 1] = (u32)(CUR + off(&hd[i])); if (list(v.p, v.n, l, (u32)nhead * 2)) return -EFAULT; v.n = (u32)nhead * 2; return PUT(a, v); }
    case 0xB6: { struct { u32 id, cr, fb, pc, gs, nf; u64 fp; } v; if (GET(v, a)) return -EFAULT; h = hof(v.id, &o); if (!h || (o != PRI && o != CUR)) return -ENOENT; const u32 *l = o == PRI ? fm : fm + 1; u32 n = o == PRI ? 2 : 1; if (list(v.fp, v.nf, l, n)) return -EFAULT; v.fb = (u32)(o == PRI ? h->s.fb : h->s.cfb); v.cr = v.fb ? (u32)(CRTC + off(h)) : 0; v.pc = 1u << (h - hd); v.gs = 0; v.nf = n; return PUT(a, v); }
    case 0xB9: { struct { u64 pp, vp; u32 n, id, ty, pad; } v; if (copy_in(&v, a, 28)) return -EFAULT; u32 id[16]; u64 pv[16]; int n = objp(v.id, id, pv); if (!n && (!hof(v.id, &o) || o != ENC)) return -EINVAL; if (n && v.n >= (u32)n && v.pp) { if (copy_out(v.pp, id, (u64)n * 4) || copy_out(v.vp, pv, (u64)n * 8)) return -EFAULT; } v.n = (u32)n; return copy_out(a, &v, 28); }
    case 0xBC: return atomic(c, a);
    }
    return -EINVAL;
}
static long d_rd(struct file *f, struct uio *u, u64 *p) { struct cl *c = f->priv; (void)p; long d = 0; while (c->qh == c->qt) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&c->w, FOREVER); if (r) return r; } while (c->qt != c->qh && u->left >= 32) { if (uio_put(u, &c->q[c->qt & 31], 32) != 32) return -EFAULT; c->qt++; d += 32; } return d; }
static u32 d_poll(struct file *f, struct waitq **q) { struct cl *c = f->priv; q[0] = &c->w; return c->qh != c->qt ? POLLIN : 0; }
static long d_mmap(struct file *f, struct vma *v) {
    struct cl *c = f->priv; u32 h = (u32)(v->off >> 32); struct inode *b = H(c, h); if (!b) return -EINVAL;
    inode_get(b); file_put(v->file); v->file = file_new(b, 0, &reg_fops, O_RDWR); v->off &= 0xFFFFFFFFull; b->wmaps++; return 0;
}
static void d_close(struct file *f) {
    struct cl *c = f->priv; if (master == c) master = 0;
    for (int i = 0; i < nhead; i++) if (hd[i].fcl == c) { hd[i].fcl = 0; hd[i].pend = 0; }
    for (int go = 1; go;) { go = 0; for (struct fbo *x = fbs; x; x = x->next) if (x->own == c) { rmfb(x->id); go = 1; break; } }
    for (int k = 0; k < 512; k++) if (c->h[k]) inode_put(c->h[k]);
    kfree(c); int up = 0; for (int i = 0; i < nhead; i++) up |= hd[i].s.fb; if (up) return;
    for (int i = 0; i < nhead; i++) if (hd[i].hwcur) hw(&hd[i], 0, 0, 0, 0); slock(&blk); g_head = 0; sunlock(&blk); g_fbcon = 1; gpu_text();
}
static const struct fops drm_f = { .read = d_rd, .poll = d_poll, .ioctl = d_ioctl, .mmap = d_mmap, .close = d_close };
void drm_opened(struct file *f) { if (f->op == &drm_f) f->priv = kzalloc(sizeof(struct cl)); }
// Start at the size the monitor is made for, whatever the firmware thought of.
static void fit(void) {
    extern char g_cmdline[]; u32 w = 0, h = 0, ow = g_fbw, oh = g_fbh; const char *p = strstr(g_cmdline, "screen=");
    if (p) { for (p += 7; *p >= '0' && *p <= '9'; p++) w = w * 10 + (u32)(*p - '0'); if (*p == 'x') for (p++; *p >= '0' && *p <= '9'; p++) h = h * 10 + (u32)(*p - '0'); }
    int can = g_gpu && g_gpu->mode; if (can && g_gpu->want) { u32 a, b; if (g_gpu->want(&a, &b)) w = a, h = b; }
    if (w < 640 || h < 480) return;
    if (!can) { if (w != ow || h != oh) kprintf("[drm] this monitor is made for %ux%u, but %ux%u is the best the firmware offers\n", w, h, ow, oh); return; }
    w &= ~7u; if ((w == ow && h == oh) || w > g_gpu->maxw || h > g_gpu->maxh) return;
    if (g_gpu->mode(w, h)) g_gpu->mode(ow, oh); void splash_again(void); splash_again(); gpu_text();
}
// What this screen can do, for Settings. Without a driver for the card only the loader can change it, so then it's for next time.
static long dp_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; static const int CAP2 = 2048; char *b = kzalloc((u64)CAP2); if (!b) return -ENOMEM; extern char g_cmdline[]; const char *p = strstr(g_cmdline, "screen="); int live = g_gpu && g_gpu->mode, n = snprintf(b, 64, "now=%ux%u\n", g_fbw, g_fbh);
    if (p) { char s[16] = { 0 }; for (int i = 0; i < 15 && p[7 + i] && p[7 + i] != ' '; i++) s[i] = p[7 + i]; n += snprintf(b + n, 40, "best=%s\n", s); }
    if (!live) n += snprintf(b + n, 20, "later=1\n"); n += snprintf(b + n, 20, "screens=%d\n", nhead);
    extern int efi_there(void); if (efi_there()) n += snprintf(b + n, 20, "uefi=1\n"); if (g_more.csm) n += snprintf(b + n, 20, "csm=1\n");
    if ((p = strstr(g_cmdline, "cardrom="))) { int i = n; while (*p && *p != ' ' && n - i < 20) b[n++] = *p++; b[n++] = '\n'; }      // what became of the card's own driver, says the loader
    const char *mod_how(void); if (mod_how()) n += snprintf(b + n, 20, "nvidia=%s\n", mod_how());
    for (int i = 1; i < nhead; i++) n += snprintf(b + n, 40, "screen%d=%ux%u\n", i + 1, *hd[i].w, *hd[i].h);
    if (live) for (int i = 0; i < hd->nmode && n < CAP2 - 40; i++) n += snprintf(b + n, 32, "mode=%ux%u\n", hd->modes[i].hd, hd->modes[i].vd);
    else for (u32 i = 0; i < g_more.n && n < CAP2 - 40; i++) n += snprintf(b + n, 32, "mode=%ux%u\n", g_more.wh[i][0], g_more.wh[i][1]);
    long r = *pos >= (u64)n ? 0 : uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; kfree(b); return r;
}
const struct fops display_fops = { .read = dp_rd };
// The other screens: more plugs on a card we can drive, or more pictures from the firmware.
static struct { u8 *fb; u32 w, h, p; int swap; } ex[4];
static void more(void) {
    extern char g_cmdline[]; const char *p = strstr(g_cmdline, "heads="); int ask = p ? p[6] - '0' : 0;
    hd[0].fb = &g_fb; hd[0].w = &g_fbw; hd[0].h = &g_fbh; hd[0].p = &g_fbp; hd[0].swap = &g_fbswap;
    for (int i = 1; i < 4; i++) { hd[i].fb = &ex[i].fb; hd[i].w = &ex[i].w; hd[i].h = &ex[i].h; hd[i].p = &ex[i].p; hd[i].swap = &ex[i].swap; }
    for (int i = 0; i < 4; i++) g_pic[i] = (struct pic){ hd[i].fb, hd[i].w, hd[i].h, hd[i].p, hd[i].swap };
    if (g_gpu && g_gpu->many) {
        int most = MIN(g_gpu->many(), 4); for (int i = 1; i < most; i++) {
            u32 w = 0, h = 0; g_head = i; if (!g_gpu->want(&w, &h)) { if (i >= ask) break; w = 1920; h = 1080; }
            if (!g_gpu->modes) w &= ~7u; if (g_gpu->mode(w, h)) break; nhead++; kprintf("[drm] screen %d: %ux%u\n", i + 1, w, h);
        }
        g_head = 0; return;
    }
    for (u32 i = 0; i < g_more.scrs && i < 4 && nhead < 4; i++) {
        struct bootscr *s = &g_more.scr[i]; if (s->fb == g_fbpa || !s->fb || !s->w || !s->h || s->pitch < s->w * 4u) continue;
        int k = nhead++; ex[k].fb = map_mmio(s->fb, (u64)s->pitch * s->h, 1); ex[k].w = s->w; ex[k].h = s->h; ex[k].p = s->pitch; ex[k].swap = s->rgb == 1; kprintf("[drm] screen %d: %ux%u, from the firmware\n", k + 1, s->w, s->h);
    }
}
static void lists(void) {
    for (int i = 0; i < nhead; i++) {
        static const u16 std[][2] = { { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1280, 1024 }, { 1440, 900 }, { 1600, 900 }, { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 2560, 1600 }, { 3840, 2160 } };
        struct head *o = &hd[i]; struct gpu *g = gp(o); u32 real[32][2]; int n = 0; if (g && g->modes) { TURN(o); n = g->modes(real, 32); } o->nmode = 0; o->lit = 0; mkmode(&o->modes[o->nmode++], *o->w, *o->h); o->modes[0].ty = 0x48; o->mode = o->modes[0]; o->vbt.fn = vblank;
        for (int k = 0; k < n && o->nmode < 32; k++) if (!known(o, real[k][0], real[k][1])) mkmode(&o->modes[o->nmode++], real[k][0], real[k][1]);
        if (g && g->mode && !g->modes) for (u32 k = 0; k < sizeof std / 4; k++) if (std[k][0] <= g->maxw && std[k][1] <= g->maxh && !known(o, std[k][0], std[k][1])) mkmode(&o->modes[o->nmode++], std[k][0], std[k][1]);
    }
    g_head = 0;
}
// A driver that turned up late, because it had to be read from the disk first. It only gets the screens while nobody is drawing on them. No big lock here.
int drm_newcard(struct gpu *g) {
    IO_CLOSE(); slock(&blk); int busy = fbs != 0; struct gpu *was = g_gpu; u32 ow = g_fbw, oh = g_fbh; if (busy || !g_fb) { sunlock(&blk); IO_OPEN(); return -EBUSY; }
    g_head = 0; g_gpu = g; IO_OPEN(); u32 w = 0, h = 0; int e = g->want && g->want(&w, &h) ? g->mode(w, h) : -EINVAL; if (e) e = g->mode(1920, 1080); if (e) e = g->mode(ow, oh);
    if (!e) { nhead = 1; more(); lists(); hd[0].lit = 1; for (int i = 1; i < nhead; i++) hd[i].lit = 1; snprintf(g_gpuname, sizeof g_gpuname, "%s", g->name); } else g_gpu = was;
    IO_CLOSE(); if (!e) { void splash_again(void); splash_again(); gpu_text(); } sunlock(&blk); IO_OPEN(); return e;
}
void drm_init(void) {
    gpu_init(); if (!g_fb) return; fit();
    u32 w = g_fbw, h = g_fbh; more(); lists();
    dev_add("/dev/dri/card0", S_IFCHR | 0660, MKDEV(226, 0), &drm_f, 0);
    const char *p = "/sys/devices/platform/thunder-gpu"; sys_add("/sys/devices/platform/thunder-gpu/uevent", "DRIVER=thunder\nMODALIAS=platform:thunder-gpu\n"); sys_link("/sys/devices/platform/thunder-gpu/subsystem", "/sys/bus/platform"); sys_add("/sys/bus/platform/uevent", ""); sys_link("/sys/bus/platform/devices/thunder-gpu", p);
    void sys_dev(const char *path, const char *sub, const char *name, u64 rdev, const char *node, const char *db); sys_dev("/sys/devices/platform/thunder-gpu/drm/card0", "drm", "card0", MKDEV(226, 0), "dri/card0", ""); sys_link("/sys/devices/platform/thunder-gpu/drm/card0/device", p);
    sys_add("/sys/kernel/thunder/gpu", g_gpuname); sys_add("/sys/class/drm/version", "drm 1.1.0 20060810\n");
    kprintf("[drm] %ux%u on %d screen%s. The firmware had %u, and %u monitor%s said what they are\n", w, h, nhead, nhead > 1 ? "s" : "", g_more.gops, g_more.said, g_more.said == 1 ? "" : "s");
}
