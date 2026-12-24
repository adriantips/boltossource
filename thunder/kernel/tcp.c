// TCP. Two rings of bytes and a lot of bookkeeping about who has seen which of them.
#include "net.h"
enum { F_FIN = 1, F_SYN = 2, F_RST = 4, F_PSH = 8, F_ACK = 16 };
#define LT(a, b) ((i32)((a) - (b)) < 0)
#define LE(a, b) ((i32)((a) - (b)) <= 0)
#define MS 1000000ull
#define SEC 1000000000ull
#define BIG (4u << 20)                               // the most either ring grows to
static struct tcb *th[1024]; static int half;        // half: connections still shaking hands

static struct tcb **slot(u32 lip, u16 lp, u32 rip, u16 rp) { u32 h = (lip ^ rip * 31u ^ ((u32)lp << 16 | rp)) * 2654435761u; return &th[h >> 22]; }
struct tcb *tcb_find(u32 lip, u16 lp, u32 rip, u16 rp) { for (struct tcb *t = *slot(lip, lp, rip, rp); t; t = t->hn) if (t->lp == lp && t->rp == rp && t->lip == lip && t->rip == rip && t->box == g_box) return t; return 0; }
struct tcb *tcb_next(struct tcb *t) { int i = 0; if (t) { if (t->hn) return t->hn; i = (int)(slot(t->lip, t->lp, t->rip, t->rp) - th) + 1; } for (; i < 1024; i++) if (th[i]) return th[i]; return 0; }
int tcp_busy(u16 lp, u32 lip) { for (struct tcb *t = tcb_next(0); t; t = tcb_next(t)) if (t->lp == lp && t->box == g_box && (!lip || t->lip == lip)) return 1; return 0; }
static void tick(struct timer *x);
static struct tcb *tcb_new(u32 lip, u16 lp, u32 rip, u16 rp, const struct ipo *o) {
    struct tcb *t = kzalloc(sizeof *t); t->box = g_box; t->lip = lip; t->lp = lp; t->rip = rip; t->rp = rp; t->o = *o; t->o.df = 1; t->tm.fn = tick; t->rto = SEC; t->sst = ~0u; t->quick = 16; t->heard = now_ns();
    struct route *r = route(rip, o->only); t->mss = r ? MIN((u32)r->n->mtu - 40, 65495u) : 1460;
    t->rcap = 131072; t->rb = kmalloc(t->rcap); t->scap = 65536; t->sb = kmalloc(t->scap);
    t->una = t->nxt = t->max = krand(); for (int i = 7; i > 0 && !t->rs; i--) if (BIG >> i >= 32768) t->rs = (u8)i;
    struct tcb **q = slot(lip, lp, rip, rp); t->hn = *q; *q = t; return t;
}
static void tcb_free(struct tcb *t) {
    timer_del(&t->tm); struct tcb **q = slot(t->lip, t->lp, t->rip, t->rp); while (*q && *q != t) q = &(*q)->hn; if (*q) *q = t->hn;
    if (t->ls) half--; kfree(t->rb); kfree(t->sb); kfree(t);
}

// ---- rings
static void ring_in(u8 *r, u32 cap, u32 at, const u8 *s, u32 n) { at %= cap; u32 k = MIN(n, cap - at); memcpy(r + at, s, k); memcpy(r, s + k, n - k); }
static void ring_out(const u8 *r, u32 cap, u32 at, u8 *d, u32 n) { at %= cap; u32 k = MIN(n, cap - at); memcpy(d, r + at, k); memcpy(d + k, r, n - k); }
static void ring_grow(u8 **r, u32 *cap, u32 *off, u32 want) { u8 *b = kmalloc(want); if (!b) return; ring_out(*r, *cap, *off, b, *cap); kfree(*r); *r = b; *cap = want; *off = 0; }

// ---- timers. One per connection, set for whatever is due first
static void arm(struct tcb *t) {
    u64 w = FOREVER, *a[] = { &t->at_rx, &t->at_ack, &t->at_tlp, &t->at_push, &t->at_end, &t->at_keep };
    for (int i = 0; i < 6; i++) if (*a[i] && *a[i] < w) w = *a[i];
    if (w == FOREVER) timer_del(&t->tm); else if (!t->tm.cpu || t->tm.at != w) timer_add(&t->tm, w);
}
u32 tcp_room(struct tcb *t) { return t->st < ESTAB || t->finq || t->st == CLOSED ? 0 : t->scap >= BIG || t->sq < t->scap ? MAX(t->scap, t->sq) - t->sq : 0; }
static void wake_r(struct tcb *t) { if (t->s) wq_wake(&t->s->rq, POLLIN); }
static void wake_w(struct tcb *t) { if (t->s) wq_wake(&t->s->wq, POLLOUT); }

