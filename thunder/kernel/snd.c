// /dev/snd: one card, one stereo 48 kHz device each way, speaking ALSA. Programs convert everything else themselves.
#include "k.h"
#include "audio.h"

typedef struct { u32 min, max; u32 omin : 1, omax : 1, intg : 1, empty : 1; } iv;
struct hwp { u32 flags, mask[3][8], mres[5][8]; iv i[12], ires[9]; u32 rmask, cmask, info, msbits, rnum, rden; u64 fifo; u8 rsv[64]; }; _Static_assert(sizeof(struct hwp) == 608, "hw params");
struct swp { int tsmode; u32 step, sleepmin; u64 availmin, align, start, stop, silth, silsz, boundary; u32 proto, tstype; u8 rsv[56]; }; _Static_assert(sizeof(struct swp) == 136, "sw params");
struct pst { int state, p1; u64 trig[2], ts[2], appl, hw; i64 delay; u64 avail, amax, over; int sus; u32 atd; u64 ats[2], dts[2]; u32 acc; u8 rsv[20]; }; _Static_assert(sizeof(struct pst) == 152, "status");
struct sync { u32 flags, p; union { struct { int state, p1; u64 hw, ts[2]; int sus, p3; u64 ats[2]; } s; u8 r[64]; }; union { struct { u64 appl, amin; } c; u8 r2[64]; }; }; _Static_assert(sizeof(struct sync) == 136, "sync");
enum { OPEN, SETUP, PREP, RUN, XRUN, DRAIN, PAUSE };
enum { SBITS, FBITS, CHANS, RATE, PTIME, PSIZE, PBYTES, PERS, BTIME, BSIZE, BBYTES, TICK };
#define MAXB 16384          // frames; the card's own ring is four times that
#define ORD  4              // 64 KB

struct tmr;
struct pcm { int cap, state, users; u8 *buf; u64 hw, appl, sent, base, played, amax; u32 last, per, B; struct swp sw; struct waitq q; struct timer t; u64 trig, pn; struct tmr *tm; };
static struct pcm P[2]; static const audio_dev_t *card; static u8 *ring; static u32 rf;      // rf: ring length in frames

// /dev/snd/timer, attached to a stream: one tick per period. PulseAudio sleeps on this instead of the stream.
struct tmr { struct pcm *p; struct tmr *next; int run, tread; u32 ticks; struct waitq q; };
static void period(struct pcm *p) { u64 n = p->per ? p->hw / p->per : 0; if (n == p->pn) return; u64 d = n - p->pn; p->pn = n; for (struct tmr *t = p->tm; t; t = t->next) if (t->run) { t->ticks += (u32)MIN(d, 1000ull); wq_wake(&t->q, POLLIN); } }

