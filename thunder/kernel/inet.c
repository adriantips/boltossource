// Internet sockets, and netlink for those who want to know about the network rather than use it.
#define netif boltnif
#include "netif.h"
#undef netif
#undef ETH_ALEN
#include "net.h"
#define TSEC 1000000000ull

// ---- ports. Sockets that own one hang off it here
static struct isock *ports[1024];
static struct isock **pslot(int type, u16 p) { return &ports[(p ^ (type == 1 ? 512 : 0)) & 1023]; }
static void port_put(struct isock *s) { struct isock **q = pslot(s->s.type, s->lp); s->hn = *q; *q = s; s->bound = 1; }
static void port_cut(struct isock *s) { struct isock **q = pslot(s->s.type, s->lp); while (*q && *q != s) q = &(*q)->hn; if (*q) *q = s->hn; }
struct isock *port_find(int type, u32 dst, u16 port, u32 src, u16 sp) {
    struct isock *b = 0; int best = -1, same = 0;
    for (struct isock *s = *pslot(type, port); s; s = s->hn) {
        if (s->lp != port || s->s.type != type || s->box != g_box || (s->lip && s->lip != dst) || (type == 1 && !s->listening) || (type == 2 && s->conn && (s->rip != src || s->rp != sp))) continue;
        int k = (s->lip != 0) + (type == 2 && s->conn) * 2; if (k > best) { best = k; b = s; same = 1; } else if (k == best && s->share && ((src * 31 ^ sp) * 2654435761u >> 16) % (u32)++same == 0) b = s;
    }
    return b;
}
static int taken(struct isock *me, u16 p, u32 ip) {
    for (struct isock *s = *pslot(me->s.type, p); s; s = s->hn) if (s != me && s->lp == p && s->s.type == me->s.type && s->box == me->box && (!s->lip || !ip || s->lip == ip)) { if (s->share && me->share) continue; if (s->reuse && me->reuse && !(me->s.type == 1 && s->listening)) continue; return 1; }
    return me->s.type == 1 && !me->reuse && tcp_busy(p, ip);
}
int port_pick(struct isock *s, u32 rip, u16 rp) {
    u32 at = krand() % 28232;
    for (u32 i = 0; i < 28232; i++) {
        u16 p = (u16)(32768 + (at + i) % 28232); int hit = 0;
        for (struct isock *x = *pslot(s->s.type, p); x && !hit; x = x->hn) hit = x->lp == p && x->s.type == s->s.type;
        if (!hit && s->s.type == 1 && (rip ? !!tcb_find(s->lip, p, rip, rp) : tcp_busy(p, 0))) hit = 1;
        if (!hit) { s->lp = p; port_put(s); return 0; }
    }
    return -EADDRINUSE;
}

// ---- datagrams coming in
static void dg_add(struct isock *s, const u8 *p, u32 n, u32 a, u16 port) {
    if (s->rxq + n > (4u << 20) || s->ndg > 4096 || (s->shut & 1)) return;
    struct dg *d = kmalloc(sizeof *d + n); d->next = 0; d->a = a; d->port = port; d->len = n; memcpy(d->d, p, n); if (s->tl) s->tl->next = d; else s->h = d; s->tl = d; s->ndg++; s->rxq += n; wq_wake(&s->rq, POLLIN);
}
void udp_in(struct nif *n, u32 src, u32 dst, const u8 *h, u32 len) {
    if (len < 8) return; u32 k = g16(h + 4); u16 sp = g16(h), dp = g16(h + 2); if (k < 8 || k > len || ((h[6] | h[7]) && fold(sum(pseudo(src, dst, 17, k), h, k)))) return;
    if (n->b && wg_in(src, sp, dp, (u8 *)h + 8, k - 8)) return;
    if (!is_ours(dst)) { if (g_lock && n->b) return; for (struct isock *s = *pslot(2, dp), *x; s; s = x) { x = s->hn; if (s->lp == dp && s->s.type == 2 && s->box == g_box && (!s->lip || s->lip == dst) && (!s->conn || (s->rip == src && s->rp == sp))) dg_add(s, h + 8, k - 8, src, sp); } return; }
    struct isock *s = port_find(2, dst, dp, src, sp); if (g_lock && n->b && !(s && s->o.own)) return; if (s) dg_add(s, h + 8, k - 8, src, sp); else if (h[-20] == 0x45 || 1) { const u8 *ip = h - 20; if (ip[0] == 0x45 && ip[9] == 17) icmp_err(src, 3, 3, ip, len + 20); } (void)n;
}
void udp_err(u32 dst, u16 dp, u32 src, u16 sp, int err) { for (struct isock *s = *pslot(2, sp); s; s = s->hn) if (s->lp == sp && s->s.type == 2 && s->box == g_box && s->conn && s->rip == dst && s->rp == dp && (!s->lip || s->lip == src)) { s->err = err; wq_wake(&s->rq, POLLIN | POLLERR); wq_wake(&s->wq, POLLOUT | POLLERR); } }
static struct isock *raws;
void raw_in(u8 proto, u32 src, const u8 *ip, u32 len) {
    u32 hl = (ip[0] & 15) * 4u;
    for (struct isock *s = raws, *x; s; s = x) {
        x = s->hn; if (s->s.proto != proto || s->box != g_box || (s->conn && s->rip != src)) continue;
        if (!s->echo) { dg_add(s, ip, len, src, 0); continue; }
        const u8 *h = ip + hl; if (len >= hl + 8 && h[0] == 0 && g16(h + 4) == s->echo) dg_add(s, h, len - hl, src, 0);      // a ping socket only hears its own echo
    }
}