// ---- out
static u32 window(struct tcb *t) {      // how much more we can take. Tiny openings aren't worth mentioning, and a promise is never taken back
    u32 f = t->rcap - t->rq, had = LT(t->rnx, t->radv) ? t->radv - t->rnx : 0;
    if (f < MIN(t->rcap / 2, t->mss)) f = 0;
    return MAX(f, had);
}
static int seg(struct tcb *t, u32 seq, u32 n, int fl) {
    static u8 fr[ROOM + 128 + 65536]; u8 *h = fr + ROOM, *o = h + 20; u64 now = now_ns();
    if (fl & F_SYN) {
        *o++ = 2; *o++ = 4; p16(o, (u16)MIN(t->mss, 65495u)); o += 2;
        if (t->sackok) { *o++ = 4; *o++ = 2; } else { *o++ = 1; *o++ = 1; }
        if (t->tsok) { *o++ = 8; *o++ = 10; p32(o, (u32)(now / MS)); p32(o + 4, t->tsr); o += 8; } else { *o++ = 1; *o++ = 1; }
        if (t->wsok) { *o++ = 1; *o++ = 3; *o++ = 3; *o++ = t->rs; }
    } else {
        if (t->tsok) { *o++ = 1; *o++ = 1; *o++ = 8; *o++ = 10; p32(o, (u32)(now / MS)); p32(o + 4, t->tsr); o += 8; }
        if (t->sackok && t->noo && !n && !(fl & F_RST)) {      // the newest piece first, then the others
            int k = MIN(t->noo, t->tsok ? 3 : 4), first = 0; for (int i = 0; i < t->noo; i++) if (t->oo[i].a == t->ood) first = i;
            *o++ = 1; *o++ = 1; *o++ = 5; *o++ = (u8)(2 + 8 * k); for (int i = 0, j = first; i < k; i++, j = (j + 1) % t->noo) { p32(o, t->oo[j].a); p32(o + 4, t->oo[j].b); o += 8; }
        }
    }
    while ((o - h) & 3) *o++ = 1;
    u32 hl = (u32)(o - h), w = window(t), w2 = fl & F_SYN ? MIN(w, 65535u) : MIN(w >> t->rs, 65535u);
    if (n) ring_out(t->sb, t->scap, t->soff + (seq - t->una), o, n);
    p16(h, t->lp); p16(h + 2, t->rp); p32(h + 4, seq); p32(h + 8, fl & F_ACK ? t->rnx : 0); h[12] = (u8)(hl << 2); h[13] = (u8)fl; p16(h + 14, (u16)w2); h[16] = h[17] = h[18] = h[19] = 0;
    u16 c = fold(sum(pseudo(t->lip, t->rip, 6, hl + n), h, hl + n)); memcpy(h + 16, &c, 2);
    if (fl & F_ACK) { u32 e = t->rnx + (fl & F_SYN ? w2 : w2 << t->rs); if (LT(t->radv, e) || !t->radv) t->radv = e; t->nack = 0; t->at_ack = 0; }
    g_box = t->box; long e = ip_out(t->lip, t->rip, 6, h, hl + n, &t->o);
    if (e == -EMSGSIZE && t->mss > 576) { struct route *r = route(t->rip, t->o.only); if (r) t->mss = MIN(t->mss, (u32)r->n->mtu - 52); }
    return e < 0 ? (int)e : 0;
}
static void ack(struct tcb *t) { seg(t, t->nxt, 0, F_ACK); }
static void refuse(u32 lip, u16 lp, u32 rip, u16 rp, u32 seq, u32 ak, int fl) {      // to someone who has no connection here
    u8 b[ROOM + 20], *h = b + ROOM; memset(h, 0, 20); p16(h, lp); p16(h + 2, rp); p32(h + 4, seq); p32(h + 8, ak); h[12] = 0x50; h[13] = (u8)(F_RST | fl); u16 c = fold(sum(pseudo(lip, rip, 6, 20), h, 20)); memcpy(h + 16, &c, 2); ip_out(lip, rip, 6, h, 20, 0);
}