static void unring(void) { if (ring) { card->ring_close(); ring = 0; } }
static u64 avail(struct pcm *p) { i64 a = p->cap ? (i64)(p->hw - p->appl) : (i64)(p->hw + p->B - p->appl); return a < 0 ? 0 : (u64)a; }
static void rset(u64 at, const u8 *s, u64 n) { while (n) { u32 o = (u32)(at % rf), k = (u32)MIN(n, (u64)(rf - o)); if (s) { memcpy(ring + o * 4, s, k * 4ull); s += k * 4; } else memset(ring + o * 4, 0, k * 4ull); at += k; n -= k; } }
// Hand whatever is new to the card, and leave quiet behind it.
static void push(struct pcm *p) {
    if (p->cap || !ring || (p->state != RUN && p->state != DRAIN)) return;
    if (p->sent > p->appl) p->sent = p->appl;                       // rewound
    if (p->sent < p->hw) p->sent = MIN(p->hw, p->appl);              // too late for those
    u64 n = p->appl - p->sent; if (n > p->B) { p->sent = p->appl - p->B; n = p->B; }
    while (n) { u32 o = (u32)(p->sent % p->B), k = (u32)MIN(n, (u64)(p->B - o)); rset(p->base + p->sent, p->buf + o * 4, k); p->sent += k; n -= k; }
    rset(p->base + p->sent, 0, MIN(4096u, rf / 4));
}
static void halt(struct pcm *p, int st) { p->state = st; timer_del(&p->t); p->trig = now_ns(); if (!p->cap) unring(); else if (card->cap_close) card->cap_close(); wq_wake(&p->q, POLLIN | POLLOUT | POLLERR); }
static void look(struct pcm *p) {
    if (p->state != RUN && p->state != DRAIN) return;
    if (p->cap) { i16 t[512]; u32 n; while ((n = card->cap_read(t, 256))) for (u32 i = 0; i < n; i++) { memcpy(p->buf + p->hw % p->B * 4, t + i * 2, 4); p->hw++; } }
    else {
        u32 now = card->ring_pos() / 4; p->played += (now + rf - p->last) % rf; p->last = now;
        u64 h = p->played > p->base ? p->played - p->base : 0;
        if (p->state == DRAIN && h >= p->appl) { p->hw = p->appl; halt(p, SETUP); return; }
        if (h > p->hw) p->hw = h;
    }
    period(p); u64 a = avail(p); if (a > p->amax) p->amax = a;
    if (p->sw.stop < p->sw.boundary && a >= p->sw.stop) { if (!p->cap) p->hw = MIN(p->hw, p->appl); halt(p, XRUN); }
}
static void beat(struct timer *t) {
    struct pcm *p = container_of(t, struct pcm, t); look(p); if (p->state != RUN && p->state != DRAIN) return;
    u64 a = avail(p), m = p->sw.availmin, w = p->per; if (a >= m) wq_wake(&p->q, p->cap ? POLLIN : POLLOUT); else w = m - a;
    w = MIN(w, p->per - p->hw % p->per + 8);
    if (p->cap && w > 480) w = 480;
    timer_add(t, now_ns() + MAX(w * 20833, 1000000ull));
}
static long start(struct pcm *p) {
    if (p->state != PREP) return -EBADFD;
    if (p->cap) { if (!card->cap_open || card->cap_open()) return -EIO; }
    else { u32 b = rf * 4; if (!ring && !(ring = card->ring_open(&b))) return -EIO; rf = b / 4; p->played = p->last = card->ring_pos() / 4; p->base = p->played + 96 - p->hw; p->sent = p->hw; }
    p->state = RUN; p->trig = now_ns(); push(p); p->t.fn = beat; timer_add(&p->t, now_ns() + 1000000); return 0;
}
static void prep(struct pcm *p) { timer_del(&p->t); if (!p->cap) unring(); else if (p->state == RUN && card->cap_close) card->cap_close(); p->hw = p->appl = p->sent = p->amax = p->pn = 0; p->state = PREP; }