// ---- operations
extern const struct sockops inet_ops;
struct isock *isock_new(int type, int proto) { struct isock *s = kzalloc(sizeof *s); s->box = g_box; s->s.op = &inet_ops; s->s.dom = 2; s->s.type = type; s->s.proto = proto; s->o.own = g_vuid && cur && cur->p && !g_box && !cur->p->un && cur->p->euid == g_vuid; s->kidle = 7200; s->kintv = 75; s->kcnt = 9; return s; }
static struct isock *I(struct file *f) { struct isock *s = f->priv; g_box = s->box; return s; }
static long geta(const u8 *a, int n, u32 *ip, u16 *port) { if (n < 8) return -EINVAL; u16 f = *(const u16 *)a; if (f == 10) return -EAFNOSUPPORT; *port = g16(a + 2); memcpy(ip, a + 4, 4); return f == 2 && !*ip; }
static int seta(u8 *a, u32 ip, u16 port) { memset(a, 0, 16); *(u16 *)a = 2; p16(a + 2, port); memcpy(a + 4, &ip, 4); return 16; }
static long i_bind(struct file *f, u8 *a, int n) {
    struct isock *s = I(f); u32 ip; u16 p; long r = geta(a, n, &ip, &p); if (r < 0) return r; if (s->bound && !s->raw) return -EINVAL;
    if (p && p < 1024 && (s->box ? !ns_cap(10) : cur->p->euid || cur->p->un) && !s->raw) return -EACCES;
    if (ip && !IS_MC(ip) && ip != ~0u && !is_ours(ip)) { int bc = 0; for (int i = 1; i < NIFS; i++) if (g_nif[i].on && g_nif[i].ip && ip == (g_nif[i].ip | ~g_nif[i].mask)) bc = 1; if (!bc || s->s.type == 1) return -EADDRNOTAVAIL; }
    if (s->raw) { s->lip = ip; s->bound = 1; return 0; }
    if (p && taken(s, p, ip)) return -EADDRINUSE;
    s->lip = ip; if (p) { s->lp = p; port_put(s); return 0; } return port_pick(s, 0, 0);
}
static long i_connect(struct file *f, u8 *a, int n) {
    struct isock *s = I(f); u32 ip; u16 p; long r;
    if (n >= 2 && *(u16 *)a == 0) { if (s->s.type == 1) return -EINVAL; s->conn = 0; s->rip = 0; s->rp = 0; return 0; }
    if ((r = geta(a, n, &ip, &p)) < 0) return r; if (r == 1) ip = IP4(127, 0, 0, 1);
    int veil = g_lock & 2 && !s->box && !s->o.own && !is_ours(ip); if (veil && (s->s.type != 1 || !g_vport)) return -ENETUNREACH;
    if (veil && !s->t && !s->conn) { s->oip = ip; s->oport = p; ip = IP4(127, 0, 0, 1); p = g_vport; if (s->bound) s->lip = ip; }      // it thinks it's talking to them. It's talking to our end of I2P
    if (s->s.type != 1) {
        struct route *o = route(ip, s->o.only); if (!o && !(s->o.only && (IS_MC(ip) || ip == ~0u))) return -ENETUNREACH;
        if (!s->raw && !s->bound && (r = port_pick(s, 0, 0))) return r;
        s->conn = 1; s->rip = ip; s->rp = p; s->err = 0; if (!s->lip && o && !s->raw) s->lip = o->src ? o->src : o->n->ip; return 0;
    }
    if (s->listening) return -EISCONN;
    if (s->conn) return -EISCONN;
    if (s->err) { int e = s->err; s->err = 0; if (s->t) tcp_close(s); return e; }
    if (s->t && s->t->st == CLOSED) tcp_close(s);
    if (s->t) { if (f->flags & O_NONBLOCK) return -EALREADY; }
    else { if (!s->bound) { struct route *o = route(ip, s->o.only); if (!o) return -ENETUNREACH; s->lip = o->src ? o->src : o->n->ip; if ((r = port_pick(s, ip, p))) return r; } s->rip = ip; s->rp = p; if ((r = tcp_connect(s, s->lip, ip, p))) return r; lo_run(); }
    if (f->flags & O_NONBLOCK) { if (s->conn) return 0; if (s->err) { int e = s->err; s->err = 0; return e; } return -EINPROGRESS; }
    u64 d = s->sto ? now_ns() + s->sto : FOREVER; while (!s->conn && !s->err) { int q = sleep_on(&s->wq, d); if (q == -ETIMEDOUT) return -EINPROGRESS; if (q) return q; }
    if (s->err) { int e = s->err; s->err = 0; return e; } return 0;
}
static long i_listen(struct file *f, int n) { struct isock *s = I(f); long r; if (s->s.type != 1) return -EOPNOTSUPP; if (s->t) return -EINVAL; s->backlog = MIN(MAX(n, 1), 4096); if (s->listening) return 0; if (!s->bound && (r = port_pick(s, 0, 0))) return r; for (struct isock *x = *pslot(1, s->lp); x; x = x->hn) if (x != s && x->lp == s->lp && x->box == s->box && x->listening && (!x->lip || !s->lip || x->lip == s->lip) && !(x->share && s->share)) return -EADDRINUSE; s->listening = 1; return 0; }
static long i_accept(struct file *f, struct file **o) { struct isock *s = I(f); if (!s->listening) return -EINVAL; u64 d = s->rto ? now_ns() + s->rto : FOREVER; while (!s->pend) { if (f->flags & O_NONBLOCK) return -EAGAIN; if (s->shut & 1) return -EINVAL; int r = sleep_on(&s->rq, d); if (r) return r == -ETIMEDOUT ? -EAGAIN : r; } struct isock *n = s->pend; s->pend = n->pnext; s->npend--; n->pnext = 0; *o = sock_file(&n->s); return 0; }
static long i_send(struct file *f, struct msg *m) {
    struct isock *s = I(f); long r; int nb = (f->flags & O_NONBLOCK) || (m->flags & 0x40);
    if (s->s.type == 1) { if (!s->t && !s->err) r = s->shut & 2 || s->bound ? s->conn ? -EPIPE : -ENOTCONN : -ENOTCONN; else { while (s->t && s->t->st == SYN_SENT) { if (nb) return -EAGAIN; if ((r = sleep_on(&s->wq, FOREVER))) return r; } r = tcp_send(s, m, nb); } if (r == -EPIPE && !(m->flags & 0x4000)) sig_send_task(cur, SIGPIPE, 0); return r; }
    if (s->err) { r = s->err; s->err = 0; return r; } if (s->shut & 2) { if (!(m->flags & 0x4000)) sig_send_task(cur, SIGPIPE, 0); return -EPIPE; }
    u32 ip = s->rip; u16 p = s->rp; if (m->nlen) { if ((r = geta(m->name, m->nlen, &ip, &p)) < 0) return r; if (r == 1) ip = IP4(127, 0, 0, 1); } else if (!s->conn) return -EDESTADDRREQ;
    u64 n = m->u.left; if (n > 65507) return -EMSGSIZE; if (!s->raw && !p) return -EINVAL;
    if (!s->raw && !s->bound && (r = port_pick(s, 0, 0))) return r;
    u8 *b = kmalloc(ROOM + 8 + n), *d = b + ROOM + 8; if (!b) return -ENOBUFS; if (n && uio_get(&m->u, d, n) != (long)n) { kfree(b); return -EFAULT; }
    g_box = s->box;
    if (!s->raw) {
        struct route *o = route(ip, s->o.only); u32 src = s->lip && !IS_MC(s->lip) && s->lip != ~0u ? s->lip : o ? o->src ? o->src : o->n->ip : s->o.only ? s->o.only->ip : 0; if (!src) for (int i = 1; i < NIFS && !src; i++) if (g_nif[i].on && g_nif[i].up) src = g_nif[i].ip;
        u8 *h = d - 8; u32 k = (u32)n + 8; p16(h, s->lp); p16(h + 2, p); p16(h + 4, (u16)k); h[6] = h[7] = 0; u16 c = fold(sum(pseudo(src, ip, 17, k), h, k)); if (!c) c = 0xFFFF; memcpy(h + 6, &c, 2); r = ip_out(src, ip, 17, h, k, &s->o);
    } else if (s->hdrincl) r = ip_raw(d, (u32)n, s->o.only);
    else { if (s->echo && n >= 8) { p16(d + 4, (u16)s->echo); d[2] = d[3] = 0; u16 c = fold(sum(0, d, n)); memcpy(d + 2, &c, 2); } r = ip_out(s->lip, ip, (u8)s->s.proto, d, (u32)n, &s->o); }
    kfree(b); lo_run(); if (r == -ENOBUFS) r = 0; return r < 0 ? r : (long)n;       // no room on the wire is a lost packet, not an error
}
static long i_recv(struct file *f, struct msg *m) {
    struct isock *s = I(f); int nb = (f->flags & O_NONBLOCK) || (m->flags & 0x40);
    if (s->s.type == 1) { if (s->listening || (!s->t && !s->err)) return -ENOTCONN; return tcp_recv(s, m, nb); }
    u64 d = s->rto ? now_ns() + s->rto : FOREVER;
    while (!s->h) { if (s->err) { int e = s->err; s->err = 0; return e; } if (s->shut & 1) return 0; if (nb) return -EAGAIN; int r = sleep_on(&s->rq, d); if (r) return r == -ETIMEDOUT ? -EAGAIN : r; }
    struct dg *g = s->h; int peek = m->flags & 2; if (!peek) { if (!(s->h = g->next)) s->tl = 0; s->ndg--; s->rxq -= g->len; }      // ours before the copy: that may sleep, and others read too
    u32 n = (u32)MIN((u64)g->len, m->u.left); long r = n && uio_put(&m->u, g->d, n) != n ? -EFAULT : m->flags & 0x20 ? (long)g->len : (long)n;
    if (g->len > n) m->oflags |= 0x20; if (m->name) m->nlen = seta(m->name, g->a, g->port);
    if (!peek) kfree(g); return r;
}
static long i_shut(struct file *f, int how) { struct isock *s = I(f); if (s->s.type == 1 && !s->conn && !s->listening) return -ENOTCONN; s->shut |= how + 1; if (s->t && how) tcp_shut(s); wq_wake(&s->rq, POLLIN); wq_wake(&s->wq, POLLOUT); lo_run(); return s->s.type != 1 && !s->conn ? -ENOTCONN : 0; }
static int i_name(struct file *f, u8 *a, int peer) { struct isock *s = I(f); if (peer) { if (!s->conn) return -ENOTCONN; return s->oip ? seta(a, s->oip, s->oport) : seta(a, s->rip, s->rp); } return seta(a, s->lip, s->lp); }
static long i_setopt(struct file *f, int l, int o, const u8 *v, int n) {
    struct isock *s = I(f); int x = n >= 4 ? *(const int *)v : n ? v[0] : 0;
    if (l == 1) {
        if ((o == 20 || o == 21 || o == 66 || o == 67) && n >= 16) { u64 t = *(const u64 *)v * TSEC + *(const u64 *)(v + 8) * 1000; if (o == 20 || o == 66) s->rto = t; else s->sto = t; }
        if (o == 2) s->reuse = !!x; if (o == 15) s->share = !!x; if (o == 9) { s->keep = !!x; tcp_opts(s); } if (o == 13) s->linger = x && n >= 8 && !((const int *)v)[1];
        if (o == 25 && !s->box) { char nm[16] = { 0 }; memcpy(nm, v, (u64)MIN(n, 15)); if (!nm[0]) s->o.only = 0; else { struct nif *i = nif_find(nm); if (!i) return -ENODEV; s->o.only = i; } }
        return 0;
    }
    if (l == 6 && s->s.type == 1) { if (o == 1) { s->nodelay = !!x; if (x) tcp_opts(s); } if (o == 3) { s->cork = !!x; if (!x) tcp_opts(s); } if (o == 4 && x > 0) s->kidle = x; if (o == 5 && x > 0) s->kintv = x; if (o == 6 && x > 0) s->kcnt = x; if (o == 18) s->usertmo = x; if (o >= 4 && o <= 6) tcp_opts(s); return 0; }
    if (l == 0) {
        if ((o == 35 || o == 36) && n >= 8) { u32 g = *(const u32 *)v, ip = *(const u32 *)(v + 4); int ix = n >= 12 ? *(const int *)(v + 8) : 0; struct nif *i = 0; if (ix > 0 && ix <= NIFS && g_nif[ix - 1].on) i = &g_nif[ix - 1]; else if (ip) { for (int k = 0; k < NIFS; k++) if (g_nif[k].on && g_nif[k].ip == ip) i = &g_nif[k]; if (!i) return -ENODEV; } return o == 35 ? mc_join(g, i) : mc_leave(g, i); }
        if (o == 2) s->o.ttl = (u8)x; if (o == 1) s->o.tos = (u8)x; if (o == 3 && s->raw) s->hdrincl = !!x; if (o == 10) s->o.df = x == 2 || x == 3; if (o == 33 && s->s.type == 2) s->o.ttl = s->o.ttl; return 0;
    }
    return l == 41 ? -ENOPROTOOPT : 0;
}
static long i_getopt(struct file *f, int l, int o, u8 *v, int *n) {
    struct isock *s = I(f); int *x = (int *)v, cap = *n; *n = MIN(cap, 4);
    if (l == 1) switch (o) { case 4: *x = -s->err; s->err = 0; return 0; case 30: *x = s->listening; return 0; case 2: *x = s->reuse; return 0; case 15: *x = s->share; return 0; case 9: *x = s->keep; return 0; case 7: *x = s->t ? (int)s->t->scap * 2 : 212992; return 0; case 8: *x = s->t ? (int)s->t->rcap : 212992; return 0; case 13: if (cap < 8) return -EINVAL; *n = 8; x[0] = s->linger; x[1] = 0; return 0; default: return -ENOPROTOOPT; }
    if (l == 6 && s->s.type == 1) {
        struct tcb *t = s->t; switch (o) { case 1: *x = s->nodelay; return 0; case 2: *x = t ? (int)t->mss : 1460; return 0; case 3: *x = s->cork; return 0; case 4: *x = s->kidle; return 0; case 5: *x = s->kintv; return 0; case 6: *x = s->kcnt; return 0; case 13: *n = MIN(cap, 16); memcpy(v, "cubic\0\0\0\0\0\0\0\0\0\0", 16); return 0; }
        if (o == 11) {      // tcp_info, the fields people look at
            static const u8 st[] = { 7, 2, 3, 1, 4, 5, 8, 11, 9, 6 }; u32 b[26] = { 0 }; *n = MIN(cap, 104); ((u8 *)b)[0] = s->listening ? 10 : t ? st[t->st] : 7;
            if (t) { ((u8 *)b)[5] = (u8)(t->tsok | t->sackok << 1 | t->wsok << 2); ((u8 *)b)[6] = (u8)(t->ss | t->rs << 4); b[2] = (u32)(t->rto / 1000); b[4] = t->mss; b[5] = t->mss; b[6] = (t->max - t->una) / MAX(t->mss, 1u); b[14] = 1500; b[17] = (u32)(t->srtt / 1000); b[18] = (u32)(t->rvar / 1000); b[19] = t->sst / MAX(t->mss, 1u); b[20] = t->cw / MAX(t->mss, 1u); b[21] = t->mss; }
            memcpy(v, b, (u64)*n); return 0;
        }
        *x = 0; return 0;
    }
    if (l == 0 && o == 80 && s->s.type == 1 && s->conn && cap >= 16) {      // who was this meant for, before we got in between?
        for (struct isock *k = *pslot(1, s->rp); k; k = k->hn) if (k->lp == s->rp && k->oip && !k->box && k->rp == s->lp) { *n = seta(v, k->oip, k->oport); return 0; }
        return -ENOENT;
    }
    if (l == 0) { struct route *r; *x = o == 2 ? s->o.ttl ? s->o.ttl : 64 : o == 1 ? s->o.tos : o == 10 ? s->o.df ? 2 : 0 : o == 14 && (r = route(s->rip, s->o.only)) ? r->n->mtu : 0; return 0; }
    return -ENOPROTOOPT;
}
const struct sockops inet_ops = { i_bind, i_connect, i_listen, i_accept, i_send, i_recv, i_shut, i_name, i_setopt, i_getopt };
long inet_create(int dom, int type, int proto, struct file **o) {
    if (dom != 2) return -EAFNOSUPPORT; if (type == 3 && (cur->p->euid || cur->p->un || cur->p->net)) return -EPERM; g_box = cur->p->net; if (type < 1 || type > 3) return -EPROTONOSUPPORT;
    if ((type == 1 && proto && proto != 6) || (type == 2 && proto && proto != 17 && proto != 1)) return -EPROTONOSUPPORT;
    struct isock *s = isock_new(type, proto ? proto : type == 1 ? 6 : 17);
    if (type == 3 || proto == 1) { s->raw = 1; if (type == 2) s->echo = (int)(krand() % 65000 + 1); if (type == 3 && proto == 255) s->hdrincl = 1; s->hn = raws; raws = s; }
    *o = sock_file(&s->s); return 0;
}
static void i_free(struct isock *s) {
    if (s->listening) { s->listening = 0; tcp_unlisten(s); } while (s->pend) { struct isock *p = s->pend; s->pend = p->pnext; p->linger = 1; i_free(p); }
    if (s->raw) { struct isock **q = &raws; while (*q && *q != s) q = &(*q)->hn; if (*q) *q = s->hn; } else if (s->bound) port_cut(s);
    if (s->t) tcp_close(s);
    while (s->h) { struct dg *g = s->h; s->h = g->next; kfree(g); }
    kfree(s); lo_run();
}