// Bytes on the wire. Those we think are lost and haven't sent again don't count.
static u32 top(struct tcb *t) { return t->nsk ? t->sk[t->nsk - 1].b : t->una; }
static u32 flight(struct tcb *t) {
    if (!t->sackok) return t->max == t->una ? 0 : (t->nxt - t->una) - MIN((u32)t->dup * t->mss, t->nxt - t->una);
    u32 f = 0, a = t->una, hi = top(t);
    for (int i = 0; i <= t->nsk; i++) {
        u32 b = i < t->nsk ? t->sk[i].a : t->nxt; if (LT(a, b)) { f += b - a; if (t->rec) { u32 x = LT(a, t->rxt) ? t->rxt : a, y = LT(b, hi) ? b : hi; if (LT(x, y)) f -= y - x; } }
        if (i < t->nsk) a = t->sk[i].b;
    }
    return f;
}
static u32 hole(struct tcb *t, u32 *at) {      // the next thing to send again, or 0
    u32 a = LT(t->rxt, t->una) ? t->una : t->rxt, hi = t->sackok ? top(t) : t->una + 1;
    for (int i = 0; i < t->nsk; i++) if (LE(t->sk[i].a, a) && LT(a, t->sk[i].b)) a = t->sk[i].b;
    if (!LT(a, hi) || (!t->sackok && a != t->una)) return 0;
    u32 e = t->max; for (int i = 0; i < t->nsk; i++) if (LT(a, t->sk[i].a)) { e = t->sk[i].a; break; }
    *at = a; return MIN(e - a, t->mss);
}
static u32 eff(struct tcb *t) { return t->mss - (t->tsok ? 12 : 0); }
void tcp_push(struct tcb *t) {
    if (t->st < ESTAB || t->st == FIN2 || t->st == TIME_WAIT) return;
    u32 m = eff(t); int e = 0; u64 now = now_ns(); int any = 0;
    for (int k = 0; k < 4096; k++) {
        u32 f = flight(t), end = t->una + t->sq, at, n;
        if (t->rec && f < t->cw && (n = hole(t, &at))) {
            n = MIN(n, m); u32 dn = LT(at, end) ? MIN(n, end - at) : 0; int fin = t->finq && at + n == end + 1 && at + dn == end;
            if ((e = seg(t, at, dn, F_ACK | (fin ? F_FIN : 0)))) break;
            t->rxt = at + MAX(dn + (u32)fin, 1u); t->rtat = 0; any = 1; continue;
        }
        if (LT(t->nxt, end)) {
            i32 w = (i32)(t->una + t->wnd - t->nxt); n = MIN(end - t->nxt, m); int whole = n == m;
            if (w <= 0) break;
            if (n > (u32)w) { n = (u32)w; whole = 0; if (f && n < t->wmax / 2) break; }
            if (f && f + n > t->cw) break;
            if (!whole && n == end - t->nxt && !t->finq && LE(t->max, t->nxt)) { if (f && !(t->s && t->s->nodelay)) break; if (t->s && t->s->cork && n < m) { if (!t->at_push) t->at_push = now + 200 * MS; if (t->at_push > now) break; } }
            if ((e = seg(t, t->nxt, n, F_ACK | (t->nxt + n == end ? F_PSH | (t->finq ? F_FIN : 0) : 0)))) break;
            int fin = t->finq && t->nxt + n == end; if (!t->rtat && LE(t->max, t->nxt)) { t->rtat = now; t->rtseq = t->nxt + n; }
            t->nxt += n + (u32)fin; if (LT(t->max, t->nxt)) t->max = t->nxt; any = 1; continue;
        }
        if (t->finq && t->nxt == end) { if ((e = seg(t, t->nxt, 0, F_ACK | F_FIN))) break; t->nxt++; if (LT(t->max, t->nxt)) t->max = t->nxt; any = 1; }
        break;
    }
    if (e == -ENOBUFS) t->at_push = now + MS; else if (t->at_push && t->at_push <= now) t->at_push = 0;
    if (t->max != t->una) { if (!t->at_rx || any) t->at_rx = now + (t->rto << MIN(t->back, 8)); if (any && !t->rec && !t->back) t->at_tlp = now + MAX(t->srtt * 2, 10 * MS) + (t->nxt - t->una <= m ? 50 * MS : 0); }
    else if (t->sq && !t->wnd && !t->at_rx) t->at_rx = now + (t->rto << MIN(t->probes, 8));      // shut window: knock now and then
    arm(t);
}

// ---- how fast. CUBIC: back to where it went wrong quickly, hover there, then look for more.
static u32 cbrt(u64 v) { u64 r = 0; for (int b = 20; b >= 0; b--) { u64 n = r | 1ull << b; if (n * n * n <= v) r = n; } return (u32)r; }
static void slower(struct tcb *t) {
    u32 w = MAX(t->cw / t->mss, 2u); t->wm = w < t->wm ? w * 17 / 20 : w; t->sst = MAX((u32)((u64)t->cw * 7 / 10), 2 * t->mss); t->wt = 0;
}
static void faster(struct tcb *t, u32 n) {
    if (t->cw < t->sst) { t->cw += MIN(n, 2 * t->mss); return; }
    u64 now = now_ns(); if (!t->wt) { t->wt = now; u32 w = t->cw / t->mss; if (t->wm < w) t->wm = w; t->wk = cbrt((u64)(t->wm - w) * 2500000000ull); }      // ms until we're back up there
    i64 d = (i64)((now - t->wt + t->srtt) / MS) - t->wk; d = MIN(MAX(d, -100000), 100000); i64 want = ((i64)t->wm + d * d * d / 2500000000ll) * t->mss;
    i64 step = want > (i64)t->cw ? MIN((want - (i64)t->cw) * (i64)n / (i64)t->cw, (i64)n / 2 + 1) : 0, reno = (i64)t->mss * (i64)n / (i64)t->cw * 5 / 9; t->cw += (u32)MAX(step, reno); if (t->cw > 2 * BIG) t->cw = 2 * BIG;
}
static void rtt(struct tcb *t, u64 r) { if (!t->srtt) { t->srtt = r; t->rvar = r / 2; } else { u64 d = r > t->srtt ? r - t->srtt : t->srtt - r; t->rvar = (t->rvar * 3 + d) / 4; t->srtt = (t->srtt * 7 + r) / 8; } t->rto = MIN(MAX(t->srtt + MAX(t->rvar * 4, MS), 200 * MS), 60 * SEC); }