// ---- picking a format: narrow every range until nothing moves
static int cut(iv *v, u32 a, u32 b) { u32 x = v->min, y = v->max; if (a > v->min) { v->min = a; v->omin = 0; } if (b < v->max) { v->max = b; v->omax = 0; } return v->min != x || v->max != y; }
static int times(iv *t, iv *s) {
    int c = cut(s, (u32)((u64)t->min * 48 / 1000), (u32)MIN(((u64)t->max * 48 + 999) / 1000, 0xFFFFFFFFull));
    u64 a = (u64)s->min * 1000, b = (u64)s->max * 1000; if (a / 48 >= t->min && (a / 48 > t->min || (a % 48 && !t->omin))) { t->min = (u32)(a / 48); t->omin = a % 48 != 0; c = 1; }
    if ((b + 47) / 48 <= t->max && ((b + 47) / 48 < t->max || (b % 48 && !t->omax))) { t->max = (u32)((b + 47) / 48); t->omax = b % 48 != 0; c = 1; } return c;
}
static int bytes(iv *y, iv *s) { return cut(s, (y->min + 3) / 4, y->max / 4) | cut(y, s->min * 4, s->max > 0x3FFFFFFF ? 0xFFFFFFFF : s->max * 4); }
static long refine(struct hwp *h) {
    struct hwp o = *h; iv *i = h->i;
    h->mask[0][0] &= 1 << 0 | 1 << 3; h->mask[1][0] &= 1 << 2; h->mask[2][0] &= 1; for (int m = 0; m < 3; m++) { for (int k = 1; k < 8; k++) h->mask[m][k] = 0; if (!h->mask[m][0]) return -EINVAL; }
    for (int k = 0; k < 12; k++) if (k != PTIME && k != BTIME && k != TICK) { if (i[k].omin) { i[k].min++; i[k].omin = 0; } if (i[k].omax) { i[k].max--; i[k].omax = 0; } i[k].intg = 1; }
    cut(&i[SBITS], 16, 16); cut(&i[FBITS], 32, 32); cut(&i[CHANS], 2, 2); cut(&i[RATE], 48000, 48000); cut(&i[PSIZE], 64, MAXB / 2); cut(&i[PERS], 2, 128); cut(&i[BSIZE], 128, MAXB);
    for (int n = 0, c = 1; c && n < 40; n++) {
        c = times(&i[PTIME], &i[PSIZE]) | times(&i[BTIME], &i[BSIZE]) | bytes(&i[PBYTES], &i[PSIZE]) | bytes(&i[BBYTES], &i[BSIZE]);
        for (int k = 0; k < 11; k++) if (i[k].min > i[k].max || (i[k].min == i[k].max && (i[k].omin || i[k].omax))) return -EINVAL;
        iv *s = &i[PSIZE], *q = &i[PERS], *b = &i[BSIZE]; c |= cut(b, s->min * q->min, s->max * q->max); c |= cut(s, (b->min + q->max - 1) / q->max, b->max / q->min); if (s->min > s->max || !s->min) return -EINVAL;
        c |= cut(q, (b->min + s->max - 1) / s->max, b->max / s->min);
    }
    h->cmask = 0; for (int m = 0; m < 3; m++) if (memcmp(o.mask[m], h->mask[m], 32)) h->cmask |= 1u << m;
    for (int k = 0; k < 12; k++) { if (i[k].min > i[k].max) return -EINVAL; if (memcmp(&o.i[k], &i[k], sizeof(iv))) h->cmask |= 1u << (k + 8); }
    h->info = 0x90103; h->msbits = 16; h->rnum = 48000; h->rden = 1; h->fifo = 0; return 0;
}
static long setup(struct pcm *p, struct hwp *h) {
    long e = refine(h); if (e) return e;
    iv *i = h->i; if (i[PSIZE].min != i[PSIZE].max) cut(&i[PSIZE], i[PSIZE].min, i[PSIZE].min); if ((e = refine(h))) return e;
    if (i[PERS].min != i[PERS].max) cut(&i[PERS], i[PERS].max, i[PERS].max);
    if ((e = refine(h))) return e;
    p->per = i[PSIZE].min; p->B = p->per * i[PERS].min; p->sw = (struct swp){ .availmin = p->per, .start = 1, .stop = p->B, .boundary = 1ull << 62 }; p->state = SETUP; p->hw = p->appl = p->sent = 0; memset(p->buf, 0, MAXB * 4); return 0;
}