// ---- netlink: enough for ip(8), getifaddrs and udev
struct nm { struct nm *next; u32 n; u8 d[]; };
struct nsock { struct sock s; struct nsock *next; struct nm *h, *t; struct waitq q; u32 pid, grp; };
static void nl_put(struct nsock *s, const void *b, u32 n) { struct nm *m = kmalloc(sizeof *m + n); m->next = 0; m->n = n; memcpy(m->d, b, n); if (s->t) s->t->next = m; else s->h = m; s->t = m; wq_wake(&s->q, POLLIN); }
struct nlb { u8 b[4096]; u32 n, at; };
static void nb(struct nlb *b, u16 ty, u16 fl, u32 sq, u32 pid) { b->at = b->n; *(u32 *)(b->b + b->n + 4) = (u32)ty | (u32)fl << 16; *(u32 *)(b->b + b->n + 8) = sq; *(u32 *)(b->b + b->n + 12) = pid; b->n += 16; }
static void nraw(struct nlb *b, const void *d, u32 n) { memcpy(b->b + b->n, d, n); b->n += (n + 3) & ~3u; }
static void na(struct nlb *b, u16 ty, const void *d, u32 n) { *(u16 *)(b->b + b->n) = (u16)(n + 4); *(u16 *)(b->b + b->n + 2) = ty; b->n += 4; nraw(b, d, n); }
static void ne(struct nlb *b) { *(u32 *)(b->b + b->at) = b->n - b->at; }
static struct nsock *nls;
static u32 nflags(struct nif *n) { return (n->lo ? 0x9u : n->tun ? 0x1090u : 0x1002u) | (n->up ? 0x10041u : n->lo || n->tun ? 0u : 1u); }
static void m_link(struct nlb *b, struct nif *n, u16 ty, u16 fl, u32 sq, u32 pid) {
    struct { u8 fa, p; u16 ty; int ix; u32 fl, ch; } h = { 0, 0, (u16)(n->lo ? 772 : n->tun ? 65534 : 1), nif_ix(n), nflags(n), ty == 17 ? ~0u : 0 };
    u32 mtu = (u32)n->mtu, ql = 1000; u8 ff[6] = { 255, 255, 255, 255, 255, 255 }, os = n->lo || n->tun ? 0 : n->up ? 6 : 2, ca = (u8)n->up; nb(b, ty, fl, sq, pid); nraw(b, &h, 16);
    na(b, 3, n->name, (u32)strlen(n->name) + 1); na(b, 13, &ql, 4); na(b, 16, &os, 1); na(b, 33, &ca, 1); na(b, 4, &mtu, 4); if (!n->tun) { na(b, 1, n->mac, 6); na(b, 2, n->lo ? n->mac : ff, 6); }
    if (n->tun) { u8 li[12]; *(u16 *)li = 8; *(u16 *)(li + 2) = 1; memcpy(li + 4, "tun", 4); na(b, 18, li, 8); }
    u64 w[24] = { 0 }; w[0] = n->rxp; w[1] = n->txp; w[2] = n->rxb; w[3] = n->txb; if (n->b) { w[0] = n->b->rx_packets; w[1] = n->b->tx_packets; w[2] = n->b->rx_bytes; w[3] = n->b->tx_bytes; } na(b, 23, w, 192); ne(b);
}
static u8 plen(u32 m) { return (u8)__builtin_popcount(m); }
static void m_addr(struct nlb *b, struct nif *n, u16 ty, u16 fl, u32 sq, u32 pid) {
    struct { u8 fa, pl, fl, sc; u32 ix; } h = { 2, plen(n->mask), 0x80, (u8)(n->lo ? 254 : 0), (u32)nif_ix(n) }; u32 bc = n->ip | ~n->mask, ci[4] = { ~0u, ~0u, 0, 0 }; nb(b, ty, fl, sq, pid); nraw(b, &h, 8); na(b, 1, &n->ip, 4); na(b, 2, &n->ip, 4); if (!n->lo && !n->tun) na(b, 4, &bc, 4); na(b, 3, n->name, (u32)strlen(n->name) + 1); na(b, 6, ci, 16); ne(b);
}
static void m_route(struct nlb *b, struct route *r, u32 to, u16 ty, u16 fl, u32 sq, u32 pid) {      // to: the answer to "how do I get there", otherwise a line of the table
    struct { u8 fa, dl, sl, tos, tb, pr, sc, ty; u32 fl; } h = { 2, to ? 32 : plen(r->mask), 0, 0, 254, (u8)(to ? 0 : r->proto), (u8)(to || r->gw ? 0 : 253), (u8)(r->n->lo ? 2 : 1), to ? 0x200 : 0 }; u32 ix = (u32)nif_ix(r->n), src = r->src ? r->src : r->n->ip, tb = 254, me = (u32)r->metric, d = to ? to : r->dst;
    nb(b, ty, fl, sq, pid); nraw(b, &h, 12); if (h.dl) na(b, 1, &d, 4); na(b, 15, &tb, 4); if (r->gw) na(b, 5, &r->gw, 4); na(b, 4, &ix, 4); if (src) na(b, 7, &src, 4); if (me && !to) na(b, 6, &me, 4); ne(b);
}
static u32 grp_of(int what) { return what <= 17 ? 1 : what <= 21 ? 0x10 : 0x40; }
void net_note(int what, struct nif *n, struct route *r) {
    struct nlb *b = 0;
    for (struct nsock *s = nls; s; s = s->next) if (s->s.proto == 0 && (s->grp & grp_of(what))) { if (!b) { b = kzalloc(sizeof *b); if (what <= 17) m_link(b, n, (u16)what, 0, 0, 0); else if (what <= 21) m_addr(b, n, (u16)what, 0, 0, 0); else m_route(b, r, 0, (u16)what, 0, 0, 0); } nl_put(s, b->b, b->n); }
    kfree(b);
}
static const u8 *at_of(const u8 *r, u32 o, u32 e, int want, u32 *len) { for (; o + 4 <= e;) { u32 al = *(const u16 *)(r + o); if (al < 4 || o + al > e) break; if ((*(const u16 *)(r + o + 2) & 0x3FFF) == want) { *len = al - 4; return r + o + 4; } o += (al + 3) & ~3u; } *len = 0; return 0; }
static u32 v32(const u8 *r, u32 o, u32 e, int want) { u32 n; const u8 *p = at_of(r, o, e, want, &n); return p && n >= 4 ? *(const u32 *)p : 0; }
static u32 bits(int n) { return n <= 0 ? 0 : H32(~0u << (32 - MIN(n, 32))); }
static int netboss(void) { return cur->p->net ? ns_cap(12) : !cur->p->euid && !cur->p->un; }
static int lim(void) { return cur->p->net ? 1 : NIFS; }          // how many interfaces there are to see
static struct nif *by_ix(u32 ix) { return ix && ix <= (u32)lim() && ix <= NIFS && g_nif[ix - 1].on ? &g_nif[ix - 1] : 0; }
static long nl_set(u16 ty, u16 fl, const u8 *r, u32 o, u32 e) {      // somebody wants to change things
    if (!netboss()) return -EPERM; const u8 *h = r + o + 16;
    if (cur->p->net && ty != 16 && ty != 19 && ty != 20 && ty != 21) return -EOPNOTSUPP;
    if (ty == 16 || ty == 19) { u32 k, *q = (u32 *)h; const u8 *nm = at_of(r, o + 32, e, 3, &k); struct nif *n = q[1] ? by_ix(q[1]) : nm ? nif_find((const char *)nm) : 0; if (!n) return -ENODEV; if (q[3] & 1 || (q[2] & 1 && !q[3])) if (!n->lo) nif_up(n, q[2] & 1); u32 m = v32(r, o + 32, e, 4); if (m >= 576 && m <= 65535 && !n->lo && (n->tun || m <= 1500)) n->mtu = (int)m; return 0; }
    if (ty == 17) { struct nif *n = by_ix(((u32 *)h)[1]); if (!n) return -ENODEV; if (!n->tun) return -EOPNOTSUPP; nif_del(n); return 0; }
    if (h[0] != 2) return -EOPNOTSUPP;
    if (ty == 20 || ty == 21) { struct nif *n = by_ix(*(u32 *)(h + 4)); u32 ip = v32(r, o + 24, e, 2); if (!ip) ip = v32(r, o + 24, e, 1); if (!n) return -ENODEV; if (n->lo) return 0; if (ty == 20) { if (n->ip == ip) return fl & 0x200 ? -EEXIST : 0; if (n->b) n->d.st = 0; nif_addr(n, ip, bits(h[1])); } else { if (n->ip != ip) return -EADDRNOTAVAIL; nif_addr(n, 0, 0); } return 0; }
    if (ty == 24 || ty == 25) {
        u32 dst = v32(r, o + 28, e, 1), gw = v32(r, o + 28, e, 5), ix = v32(r, o + 28, e, 4), src = v32(r, o + 28, e, 7), me = v32(r, o + 28, e, 6), m = bits(h[1]); struct nif *n = ix ? by_ix(ix) : 0; if (ix && !n) return -ENODEV;
        if (ty == 25) return route_del(dst, m, gw, n); if (fl & 0x100) route_del(dst, m, 0, n); return route_add(dst, m, gw, src, n, (int)me, h[5] ? h[5] : 3);
    }
    return -EOPNOTSUPP;
}
static void nl_flush(struct nsock *s, struct nlb *b) { if (b->n) nl_put(s, b->b, b->n); memset(b, 0, sizeof *b); }
static long n_send(struct file *f, struct msg *m) {
    struct nsock *s = f->priv; u32 n = (u32)MIN(m->u.left, 4096ull); u8 *r = kzalloc(4096 + 64); if (uio_get(&m->u, r, n) != n) { kfree(r); return -EFAULT; }
    if (s->s.proto != 0) { kfree(r); return n; }
    struct nlb *b = kzalloc(sizeof *b);
    for (u32 o = 0; o + 16 <= n;) {
        u32 len = *(u32 *)(r + o), sq = *(u32 *)(r + o + 8), e = o + len; u16 ty = *(u16 *)(r + o + 4), fl = *(u16 *)(r + o + 6); if (len < 16 || e > n) break;
        int dump = (fl & 0x300) == 0x300 && (ty & 3) == 2, got = 0; long er = 0; u8 fa = len > 16 ? r[o + 16] : 0; memset(b, 0, sizeof *b);
        if ((ty & 3) != 2) er = nl_set(ty, fl, r, o, e);
        else if (ty == 18) { u32 k, ix = len >= 32 ? *(u32 *)(r + o + 20) : 0; const u8 *nm = dump ? 0 : at_of(r, o + 32, e, 3, &k); for (int i = 0; i < lim(); i++) { struct nif *q = &g_nif[i]; if (!q->on || (!dump && ix && ix != (u32)i + 1) || (nm && strcmp((const char *)nm, q->name)) || (!dump && !ix && !nm)) continue; if (b->n > 3000) nl_flush(s, b); m_link(b, q, 16, dump ? 2 : 0, sq, s->pid); got++; } if (!got) er = -ENODEV; }
        else if (fa && fa != 2) er = dump ? 0 : -EOPNOTSUPP;
        else if (ty == 22) { for (int i = 0; i < lim(); i++) if (g_nif[i].on && g_nif[i].ip) { m_addr(b, &g_nif[i], 20, 2, sq, s->pid); got++; } }
        else if (ty == 26 && dump) { for (struct route *q = cur->p->net ? 0 : g_routes; q; q = q->next) { if (b->n > 3000) nl_flush(s, b); m_route(b, q, 0, 24, 2, sq, s->pid); got++; } }
        else if (ty == 26) { u32 to = v32(r, o + 28, e, 1), oi = v32(r, o + 28, e, 4); struct route *q = route(to, oi ? by_ix(oi) : 0); if (q) { m_route(b, q, to ? to : IP4(0, 0, 0, 1), 24, 0, sq, s->pid); got++; } else er = -ENETUNREACH; }
        else er = dump ? 0 : -EOPNOTSUPP;
        if (dump) { u32 z = 0; nl_flush(s, b); nb(b, 3, 2, sq, s->pid); nraw(b, &z, 4); ne(b); nl_flush(s, b); }
        else { if (got) nl_flush(s, b); if (er || !got || fl & 4) { i32 v = (i32)er; if (er || fl & 4) { nb(b, 2, 0, sq, s->pid); nraw(b, &v, 4); nraw(b, r + o, 16); ne(b); nl_flush(s, b); } } }
        o += (len + 3) & ~3u;
    }
    kfree(b); kfree(r); return n;
}
static long n_recv(struct file *f, struct msg *m) { struct nsock *s = f->priv; while (!s->h) { if ((f->flags & O_NONBLOCK) || (m->flags & 0x40)) return -EAGAIN; int r = sleep_on(&s->q, FOREVER); if (r) return r; } struct nm *k = s->h; u32 n = (u32)MIN((u64)k->n, m->u.left); if (n && uio_put(&m->u, k->d, n) != n) return -EFAULT; long r = n; if (k->n > n) { m->oflags |= 0x20; if (m->flags & 0x20) r = k->n; } if (m->name) { memset(m->name, 0, 12); *(u16 *)m->name = 16; m->nlen = 12; } if (!(m->flags & 2)) { s->h = k->next; if (!s->h) s->t = 0; kfree(k); } return r; }
static long n_bind(struct file *f, u8 *a, int n) { struct nsock *s = f->priv; if (n < 12) return -EINVAL; if (*(u32 *)(a + 4)) s->pid = *(u32 *)(a + 4); s->grp = *(u32 *)(a + 8); return 0; }
static long n_conn(struct file *f, u8 *a, int n) { (void)f; (void)a; (void)n; return 0; }
static int n_name(struct file *f, u8 *a, int peer) { struct nsock *s = f->priv; memset(a, 0, 12); *(u16 *)a = 16; if (!peer) *(u32 *)(a + 4) = s->pid; return 12; }
static long n_setopt(struct file *f, int l, int o, const u8 *v, int n) { struct nsock *s = f->priv; int x = n >= 4 ? *(const int *)v : 0; if (l == 270 && (o == 1 || o == 2) && x > 0 && x < 33) { if (o == 1) s->grp |= 1u << (x - 1); else s->grp &= ~(1u << (x - 1)); } return 0; }
static const struct sockops nl_ops = { .setopt = n_setopt, .bind = n_bind, .connect = n_conn, .send = n_send, .recv = n_recv, .name = n_name };
long netlink_create(int ty, int pr, struct file **o) { static u32 np = 0x10000; if (pr != 0 && pr != 15) return -EPROTONOSUPPORT; struct nsock *s = kzalloc(sizeof *s); s->s.op = &nl_ops; s->s.dom = 16; s->s.type = ty; s->s.proto = pr; s->pid = np++; s->next = nls; nls = s; *o = sock_file(&s->s); return 0; }