// ---- the end
static void over(struct tcb *t, int err) {      // no more connection. The socket, if any, keeps what was already read
    struct isock *s = t->s; if (t->ls) { half--; t->ls = 0; }
    t->st = CLOSED; t->at_rx = t->at_ack = t->at_tlp = t->at_push = t->at_end = t->at_keep = 0; timer_del(&t->tm);
    struct tcb **q = slot(t->lip, t->lp, t->rip, t->rp); while (*q && *q != t) q = &(*q)->hn; if (*q) *q = t->hn;
    if (!s) { kfree(t->rb); kfree(t->sb); kfree(t); return; }
    if (err) { s->err = err; if (err == -ECONNRESET) t->rq = 0; } t->eof = 1; s->conn = 0; wake_r(t); wake_w(t);
}
static void linger(struct tcb *t) { if (t->s) { t->eof = 1; wake_r(t); } t->st = TIME_WAIT; t->at_rx = t->at_tlp = t->at_push = t->at_keep = 0; t->at_end = now_ns() + 30 * SEC; arm(t); }
static void tick(struct timer *x) {
    struct tcb *t = container_of(x, struct tcb, tm); u64 now = now_ns(); g_box = t->box;
    if (t->at_end && now >= t->at_end) { over(t, 0); return; }
    if (t->at_ack && now >= t->at_ack) ack(t);
    if (t->at_tlp && now >= t->at_tlp) {      // the last few got no answer. Poke with the very last one, the reply says what's missing
        t->at_tlp = 0; if (t->max != t->una && !t->rec && t->st >= ESTAB) { u32 end = t->una + t->sq, n = MIN(eff(t), t->sq), e = LT(end, t->nxt) ? end : t->nxt; n = MIN(n, e - t->una); t->rtat = 0; if (n) seg(t, e - n, n, F_ACK | F_PSH); t->at_rx = now + t->rto; }
    }
    if (t->at_rx && now >= t->at_rx) {
        t->at_rx = 0; u32 lim = t->st < ESTAB ? 6 : 14;
        if (t->max != t->una) {
            u64 mx = t->s && t->s->usertmo ? (u64)t->s->usertmo * MS : 0;
            if (t->back++ >= (int)lim || (mx && now - t->heard > mx)) { over(t, -ETIMEDOUT); return; }
            if (t->st == SYN_SENT || t->st == SYN_RCVD) { seg(t, t->una, 0, F_SYN | (t->st == SYN_RCVD ? F_ACK : 0)); t->at_rx = now + (t->rto << MIN(t->back, 6)); }
            else { if (t->back == 1) { slower(t); } t->cw = t->mss; t->rec = t->dup = t->nsk = 0; t->nxt = t->una; t->rtat = 0; tcp_push(t); if (!t->at_rx) t->at_rx = now + (t->rto << MIN(t->back, 8)); }
        } else if (t->sq && !t->wnd) { if (t->probes++ > 14) { over(t, -ETIMEDOUT); return; } seg(t, t->una - 1, 0, F_ACK); t->at_rx = now + MIN(t->rto << MIN(t->probes, 8), 60 * SEC); }
    }
    if (t->at_push && now >= t->at_push) { struct isock *s = t->s; int c = s ? s->cork : 0; if (s) s->cork = 0; tcp_push(t); if (s) s->cork = c; }
    if (t->at_keep && now >= t->at_keep) {
        struct isock *s = t->s; u64 idle = s && s->keep ? (u64)s->kidle * SEC : 0; t->at_keep = 0;
        if (idle) { if (now - t->heard < idle) t->at_keep = t->heard + idle; else { if (now - t->heard > idle + (u64)s->kintv * s->kcnt * SEC) { over(t, -ETIMEDOUT); return; } seg(t, t->una - 1, 0, F_ACK); t->at_keep = now + (u64)s->kintv * SEC; } }
    }
    arm(t);
}