static long xfer(struct file *f, struct pcm *p, u64 va, u64 n) {
    u64 d = 0; if (p->state == XRUN) return -EPIPE; if (p->state != PREP && p->state != RUN && p->state != PAUSE) return -EBADFD;
    if (p->cap && p->state == PREP) { long e = start(p); if (e) return e; }
    while (d < n) {
        look(p); if (p->state == XRUN) return d ? (long)d : -EPIPE;
        u64 a = avail(p); if (a > p->B) a = p->B;
        if (!a) {
            if (p->state == PREP && !p->cap) { long e = start(p); if (e) return e; continue; }
            if (f->flags & O_NONBLOCK) return d ? (long)d : -EAGAIN;
            long r = sleep_on(&p->q, now_ns() + 10000000000ull); if (r) return d ? (long)d : r == -ETIMEDOUT ? -EIO : r; continue;
        }
        u32 o = (u32)(p->appl % p->B); u64 k = MIN(MIN(n - d, a), (u64)(p->B - o));
        if (p->cap ? copy_out(va + d * 4, p->buf + o * 4, k * 4) : copy_in(p->buf + o * 4, va + d * 4, k * 4)) return d ? (long)d : -EFAULT;
        p->appl += k; d += k; push(p);
        if (!p->cap && p->state == PREP && p->appl - p->hw >= p->sw.start) { long e = start(p); if (e) return e; }
    }
    return (long)d;
}
static void info(u32 *b, int cap) { memset(b, 0, 288); b[2] = (u32)cap; strlcpy((char *)&b[4], "HDA Analog", 64); strlcpy((char *)&b[20], card->name, 80); strlcpy((char *)&b[40], "subdevice #0", 32); b[50] = 1; b[51] = P[cap].users ? 0 : 1; }
static long p_ioctl(struct file *f, u32 c, u64 a) {
    struct pcm *p = f->priv; u32 v; long e; union { struct hwp h; struct swp s; struct pst st; struct sync y; u32 w[80]; u64 q[4]; } u;
    if (c >> 8 % 32 == 0 || (c >> 8 & 0xFF) != 'A') return -ENOTTY;
    switch (c & 0xFF) {
    case 0x00: v = 2 << 16 | 18; return PUT(a, v);
    case 0x01: info(u.w, p->cap); return copy_out(a, u.w, 288);
    case 0x02: case 0x03: case 0x04: return 0;
    case 0x10: if (GET(u.h, a)) return -EFAULT; e = refine(&u.h); return PUT(a, u.h) ? -EFAULT : e;
    case 0x11: if (p->state == RUN || p->state == DRAIN) return -EBADFD; if (GET(u.h, a)) return -EFAULT; e = setup(p, &u.h); return PUT(a, u.h) ? -EFAULT : e;
    case 0x12: halt(p, OPEN); return 0;
    case 0x13: if (p->state == OPEN) return -EBADFD; if (GET(u.s, a)) return -EFAULT; u.s.boundary = u.s.boundary ? u.s.boundary : 1ull << 62; if (!u.s.availmin) u.s.availmin = 1; p->sw = u.s; look(p); if (p->state == RUN) timer_add(&p->t, now_ns() + 1000000); return PUT(a, u.s);
    case 0x20: case 0x24: { look(p); u64 n = now_ns(); memset(&u.st, 0, sizeof u.st); u.st.state = p->state; u.st.sus = p->state; u.st.trig[0] = p->trig / 1000000000; u.st.trig[1] = p->trig % 1000000000; u.st.ts[0] = u.st.ats[0] = u.st.dts[0] = n / 1000000000; u.st.ts[1] = u.st.ats[1] = u.st.dts[1] = n % 1000000000; u.st.appl = p->appl; u.st.hw = p->hw; u.st.avail = avail(p); u.st.amax = p->amax; p->amax = 0; u.st.delay = p->cap ? (i64)(p->hw - p->appl) : (i64)(p->appl - p->hw); return PUT(a, u.st); }
    case 0x21: { look(p); if (p->state == XRUN) return -EPIPE; i64 d = p->cap ? (i64)(p->hw - p->appl) : (i64)(p->appl - p->hw); return PUT(a, d); }
    case 0x22: look(p); return p->state == XRUN ? -EPIPE : 0;
    case 0x23: { if (GET(u.y, a)) return -EFAULT; if (u.y.flags & 1 || p->state == RUN) look(p); if (!(u.y.flags & 2)) { p->appl = u.y.c.appl; push(p); } if (!(u.y.flags & 4)) p->sw.availmin = u.y.c.amin; u64 n = now_ns(); u.y.s.state = u.y.s.sus = p->state; u.y.s.hw = p->hw; u.y.s.ts[0] = u.y.s.ats[0] = n / 1000000000; u.y.s.ts[1] = u.y.s.ats[1] = n % 1000000000; u.y.c.appl = p->appl; u.y.c.amin = p->sw.availmin; return PUT(a, u.y); }
    case 0x32: if (GET(v, a) || v > 1) return -EINVAL; u.w[0] = v; u.w[1] = 0; u.q[1] = 0; u.w[4] = v * 16; u.w[5] = 32; return copy_out(a, u.w, 24);
    case 0x40: if (p->state == OPEN) return -EBADFD; prep(p); return 0;
    case 0x41: p->hw = p->appl; return 0;
    case 0x42: return start(p);
    case 0x43: if (p->state == OPEN) return -EBADFD; halt(p, SETUP); return 0;
    case 0x44: if (p->state == OPEN) return -EBADFD; if (p->state == PREP && p->appl > p->hw && !p->cap && (e = start(p))) return e; if (p->state != RUN || p->cap) { halt(p, SETUP); return 0; } p->state = DRAIN; while (p->state == DRAIN) { if (f->flags & O_NONBLOCK) return -EAGAIN; if ((e = sleep_on(&p->q, FOREVER))) return e; } return 0;
    case 0x45: if ((u32)a) { if (p->state != RUN) return -EBADFD; look(p); halt(p, PAUSE); } else { if (p->state != PAUSE) return -EBADFD; p->state = PREP; return start(p); } return 0;
    case 0x46: case 0x49: { u64 n; if (GET(n, a)) return -EFAULT; look(p); u64 room = (c & 0xFF) == 0x46 ? p->appl - MIN(p->appl, p->hw) : avail(p); n = MIN(n, room); if ((c & 0xFF) == 0x46) p->appl -= n; else p->appl += n; push(p); return PUT(a, n); }
    case 0x48: halt(p, XRUN); return 0;
    case 0x50: case 0x51: { if (GET(u.q, a)) return -EFAULT; if (((c & 0xFF) == 0x51) != p->cap) return -EINVAL; long r = xfer(f, p, u.q[1], u.q[2]), o = r < 0 ? 0 : r; if (PUT(a, o)) return -EFAULT; return r < 0 ? r : 0; }
    }
    return -ENOTTY;
}
static u32 p_poll(struct file *f, struct waitq **q) { struct pcm *p = f->priv; q[0] = &p->q; look(p); if (p->state == XRUN || p->state == OPEN || p->state == SETUP) return POLLERR | (p->cap ? POLLIN | 0x40 : POLLOUT | 0x100); if (p->state == DRAIN || (p->cap && p->state == PREP)) return 0; return avail(p) >= p->sw.availmin ? p->cap ? POLLIN | 0x40 : POLLOUT | 0x100 : 0; }
static long p_mmap(struct file *f, struct vma *v) { struct pcm *p = f->priv; if (v->off || v->end - v->start > MAXB * 4) return -ENXIO; v->pfn = V2P_DIRECT(p->buf) >> 12; v->flags |= VMF_PFN; return 0; }
static void p_close(struct file *f) { struct pcm *p = f->priv; if (--p->users) return; halt(p, OPEN); }
static const struct fops pcm_f = { .poll = p_poll, .ioctl = p_ioctl, .mmap = p_mmap, .close = p_close };
static const struct fops tmr_f;
int snd_opened(struct file *f) { if (f->op == &tmr_f) f->priv = kzalloc(sizeof(struct tmr)); if (f->op != &pcm_f) return 0; struct pcm *p = f->priv; if (p->users) return -EBUSY; p->users++; p->state = OPEN; return 0; }