// ---- what sock.c asks for
u32 inet_poll_file(struct file *f, struct waitq **q) {
    if (((struct sock *)f->priv)->dom == 16) { struct nsock *s = f->priv; q[0] = &s->q; return (s->h ? POLLIN : 0) | POLLOUT; }
    struct isock *s = I(f); u32 m = 0; q[0] = &s->rq; q[1] = &s->wq; struct tcb *t = s->t;
    if (s->listening) return s->pend ? POLLIN : 0;
    if (s->err) m |= POLLERR | POLLIN | POLLOUT;
    if (s->s.type != 1) return m | (s->h || (s->shut & 1) ? POLLIN : 0) | POLLOUT;
    if (!t || t->st == CLOSED) return m | POLLHUP | POLLOUT | (t || s->err ? POLLIN | POLLRDHUP : 0);
    if (t->rq || t->eof || (s->shut & 1)) m |= POLLIN;
    if (t->eof) m |= POLLRDHUP;
    if (t->eof && t->finq) m |= POLLHUP;
    if (t->st >= ESTAB && ((s->shut & 2) || (t->scap - t->sq) * 3 >= t->scap)) m |= POLLOUT;
    return m;
}
void inet_close(struct file *f) {
    if (((struct sock *)f->priv)->dom == 16) { struct nsock *s = f->priv, **p = &nls; while (*p && *p != s) p = &(*p)->next; if (*p) *p = s->next; while (s->h) { struct nm *k = s->h; s->h = k->next; kfree(k); } kfree(s); return; }
    i_free(I(f));
}
long inet_ioctl(struct file *f, u32 c, u64 a) {
    struct sock *so = f->priv; u8 q[40]; struct isock *s = so->dom == 2 ? f->priv : 0;
    if (c == 0x541B && s) { int n = s->s.type == 1 ? s->t ? (int)s->t->rq : 0 : s->h ? (int)s->h->len : 0; return PUT(a, n); }
    if (c == 0x5411 && s) { int n = s->t ? (int)s->t->sq : 0; return PUT(a, n); }
    if (c == 0x8912) { struct { int n, p; u64 b; } v; if (GET(v, a)) return -EFAULT; int d = 0; for (int i = 0; i < lim(); i++) { struct nif *k = &g_nif[i]; if (!k->on || !k->ip) continue; memset(q, 0, 40); strlcpy((char *)q, k->name, 16); seta(q + 16, k->ip, 0); if (v.b) { if (d + 40 > v.n) break; if (copy_out(v.b + (u64)d, q, 40)) return -EFAULT; } d += 40; } v.n = d; return PUT(a, v); }
    if (c == 0x890B || c == 0x890C) {      // the old way to add a route
        u8 r[120]; if (!netboss() || cur->p->net) return -EPERM; if (copy_in(r, a, 120)) return -EFAULT; u32 dst, gw, mk; memcpy(&dst, r + 12, 4); memcpy(&gw, r + 28, 4); memcpy(&mk, r + 44, 4); u16 fl = *(u16 *)(r + 56); if (fl & 4) mk = ~0u; if (!(fl & 2)) gw = 0; u64 dp = *(u64 *)(r + 88); struct nif *n = 0; char nm[16] = { 0 }; if (dp) { if (str_in(nm, dp, 16) < 0) return -EFAULT; if (!(n = nif_find(nm))) return -ENODEV; }
        return c == 0x890C ? route_del(dst, mk, gw, n) : route_add(dst, mk, gw, 0, n, *(i16 *)(r + 80), 3);
    }
    if (c < 0x8910 || c > 0x8970) return -ENOTTY;
    if (copy_in(q, a, 40)) return -EFAULT; q[15] = 0; struct nif *n = c == 0x8910 ? by_ix(*(u32 *)(q + 16)) : nif_find((char *)q); if (!n || (cur->p->net && !n->lo)) return -ENODEV; u32 ip; memcpy(&ip, q + 20, 4);
    int root = netboss();
    switch (c) {
    case 0x8910: memset(q, 0, 16); strlcpy((char *)q, n->name, 16); break;
    case 0x8913: *(u16 *)(q + 16) = (u16)nflags(n); break;
    case 0x8914: if (!root) return -EPERM; if (!n->lo) nif_up(n, *(u16 *)(q + 16) & 1); break;
    case 0x8915: if (!n->ip) return -EADDRNOTAVAIL; seta(q + 16, n->ip, 0); break;
    case 0x8916: if (!root) return -EPERM; if (n->b) n->d.st = 0; if (!n->lo) nif_addr(n, ip, ip ? n->tun ? ~0u : 0xFFFFFF : 0); break;
    case 0x8917: case 0x8918: if (c == 0x8918 && !root) return -EPERM; if (c == 0x8917) seta(q + 16, n->ip, 0); break;
    case 0x8919: seta(q + 16, n->ip | ~n->mask, 0); break;
    case 0x891B: seta(q + 16, n->mask, 0); break;
    case 0x891C: if (!root) return -EPERM; if (!n->lo) nif_addr(n, n->ip, ip); break;
    case 0x8921: *(int *)(q + 16) = n->mtu; break;
    case 0x8922: if (!root) return -EPERM; if (*(int *)(q + 16) < 576 || *(int *)(q + 16) > (n->b ? 1500 : 65535)) return -EINVAL; n->mtu = *(int *)(q + 16); break;
    case 0x8927: memset(q + 16, 0, 16); *(u16 *)(q + 16) = n->lo ? 772 : n->tun ? 65534 : 1; memcpy(q + 18, n->mac, 6); break;
    case 0x8933: *(int *)(q + 16) = nif_ix(n); break;
    case 0x8942: *(int *)(q + 16) = 1000; break;
    default: return -EOPNOTSUPP; }
    return copy_out(a, q, 40);
}
void inet_procdev(void (*o)(void *, const char *), void *a) { char b[200]; for (int i = 0; i < lim(); i++) { struct nif *n = &g_nif[i]; if (!n->on) continue; snprintf(b, 200, "%6s: %7lu %7lu    0    0    0     0          0         0 %8lu %7lu    0    0    0     0       0          0\n", n->name, n->b ? n->b->rx_bytes : n->rxb, n->b ? n->b->rx_packets : n->rxp, n->b ? n->b->tx_bytes : n->txb, n->b ? n->b->tx_packets : n->txp); o(a, b); } }
void inet_procroute(void (*o)(void *, const char *), void *a) { char b[160]; for (struct route *r = cur->p->net ? 0 : g_routes; r; r = r->next) { snprintf(b, 160, "%s\t%08X\t%08X\t%04X\t0\t0\t%d\t%08X\t0\t0\t0\n", r->n->name, r->dst, r->gw, 1 | (r->gw ? 2 : 0) | (r->mask == ~0u ? 4 : 0), r->metric, r->mask); o(a, b); } }
void inet_procsock(int type, void (*o)(void *, const char *), void *a) {      // /proc/net/tcp and udp
    static const u8 st[] = { 7, 2, 3, 1, 4, 5, 8, 11, 9, 6 }; char b[200]; int k = 0;
    for (int i = 0; i < 1024; i++) for (struct isock *s = ports[i]; s; s = s->hn) if (s->s.type == type && s->box == cur->p->net && (type == 2 || s->listening)) { snprintf(b, 200, "%4d: %08X:%04X %08X:%04X %02X %08X:%08X 00:00000000 00000000 %5d        0 0 1 0\n", k++, s->lip, s->lp, s->rip, s->rp, type == 1 ? 10 : 7, 0, (u32)s->rxq, 0); o(a, b); }
    if (type == 1) for (struct tcb *t = tcb_next(0); t; t = tcb_next(t)) if (t->box == cur->p->net) { snprintf(b, 200, "%4d: %08X:%04X %08X:%04X %02X %08X:%08X 00:00000000 00000000 %5d        0 0 1 0\n", k++, t->lip, t->lp, t->rip, t->rp, st[t->st], t->sq, t->rq, 0); o(a, b); }
}