// ---- in
struct opt { u32 ts, te; int hasts, mss, ws, sackok, nb; struct rng b[4]; };
static void opts(const u8 *h, u32 hl, struct opt *o) {
    memset(o, 0, sizeof *o); o->ws = -1;
    for (u32 i = 20; i < hl && h[i];) {
        if (h[i] == 1) { i++; continue; } if (i + 2 > hl) break; u32 n = h[i + 1]; const u8 *v = h + i + 2; if (n < 2 || i + n > hl) break;
        if (h[i] == 2 && n == 4) o->mss = g16(v); if (h[i] == 3 && n == 3) o->ws = MIN(v[0], 14); if (h[i] == 4 && n == 2) o->sackok = 1; if (h[i] == 8 && n == 10) { o->hasts = 1; o->ts = g32(v); o->te = g32(v + 4); }
        if (h[i] == 5) for (u32 k = 0; k + 8 <= n - 2 && o->nb < 4; k += 8) o->b[o->nb++] = (struct rng){ g32(v + k), g32(v + k + 4) };
        i += n;
    }
}
static int insert(struct rng *r, int *n, int cap, u32 a, u32 b) {      // keeps them sorted and apart. 0: no room
    int i = 0, j; while (i < *n && LT(r[i].b, a)) i++;
    for (j = i; j < *n && LE(r[j].a, b); j++) { if (LT(r[j].a, a)) a = r[j].a; if (LT(b, r[j].b)) b = r[j].b; }
    if (j == i) { if (*n == cap) return 0; for (int k = *n; k > i; k--) r[k] = r[k - 1]; ++*n; } else { int d = j - i - 1; for (int k = i + 1; k + d < *n; k++) r[k] = r[k + d]; *n -= d; }
    r[i] = (struct rng){ a, b }; return 1;
}
static void agree(struct tcb *t, struct opt *o, u32 w) {      // what both ends can do, from their SYN
    t->mss = MIN(t->mss, o->mss ? MAX((u32)o->mss, 64u) : 536u); t->sackok = t->sackok && o->sackok; t->tsok = t->tsok && o->hasts; if (o->hasts) t->tsr = o->ts;
    t->wsok = t->wsok && o->ws >= 0; if (t->wsok) t->ss = (u8)o->ws; else { t->rs = 0; t->ss = 0; } t->wnd = t->wmax = w; t->cw = 10 * t->mss;
}
static void took(struct tcb *t, u32 seq, u32 ak, u32 w, u32 len, struct opt *o, int fl) {      // they've seen everything up to ak
    u64 now = now_ns(); int news = 0; u32 m = eff(t);
    if (t->sackok) for (int i = 0; i < o->nb; i++) { u32 a = o->b[i].a, b = o->b[i].b; if (LT(a, b) && LT(t->una, b) && LE(b, t->max) && LE(ak, a)) { u32 was = 0, is = 0; for (int k = 0; k < t->nsk; k++) was += t->sk[k].b - t->sk[k].a; insert(t->sk, &t->nsk, 32, a, b); for (int k = 0; k < t->nsk; k++) is += t->sk[k].b - t->sk[k].a; news |= is != was; } }
    if (LT(t->una, ak)) {
        u32 d = ak - t->una, b = MIN(d, t->sq); int limited = flight(t) + t->mss * 2 >= t->cw || t->cw < t->sst;
        t->soff = (t->soff + b) % t->scap; t->sq -= b; t->una = ak; if (LT(t->nxt, ak)) t->nxt = ak; t->back = t->dup = 0;
        while (t->nsk && LE(t->sk[0].b, ak)) { for (int i = 1; i < t->nsk; i++) t->sk[i - 1] = t->sk[i]; t->nsk--; } if (t->nsk && LT(t->sk[0].a, ak)) t->sk[0].a = ak;
        if (t->rtat && LE(t->rtseq, ak)) { rtt(t, now - t->rtat); t->rtat = 0; }
        if (t->rec) { if (LE(t->recover, ak)) { t->rec = 0; t->cw = MAX(t->sst, 2 * t->mss); } else if (!t->sackok) t->rxt = ak; } else if (limited) faster(t, b);
        t->at_rx = t->max == t->una ? 0 : now + t->rto; t->at_tlp = t->max == t->una || t->rec ? 0 : now + MAX(t->srtt * 2, 10 * MS) + (t->nxt - t->una <= m ? 50 * MS : 0);
        if (t->s && t->sq * 3 <= t->scap * 2) wake_w(t);
        if (t->finq && !t->sq && ak == t->max && d > b) {      // our FIN too
            if (t->st == FIN1) { t->st = FIN2; if (!t->s) t->at_end = now + 60 * SEC; } else if (t->st == CLOSING) { linger(t); return; } else if (t->st == LAST_ACK) { over(t, 0); return; }
        }
    } else if (ak == t->una && t->max != t->una && !len && !(fl & (F_SYN | F_FIN)) && (news || (!t->sackok && w == t->wnd))) t->dup++;
    if (LT(t->wl1, seq) || (t->wl1 == seq && LE(t->wl2, ak))) { if (w && !t->wnd) { t->probes = 0; t->at_rx = 0; } t->wnd = w; t->wl1 = seq; t->wl2 = ak; t->wmax = MAX(t->wmax, w); } if (t->probes > 1) t->probes = 1;
    if (!t->rec && t->max != t->una && !t->back) {
        u32 s = 0; for (int i = 0; i < t->nsk; i++) s += t->sk[i].b - t->sk[i].a;
        if (t->dup >= 3 || s >= 3 * m || (t->nsk && t->dup && t->nxt - t->una <= 4 * m && top(t) == t->max)) { t->recover = t->max; slower(t); t->cw = t->sst; t->rec = 1; t->rxt = t->una; t->at_tlp = 0; }
    }
}
static void hello(struct isock *l, struct nif *n, u32 src, u32 dst, u16 sp, u16 dp, u32 seq, u32 w, struct opt *o) {      // a SYN for a listener
    (void)n; if (l->npend > l->backlog || half >= 1024) return;
    struct tcb *t = tcb_new(dst, dp, src, sp, &l->o); t->ls = l; half++; t->st = SYN_RCVD; t->rnx = t->radv = seq + 1; t->sackok = t->tsok = t->wsok = 1; agree(t, o, w); t->wl1 = seq; t->wl2 = t->una;
    seg(t, t->una, 0, F_SYN | F_ACK); t->nxt = t->max = t->una + 1; t->rtat = now_ns(); t->rtseq = t->nxt; t->at_rx = t->rtat + t->rto; arm(t);
}
static int welcome(struct tcb *t) {      // handshake done: it's a socket now
    struct isock *l = t->ls, *s, **q; if (l->npend > l->backlog) return 0;
    s = isock_new(1, 6); s->t = t; t->s = s; t->ls = 0; half--; s->lip = t->lip; s->lp = t->lp; s->rip = t->rip; s->rp = t->rp; s->conn = s->bound = 1; s->o = l->o; s->nodelay = l->nodelay; s->keep = l->keep; s->kidle = l->kidle; s->kintv = l->kintv; s->kcnt = l->kcnt; s->usertmo = l->usertmo;
    if (s->keep) t->at_keep = now_ns() + (u64)s->kidle * SEC;
    for (q = &l->pend; *q; q = &(*q)->pnext) { } *q = s; l->npend++; wq_wake(&l->rq, POLLIN); return 1;
}
void tcp_in(struct nif *n, u32 src, u32 dst, u8 *h, u32 len) {
    if (len < 20 || !is_ours(dst) || (!n->lo && IS_LO(dst)) || fold(sum(pseudo(src, dst, 6, len), h, len))) return;
    u32 hl = (h[12] >> 4) * 4u, seq = g32(h + 4), ak = g32(h + 8), w = g16(h + 14); u16 sp = g16(h), dp = g16(h + 2); int fl = h[13]; if (hl < 20 || hl > len) return;
    u8 *d = h + hl; len -= hl; struct opt o; opts(h, hl, &o); u64 now = now_ns();
    struct tcb *t = tcb_find(dst, dp, src, sp);
    if (t && t->st == TIME_WAIT && (fl & (F_SYN | F_ACK)) == F_SYN && LT(t->rnx, seq)) { over(t, 0); t = 0; }      // same two ports, new conversation
    if (!t) {
        struct isock *l = fl & (F_ACK | F_RST) ? 0 : port_find(1, dst, dp, src, sp);
        if (l && (fl & F_SYN)) { hello(l, n, src, dst, sp, dp, seq, w, &o); return; }
        if (!(fl & F_RST)) { if (fl & F_ACK) refuse(dst, dp, src, sp, ak, 0, 0); else refuse(dst, dp, src, sp, 0, seq + len + !!(fl & F_SYN) + !!(fl & F_FIN), F_ACK); }
        return;
    }
    t->heard = now;
    if (t->st == SYN_SENT) {
        if ((fl & F_ACK) && ak != t->una + 1) { if (!(fl & F_RST)) refuse(dst, dp, src, sp, ak, 0, 0); return; }
        if (fl & F_RST) { if (fl & F_ACK) over(t, -ECONNREFUSED); return; }
        if (!(fl & F_SYN)) return;
        agree(t, &o, w); t->rnx = t->radv = seq + 1; t->wl1 = seq; t->wl2 = ak;
        if (!(fl & F_ACK)) { t->st = SYN_RCVD; seg(t, t->una, 0, F_SYN | F_ACK); return; }      // both called at once
        t->una = t->nxt = t->max = ak; t->st = ESTAB; t->back = 0; t->at_rx = 0; if (t->rtat) rtt(t, now - t->rtat); t->rtat = 0; if (t->s) { t->s->conn = 1; if (t->s->keep) t->at_keep = now + (u64)t->s->kidle * SEC; } ack(t); wake_w(t); arm(t); return;
    }
    // Is it ours to look at? Old, from the wrong life, or past the window: say where we are and drop it.
    if (t->tsok && o.hasts && (i32)(o.ts - t->tsr) < 0 && !(fl & F_RST)) { ack(t); arm(t); return; }
    u32 win = window(t), end = seq + len + !!(fl & F_FIN);
    if (LT(t->rnx + win, seq) || (LT(end, t->rnx) || (end == t->rnx && seq != end))) { if (!(fl & F_RST)) { ack(t); if (t->st == TIME_WAIT) t->at_end = now + 30 * SEC; arm(t); } if (!(fl & F_ACK) || LT(t->rnx + win, seq) || (fl & F_RST)) return; len = 0; fl &= ~(F_FIN | F_SYN); seq = t->rnx; }
    if (fl & F_RST) { if (seq == t->rnx) { struct tcb *x = t; int e = t->st == SYN_RCVD && !t->ls ? -ECONNREFUSED : t->st == CLOSE_WAIT ? -EPIPE : -ECONNRESET; over(x, t->st == TIME_WAIT ? 0 : e); } else ack(t); return; }
    if (fl & F_SYN) { if (t->st == SYN_RCVD && seq + 1 == t->rnx) seg(t, t->una, 0, F_SYN | F_ACK); else ack(t); return; }
    if (!(fl & F_ACK)) return;
    if (o.hasts && LE(seq, t->rnx) && (i32)(o.ts - t->tsr) >= 0) t->tsr = o.ts;
    if (t->st == SYN_RCVD) {
        if (ak != t->una + 1) { refuse(dst, dp, src, sp, ak, 0, 0); return; }
        if (t->ls && !welcome(t)) return;                     // no room for more guests. They'll knock again
        t->una = t->nxt = t->max = ak; t->st = ESTAB; t->back = 0; t->at_rx = 0; if (t->rtat) rtt(t, now - t->rtat); t->rtat = 0; t->wnd = t->wmax = w << t->ss; t->wl1 = seq; t->wl2 = ak; if (t->s) { t->s->conn = 1; wake_w(t); }
    }
    if (LT(t->max, ak)) { ack(t); arm(t); return; }           // for bytes we never sent
    int st0 = t->st; struct isock *s0 = t->s; took(t, seq, ak, w << t->ss, len, &o, fl);
    if (st0 == LAST_ACK && tcb_find(dst, dp, src, sp) != t) return; (void)s0;
    if (t->st == TIME_WAIT) { if (fl & F_FIN) { ack(t); t->at_end = now + 30 * SEC; } arm(t); return; }
    if (LT(seq, t->rnx)) { u32 c = t->rnx - seq; c = MIN(c, len); d += c; len -= c; seq += c; }
    int now_ack = 0, got = 0, cut = 0;
    if (LT(t->rnx + win, seq + len)) { len = t->rnx + win - seq; fl &= ~F_FIN; cut = 1; }
    if ((len || (fl & F_FIN)) && (t->st == ESTAB || t->st == FIN1 || t->st == FIN2)) {
        if (len && !t->s) { refuse(dst, dp, src, sp, t->nxt, 0, 0); over(t, 0); return; }                        // the program is gone, nobody will read this
        if (fl & F_FIN) { t->hasfin = 1; t->finat = seq + len; }
        if (len) {
            u32 off = seq - t->rnx; int keep = seq == t->rnx || insert(t->oo, &t->noo, 16, seq, seq + len);
            if (keep) ring_in(t->rb, t->rcap, t->roff + t->rq + off, d, len);
            if (seq == t->rnx) { u32 e = seq + len; if (t->noo) now_ack = 1; while (t->noo && LE(t->oo[0].a, e)) { if (LT(e, t->oo[0].b)) e = t->oo[0].b; for (int i = 1; i < t->noo; i++) t->oo[i - 1] = t->oo[i]; t->noo--; } t->rq += e - t->rnx; t->acked += e - t->rnx; t->rnx = e; got = 1; t->nack += len >= eff(t) ? 1 : 0; }
            else { now_ack = 1; for (int i = 0; i < t->noo; i++) if (LE(t->oo[i].a, seq) && LT(seq, t->oo[i].b)) t->ood = t->oo[i].a; }
        }
        if (t->hasfin && t->rnx == t->finat && !t->eof) {
            t->rnx++; t->eof = 1; got = now_ack = 1;
            if (t->st == ESTAB) t->st = CLOSE_WAIT; else if (t->st == FIN1) t->st = CLOSING; else { ack(t); linger(t); return; }
        }
        if (got) wake_r(t);
    }
    if (len && (now_ack || t->nack >= 2 || t->quick > 0)) { if (t->quick > 0) t->quick--; now_ack = 1; } else if (len && !now_ack && !t->at_ack) t->at_ack = now + 40 * MS;
    u32 was = t->nxt; tcp_push(t);
    if (cut || (now_ack && (t->nxt == was || t->noo))) ack(t);
    arm(t);
}
void tcp_err(u32 dst, u16 dp, u32 src, u16 sp, u32 seq, int err, u32 mtu) {
    struct tcb *t = tcb_find(src, sp, dst, dp); if (!t || LT(seq, t->una) || LT(t->max, seq)) return;
    if (mtu) { u32 m = mtu - 40; if (m < t->mss) { t->mss = m; t->nxt = t->una; t->nsk = t->rec = 0; tcp_push(t); } return; }
    if (t->st == SYN_SENT) over(t, err);                      // later on it's only a hint, the timers decide
}