static long c_ioctl(struct file *f, u32 c, u64 a) {
    u32 w[96] = { 0 }, v; char *s = (char *)w; (void)f; if ((c >> 8 & 0xFF) != 'U') return -ENOTTY;
    switch (c & 0xFF) {
    case 0x00: v = 2 << 16 | 9; return PUT(a, v);
    case 0x01: strlcpy(s + 8, "Thunder", 16); strlcpy(s + 24, "thunder", 16); strlcpy(s + 40, card->name, 32); strlcpy(s + 72, card->name, 80); strlcpy(s + 168, card->name, 80); return copy_out(a, w, 376);
    case 0x10: if (copy_in(w, a, 80)) return -EFAULT; w[2] = w[3] = 0; return copy_out(a, w, 80);
    case 0x11: case 0x12: case 0x13: return -ENOENT;
    case 0x16: return GET(v, a) ? -EFAULT : PUT(a, v);
    case 0x20: case 0x40: case 0x43: v = 0xFFFFFFFF; return PUT(a, v);
    case 0x30: if (GET(v, a)) return -EFAULT; v = v == 0xFFFFFFFF ? 0 : 0xFFFFFFFF; return PUT(a, v);
    case 0x31: { u32 b[72]; if (copy_in(b, a, 16)) return -EFAULT; if (b[0] || b[2] > 1 || (b[2] && !card->cap_open)) return -ENOENT; int cap = (int)b[2]; info(b, cap); return copy_out(a, b, 288); }
    case 0x32: case 0xd0: return 0;
    case 0xd1: v = 0; return PUT(a, v);
    }
    return -ENOTTY;
}
static void t_off(struct tmr *t) { if (!t->p) return; for (struct tmr **q = &t->p->tm; *q; q = &(*q)->next) if (*q == t) { *q = t->next; break; } t->p = 0; }
static long t_ioctl(struct file *f, u32 c, u64 a) {
    struct tmr *t = f->priv; u32 w[64] = { 0 }, v; if ((c >> 8 & 0xFF) != 'T') return -ENOTTY;
    switch (c & 0xFF) {
    case 0x00: v = 2 << 16 | 8; return PUT(a, v);
    case 0x01: return copy_in(w, a, 20) ? -EFAULT : (w[0] = 0xFFFFFFFF, copy_out(a, w, 20));
    case 0x02: case 0xa4: if (GET(v, a)) return -EFAULT; t->tread = v != 0; return 0;
    case 0x10: if (copy_in(w, a, 20)) return -EFAULT; if (w[0] != 3 || w[2] || w[3]) return -ENODEV; t_off(t); t->p = &P[w[4] & 1]; t->next = t->p->tm; t->p->tm = t; t->ticks = 0; return 0;
    case 0x11: if (!t->p) return -EBADFD; w[0] = 1; strlcpy((char *)&w[2], "PCM", 64); strlcpy((char *)&w[18], "PCM period", 80); return copy_out(a, w, 232);
    case 0x12: return t->p ? 0 : -EBADFD;
    case 0x14: { if (!t->p) return -EBADFD; w[8] = t->ticks; return copy_out(a, w, 96); }
    case 0xa0: case 0xa2: if (!t->p) return -EBADFD; t->run = 1; t->ticks = 0; return 0;
    case 0xa1: case 0xa3: t->run = 0; return 0;
    }
    return -ENOTTY;
}
static long t_rd(struct file *f, struct uio *u, u64 *pos) {
    struct tmr *t = f->priv; (void)pos; u64 n = now_ns(); u32 sz = t->tread ? 32 : 8; if (u->left < sz) return -EINVAL;
    while (!t->ticks) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&t->q, FOREVER); if (r) return r; }
    u32 w[8] = { 20833 * (t->p ? t->p->per : 1), t->ticks }; if (t->tread) { w[0] = 1; w[1] = 0; *(u64 *)&w[2] = n / 1000000000; *(u64 *)&w[4] = n % 1000000000; w[6] = t->ticks; } t->ticks = 0; return uio_put(u, w, sz) == sz ? sz : -EFAULT;
}
static u32 t_poll(struct file *f, struct waitq **q) { struct tmr *t = f->priv; q[0] = &t->q; if (t->p) look(t->p); return t->ticks ? POLLIN | 0x40 : 0; }
static void t_close(struct file *f) { t_off(f->priv); kfree(f->priv); }
static const struct fops tmr_f = { .ioctl = t_ioctl, .read = t_rd, .poll = t_poll, .close = t_close };
static u32 c_poll(struct file *f, struct waitq **q) { static struct waitq never; (void)f; q[0] = &never; return 0; }
static const struct fops ctl_f = { .ioctl = c_ioctl, .poll = c_poll };

void snd_init(void) {
    card = hda_probe(); if (!card || !card->ring_open) { card = 0; return; }
    if (card->volume) card->volume(100);
    for (int i = 0; i < 2; i++) { P[i].cap = i; struct page *g = alloc_pages(ORD, 0); if (!g) return; P[i].buf = pg_va(g); memset(P[i].buf, 0, MAXB * 4); }
    dev_add("/dev/snd/controlC0", S_IFCHR | 0660, MKDEV(116, 0), &ctl_f, 0); dev_add("/dev/snd/timer", S_IFCHR | 0660, MKDEV(116, 33), &tmr_f, 0); dev_add("/dev/snd/pcmC0D0p", S_IFCHR | 0660, MKDEV(116, 16), &pcm_f, &P[0]);
    if (card->cap_open && card->cap_name && card->cap_name()) dev_add("/dev/snd/pcmC0D0c", S_IFCHR | 0660, MKDEV(116, 24), &pcm_f, &P[1]);
    sys_dev("/sys/devices/platform/thunder-snd/sound/card0", "sound", "card0", 0, 0, "E:SOUND_INITIALIZED=1\n"); sys_dev("/sys/devices/platform/thunder-snd/sound/card0/controlC0", "sound", "controlC0", MKDEV(116, 0), "snd/controlC0", "");
}