// ---- for the sockets
long tcp_connect(struct isock *s, u32 src, u32 dst, u16 port) {
    struct route *r = route(dst, s->o.only); if (!r) return -ENETUNREACH; if (IS_MC(dst) || dst == ~0u) return -ENETUNREACH;
    if (!src) src = r->src ? r->src : r->n->ip; if (tcb_find(src, s->lp, dst, port)) return -EADDRINUSE;
    struct tcb *t = tcb_new(src, s->lp, dst, port, &s->o); t->s = s; s->t = t; s->lip = src; t->sackok = t->tsok = t->wsok = 1; t->st = SYN_SENT;
    long e = seg(t, t->una, 0, F_SYN); if (e && e != -ENOBUFS) { t->s = 0; s->t = 0; tcb_free(t); return e; }
    t->nxt = t->max = t->una + 1; t->rtat = now_ns(); t->rtseq = t->nxt; t->at_rx = t->rtat + t->rto; arm(t); return 0;
}
static long wait_on(struct waitq *q, u64 dl) { int r = sleep_on(q, dl); return r == -ETIMEDOUT ? -EAGAIN : r; }
long tcp_send(struct isock *s, struct msg *m, int nb) {
    long done = 0, r; u64 dl = s->sto ? now_ns() + s->sto : FOREVER;
    while (m->u.left) {
        struct tcb *t = s->t; if (s->err) { if (done) return done; int e = s->err; s->err = 0; return e; } if (!t || t->st == CLOSED || (s->shut & 2)) return done ? done : -EPIPE;
        if (t->swr) { sleep_hard(&s->wq); continue; }         // another thread is halfway through its own
        if (t->sq == t->scap && t->scap < BIG && t->cw > t->scap / 2) ring_grow(&t->sb, &t->scap, &t->soff, t->scap * 2);
        u32 room = t->scap - t->sq;
        if (!room || (room < t->scap / 4 && t->sq && m->u.left > room && nb == 0)) { tcp_push(t); lo_run(); if (t->scap - t->sq > room) continue; if (!room || !nb) { if (nb) return done ? done : -EAGAIN; if ((r = wait_on(&s->wq, dl))) return done ? done : r; continue; } }
        u32 at = (t->soff + t->sq) % t->scap, n = (u32)MIN((u64)MIN(room, t->scap - at), m->u.left); n = MIN(n, 131072u); int open = !m->u.kern && n >= 2048;
        t->swr = 1; u32 q0 = t->una + t->sq; if (open) bkl_unlock(); r = uio_get(&m->u, t->sb + at, n); if (open) bkl_lock(); t->swr = 0; wq_wake(&s->wq, POLLOUT); (void)q0;
        if (r <= 0) return done ? done : -EFAULT;
        if (t->st == CLOSED || t->finq) continue;
        t->sq += (u32)r; done += r; int c = s->cork; if (m->u.left || (m->flags & 0x8000)) s->cork = 1; tcp_push(t); s->cork = c;
        if ((u32)r < n) return done;
    }
    lo_run(); return done;
}
long tcp_recv(struct isock *s, struct msg *m, int nb) {
    long done = 0, r; u64 dl = s->rto ? now_ns() + s->rto : FOREVER; int peek = m->flags & 2, all = m->flags & 0x100; u32 skip = 0;
    for (;;) {
        struct tcb *t = s->t; if (!t) return s->err ? (r = s->err, s->err = 0, r) : -ENOTCONN;
        if (t->rrd) { sleep_hard(&s->rq); continue; }
        u32 have = t->rq - MIN(skip, t->rq);
        if (have && m->u.left) {
            u32 at = (t->roff + skip) % t->rcap, n = (u32)MIN((u64)MIN(have, t->rcap - at), m->u.left); int open = !m->u.kern && n >= 2048;
            t->rrd = 1; if (open) bkl_unlock(); r = uio_put(&m->u, t->rb + at, n); if (open) bkl_lock(); t->rrd = 0; if (s->rq.head) wq_wake(&s->rq, POLLIN);
            if (r <= 0) return done ? done : -EFAULT;
            done += r; if (peek) { skip += (u32)r; continue; }
            if (t->rq < (u32)r) return done;                  // reset while we were copying
            t->roff = (t->roff + (u32)r) % t->rcap; t->rq -= (u32)r; t->dr_n += (u32)r;
            // Reading faster than the window opens? Then the window is what's slow.
            u64 now = now_ns(); if (now - t->dr_at > MAX(t->srtt, MS)) { if (t->dr_n * 2 > t->rcap && t->rcap < BIG && (t->rs || t->rcap < 65536)) ring_grow(&t->rb, &t->rcap, &t->roff, t->rcap * 2); t->dr_at = now; t->dr_n = 0; }
            continue;
        }
        if (done && !peek && t->st != CLOSED && t->st != TIME_WAIT && !t->eof) { u32 f = t->rcap - t->rq, had = t->radv - t->rnx; if (f > had && f - had >= MIN(t->rcap / 2, 2 * t->mss)) { ack(t); arm(t); } }
        if (!m->u.left || (done && (!all || peek))) break;
        if (s->err) { if (done) break; r = s->err; s->err = 0; return r; }
        if (t->eof || (s->shut & 1)) break;
        if (nb) { if (done) break; return -EAGAIN; }
        lo_run(); if (t->rq > skip || t->eof) continue;
        if ((r = wait_on(&s->rq, dl))) { if (done) break; return r; }
    }
    lo_run(); return done;
}
void tcp_shut(struct isock *s) { struct tcb *t = s->t; if (!t || t->finq || t->st < SYN_RCVD || t->st == CLOSED) return; t->finq = 1; if (t->st == ESTAB || t->st == SYN_RCVD) t->st = FIN1; else if (t->st == CLOSE_WAIT) t->st = LAST_ACK; tcp_push(t); }
void tcp_close(struct isock *s) {
    struct tcb *t = s->t; if (!t) return; s->t = 0;
    if (t->st == CLOSED) { timer_del(&t->tm); kfree(t->rb); kfree(t->sb); kfree(t); return; }
    t->s = 0; if (t->st == SYN_SENT) { tcb_free(t); return; }
    if (t->st == TIME_WAIT) { kfree(t->rb); kfree(t->sb); t->rb = t->sb = 0; return; }
    if ((t->rq && !t->eof) || s->linger == 1) { refuse(t->lip, t->lp, t->rip, t->rp, t->nxt, t->rnx, F_ACK); tcb_free(t); return; }      // they should know it wasn't read
    if (!t->finq) { t->finq = 1; if (t->st == CLOSE_WAIT) t->st = LAST_ACK; else t->st = FIN1; }
    t->at_end = now_ns() + (t->st == FIN2 ? 60 : 120) * SEC; t->at_keep = 0; tcp_push(t);
}
void tcp_unlisten(struct isock *l) { for (int i = 0; i < 1024; i++) for (struct tcb *t = th[i], *n; t; t = n) { n = t->hn; if (t->ls == l) { refuse(t->lip, t->lp, t->rip, t->rp, t->nxt, t->rnx, F_ACK); tcb_free(t); } } }
void tcp_opts(struct isock *s) { struct tcb *t = s->t; if (!t || t->st < ESTAB) return; t->at_keep = s->keep ? now_ns() + (u64)s->kidle * SEC : 0; if (!s->cork && t->at_push) t->at_push = 0; tcp_push(t); arm(t); }
