// Everything below the sockets: interfaces, routes, ARP, IPv4, ICMP, IGMP and DHCP.
#define netif boltnif
#include "netif.h"
#undef netif
#undef ETH_ALEN
#include "net.h"
extern void sys_add(const char *path, const char *text), sys_cut(const char *path);

static int mc_in(u32 grp, struct nif *n), lo_out(struct nif *n, u8 *p, u32 len, u32 via);
struct nif g_nif[NIFS]; struct route *g_routes; static struct waitq netq; static volatile int kick; static int dnsnew = 1;
static const u8 ff[6] = { 255, 255, 255, 255, 255, 255 };
void net_kick(void) { kick = 1; wq_wake(&netq, 1); }
void net_dns(void) { dnsnew = 1; net_kick(); }

// ---- checksums, eight bytes at a time. The sum doesn't care about byte order as long as nobody swaps halfway.
static inline u64 add(u64 a, u64 b) { a += b; return a + (a < b); }
u64 sum(u64 s, const void *p, u64 n) {
    const u8 *b = p;
    for (; n >= 32; n -= 32, b += 32) { const u64 *q = (const u64 *)b; s = add(s, q[0]); s = add(s, q[1]); s = add(s, q[2]); s = add(s, q[3]); }
    for (; n >= 8; n -= 8, b += 8) s = add(s, *(const u64 *)b);
    if (n & 4) { s = add(s, *(const u32 *)b); b += 4; }
    if (n & 2) { s = add(s, *(const u16 *)b); b += 2; }
    return n & 1 ? add(s, *b) : s;
}
u16 fold(u64 s) { s = (s >> 32) + (u32)s; s = (s >> 32) + (u32)s; s = (s >> 16) + (u16)s; s = (s >> 16) + (u16)s; s = (s >> 16) + (u16)s; return (u16)~s; }
u64 pseudo(u32 src, u32 dst, u8 proto, u32 len) { return (u64)src + dst + ((u32)proto << 8) + ((u64)H16((u16)len) << 16); }

// ---- interfaces and routes
int nif_ix(struct nif *n) { return (int)(n - g_nif) + 1; }
struct nif *nif_find(const char *nm) { for (int i = 0; i < NIFS; i++) if (g_nif[i].on && !strcmp(g_nif[i].name, nm)) return &g_nif[i]; return 0; }
struct nif *nif_new(const char *name, int mtu) {
    for (int i = 0; i < NIFS; i++) if (!g_nif[i].on) { struct nif *n = &g_nif[i]; memset(n, 0, sizeof *n); n->on = 1; n->mtu = mtu; strlcpy(n->name, name, 16); return n; }
    return 0;
}
int is_ours(u32 ip) { if (IS_LO(ip)) return 1; if (g_box) return 0; for (int i = 0; i < NIFS; i++) if (g_nif[i].on && g_nif[i].ip && g_nif[i].ip == ip) return 1; return 0; }
struct route *route(u32 dst, struct nif *only) {
    static struct route lo; struct route *best = 0;
    if (is_ours(dst)) { lo.n = &g_nif[0]; lo.src = dst; return &lo; }
    if (g_box) return 0;
    for (struct route *r = g_routes; r; r = r->next) {
        if ((dst & r->mask) != r->dst || !r->n->up || (only && r->n != only) || (g_under && r->n->tun)) continue;
        if (!best || H32(r->mask) > H32(best->mask) || (r->mask == best->mask && r->metric < best->metric)) best = r;
    }
    return best;
}
long route_add(u32 dst, u32 mask, u32 gw, u32 src, struct nif *n, int metric, int proto) {
    if (!n && gw) { struct route *v = route(gw, 0); if (v) n = v->n; }
    if (!n) return -ENETUNREACH;
    for (struct route *r = g_routes; r; r = r->next) if (r->dst == (dst & mask) && r->mask == mask && r->metric == metric && r->n == n && r->gw == gw) return -EEXIST;
    struct route *r = kzalloc(sizeof *r); *r = (struct route){ g_routes, dst & mask, mask, gw, src, metric, proto, n }; g_routes = r; net_note(24, n, r); return 0;
}
static void drop_routes(struct nif *n, int proto) { for (struct route **q = &g_routes, *r; (r = *q);) if (r->n == n && (!proto || r->proto == proto)) { *q = r->next; net_note(25, n, r); kfree(r); } else q = &r->next; }
long route_del(u32 dst, u32 mask, u32 gw, struct nif *n) {
    for (struct route **q = &g_routes, *r; (r = *q); q = &r->next) if (r->dst == (dst & mask) && r->mask == mask && (!gw || r->gw == gw) && (!n || r->n == n)) { *q = r->next; net_note(25, r->n, r); kfree(r); return 0; }
    return -ESRCH;
}
void nif_addr(struct nif *n, u32 ip, u32 mask) {
    if (n->ip == ip && n->mask == mask) return;
    if (n->ip) { drop_routes(n, 2); net_note(21, n, 0); }
    n->ip = ip; n->mask = mask;
    if (ip) { net_note(20, n, 0); if (!n->lo && mask != ~0u) route_add(ip, mask, 0, ip, n, 0, 2); }
}
void nif_up(struct nif *n, int up) { if (n->up == up) return; n->up = up; net_note(16, n, 0); }
void nif_del(struct nif *n) { nif_up(n, 0); nif_addr(n, 0, 0); drop_routes(n, 0); net_note(17, n, 0); n->on = 0; }

// ---- ARP: who has that address?
struct held { struct held *next; u32 len; int box; u8 d[]; };
int g_box;
static struct arp { u32 ip; u8 mac[6]; u8 st, tries; struct nif *n; u64 seen, asked; struct held *q; int nq; } at[128];      // st: 0 free, 1 asking, 2 known
static void arp_say(struct nif *n, int op, const u8 *tm, u32 tip) {
    u8 f[42]; memcpy(f, op == 1 && !tm ? ff : tm, 6); memcpy(f + 6, n->mac, 6); p16(f + 12, 0x806); p16(f + 14, 1); p16(f + 16, 0x800); f[18] = 6; f[19] = 4; p16(f + 20, (u16)op);
    memcpy(f + 22, n->mac, 6); memcpy(f + 28, &n->ip, 4); if (tm) memcpy(f + 32, tm, 6); else memset(f + 32, 0, 6); memcpy(f + 38, &tip, 4); netif_send(n->b, f, 42);
}
static void arp_drop(struct arp *a) { while (a->q) { struct held *h = a->q; a->q = h->next; kfree(h); } a->nq = 0; a->st = 0; }
static struct arp *arp_get(struct nif *n, u32 ip, int make) {
    struct arp *o = &at[0];
    for (int i = 0; i < 128; i++) { if (at[i].st && at[i].ip == ip && at[i].n == n) return &at[i]; if (o->st && (!at[i].st || at[i].seen < o->seen)) o = &at[i]; }
    if (!make) return 0;
    arp_drop(o); memset(o, 0, sizeof *o); o->ip = ip; o->n = n; o->st = 1; o->seen = now_ns(); return o;
}
static int frame(struct nif *n, u8 *p, u32 len, const u8 *mac) { u8 *f = p - 14; memcpy(f, mac, 6); memcpy(f + 6, n->mac, 6); f[12] = 8; f[13] = 0; n->txb += len + 14; n->txp++; return netif_send(n->b, f, (u16)(len + 14)) < 0 ? -ENOBUFS : 0; }
static int eth_out(struct nif *n, u8 *p, u32 len, u32 via) {
    if (IS_MC(via)) { u8 m[6] = { 1, 0, 0x5E, (u8)(via >> 8 & 127), (u8)(via >> 16), (u8)(via >> 24) }; return frame(n, p, len, m); }
    if (via == ~0u || (n->ip && via == (n->ip | ~n->mask))) return frame(n, p, len, ff);
    struct arp *a = arp_get(n, via, 1); u64 t = now_ns();
    if (a->st == 2) { if (t - a->seen > 60000000000ull && t - a->asked > 1000000000ull) { a->asked = t; arp_say(n, 1, a->mac, via); } return frame(n, p, len, a->mac); }
    if (a->nq < 16) { struct held *h = kmalloc(sizeof *h + ROOM + len), **q = &a->q; h->next = 0; h->len = len; memcpy(h->d + ROOM, p, len); while (*q) q = &(*q)->next; *q = h; a->nq++; }
    if (!a->tries) { a->tries = 1; a->asked = t; arp_say(n, 1, 0, via); }
    return 0;
}
static void arp_in(struct nif *n, const u8 *p, u32 len) {
    if (len < 28 || g16(p) != 1 || g16(p + 2) != 0x800 || p[4] != 6 || p[5] != 4) return;
    u32 sip, tip; memcpy(&sip, p + 14, 4); memcpy(&tip, p + 24, 4); int op = g16(p + 6), us = n->ip && tip == n->ip;
    if (!sip || sip == n->ip || (p[8] & 1)) { if (!sip && us && op == 1) arp_say(n, 2, p + 8, sip); return; }
    struct arp *a = arp_get(n, sip, us && op == 1);      // only those who talk to us, or that we asked about
    if (a) {
        memcpy(a->mac, p + 8, 6); a->st = 2; a->seen = now_ns(); a->tries = 0;
        while (a->q) { struct held *h = a->q; a->q = h->next; a->nq--; frame(n, h->d + ROOM, h->len, a->mac); kfree(h); }
    }
    if (us && op == 1) arp_say(n, 2, p + 8, sip);
}
static void arp_tick(u64 t) {
    for (int i = 0; i < 128; i++) {
        struct arp *a = &at[i]; if (!a->st) continue;
        if (a->st == 1 && t - a->asked > 1000000000ull) {
            if (a->tries++ < 4) { a->asked = t; arp_say(a->n, 1, 0, a->ip); continue; }
            for (struct held *h = a->q; h; h = h->next) icmp_err(0, 3, 1, h->d + ROOM, h->len);
            arp_drop(a);
        }
        if (a->st == 2 && t - a->seen > 300000000000ull) arp_drop(a);
    }
}

// ---- out
static u16 ipid;
static void ip_head(u8 *h, u32 src, u32 dst, u8 proto, u32 tot, u16 id, u16 frag, const struct ipo *o) {
    h[0] = 0x45; h[1] = o ? o->tos : 0; p16(h + 2, (u16)tot); p16(h + 4, id); p16(h + 6, frag); h[8] = o && o->ttl ? o->ttl : IS_MC(dst) ? 1 : 64; h[9] = proto; h[10] = h[11] = 0;
    memcpy(h + 12, &src, 4); memcpy(h + 16, &dst, 4); u16 c = fold(sum(0, h, 20)); memcpy(h + 10, &c, 2);
}
long ip_out(u32 src, u32 dst, u8 proto, u8 *p, u32 len, const struct ipo *o) {
    struct nif *n = o ? o->only : 0; struct route *r = route(dst, n); u32 via = dst;
    if (g_box && !r) return -ENETUNREACH;
    if (r) { n = r->n; if (r->gw) via = r->gw; }
    else if (!(n && n->up && (dst == ~0u || IS_MC(dst)))) { for (int i = 1; (dst == ~0u || IS_MC(dst)) && !n && i < NIFS; i++) if (g_nif[i].on && g_nif[i].up && g_nif[i].ip) n = &g_nif[i]; if (!n || !(dst == ~0u || IS_MC(dst))) return -ENETUNREACH; }
    if (shut(n, o)) return -ENETUNREACH; if (dst == ~0u || IS_MC(dst)) via = dst;
    if (!src) src = r && r->src ? r->src : n->ip;
    u16 id = ++ipid; u32 max = ((u32)n->mtu - 20) & ~7u;
    if (IS_MC(dst) && !n->lo && mc_in(dst, n) && len + 20 <= 65535) { ip_head(p - 20, src, dst, proto, len + 20, id, 0, o); lo_out(&g_nif[0], p - 20, len + 20, 0); }      // others here may be listening too
    if (len + 20 <= (u32)n->mtu) { ip_head(p - 20, src, dst, proto, len + 20, id, o && o->df ? 0x4000 : 0, o); return n->out(n, p - 20, len + 20, via); }
    if (o && o->df) return -EMSGSIZE;
    u8 *b = kmalloc(ROOM + max); long e = 0;
    for (u32 at2 = 0; at2 < len && !e; at2 += max) { u32 k = MIN(max, len - at2); memcpy(b + ROOM, p + at2, k); ip_head(b + ROOM - 20, src, dst, proto, k + 20, id, (u16)(at2 >> 3 | (at2 + k < len ? 0x2000 : 0)), o); e = n->out(n, b + ROOM - 20, k + 20, via); }
    kfree(b); return e;
}
// Somebody made the whole packet, header and all.
long ip_raw(u8 *p, u32 len, struct nif *only) {
    u32 dst, src; if (len < 20) return -EINVAL; memcpy(&dst, p + 16, 4); memcpy(&src, p + 12, 4); struct route *r = route(dst, only); if (!r || shut(r->n, 0)) return -ENETUNREACH; if (len > (u32)r->n->mtu) return -EMSGSIZE;
    if (!src) { src = r->src ? r->src : r->n->ip; memcpy(p + 12, &src, 4); } p16(p + 2, (u16)len); if (!g16(p + 4)) p16(p + 4, ++ipid); p[10] = p[11] = 0; u16 c = fold(sum(0, p, (p[0] & 15) * 4u)); memcpy(p + 10, &c, 2);
    return r->n->out(r->n, p, len, r->gw ? r->gw : dst);
}

// ---- ICMP
void icmp_err(u32 to, u8 type, u8 code, const u8 *ip, u32 len) {
    static u64 last; static int left; u64 t = now_ns(); u32 src, dst; memcpy(&src, ip + 12, 4); memcpy(&dst, ip + 16, 4);
    if (is_ours(src) && !to) {      // it was our own packet that went nowhere: tell the program, not the wire
        u32 hl = (ip[0] & 15) * 4u; if (len < hl + 8) return;
        if (ip[9] == 6) tcp_err(dst, g16(ip + hl + 2), src, g16(ip + hl), g32(ip + hl + 4), -EHOSTUNREACH, 0); else if (ip[9] == 17) udp_err(dst, g16(ip + hl + 2), src, g16(ip + hl), -EHOSTUNREACH);
        return;
    }
    if (t - last > 1000000000ull) { last = t; left = 100; }
    if (left <= 0 || IS_MC(dst) || dst == ~0u || !src) return;
    left--; u8 b[ROOM + 80]; u8 *p = b + ROOM; u32 k = MIN(len, (ip[0] & 15) * 4u + 8); memset(p, 0, 8); p[0] = type; p[1] = code; memcpy(p + 8, ip, k); u16 c = fold(sum(0, p, 8 + k)); memcpy(p + 2, &c, 2); ip_out(0, src, 1, p, 8 + k, 0);
}
static void icmp_in(u32 src, u32 dst, u8 *h, u32 len) {
    if (len < 8 || fold(sum(0, h, len))) return;
    if (h[0] == 8 && is_ours(dst)) {
        u8 *b = kmalloc(ROOM + len), *p = b + ROOM; memcpy(p, h, len); p[0] = 0; p[2] = p[3] = 0; u16 c = fold(sum(0, p, len)); memcpy(p + 2, &c, 2); ip_out(dst, src, 1, p, len, 0); kfree(b); return;
    }
    if ((h[0] == 3 || h[0] == 11) && len >= 36) {
        const u8 *ip = h + 8; u32 hl = (ip[0] & 15) * 4u, s, d; if (hl < 20 || len < 8 + hl + 8) return; memcpy(&s, ip + 12, 4); memcpy(&d, ip + 16, 4); if (!is_ours(s)) return;
        static const i16 why[] = { -ENETUNREACH, -EHOSTUNREACH, -EOPNOTSUPP, -ECONNREFUSED, -EMSGSIZE, -EOPNOTSUPP, -ENETUNREACH, -EHOSTUNREACH }; int e = h[0] == 11 ? -EHOSTUNREACH : h[1] < 8 ? why[h[1]] : -EHOSTUNREACH; const u8 *q = ip + hl;
        if (ip[9] == 6) tcp_err(d, g16(q + 2), s, g16(q), g32(q + 4), e, h[0] == 3 && h[1] == 4 ? MAX((u32)g16(h + 6), 576u) : 0); else if (ip[9] == 17) udp_err(d, g16(q + 2), s, g16(q), e);
    }
}

// ---- multicast groups
static struct mc { struct mc *next; u32 grp; struct nif *n; int ref; } *mcs;
static void igmp_say(struct nif *n, u8 type, u32 grp) { if (n->lo || !n->ip || g_lock) return; u8 b[ROOM + 8], *p = b + ROOM; memset(p, 0, 8); p[0] = type; memcpy(p + 4, &grp, 4); u16 c = fold(sum(0, p, 8)); memcpy(p + 2, &c, 2); struct ipo o = { .ttl = 1, .only = n }; ip_out(0, type == 0x17 ? IP4(224, 0, 0, 2) : grp, 2, p, 8, &o); }
static struct nif *mc_nif(u32 grp, struct nif *n) { if (n) return n; struct route *r = route(grp, 0); if (r) return r->n; for (int i = 1; i < NIFS; i++) if (g_nif[i].on && g_nif[i].up && g_nif[i].b) return &g_nif[i]; return &g_nif[0]; }
long mc_join(u32 grp, struct nif *n) { if (!IS_MC(grp)) return -EINVAL; n = mc_nif(grp, n); for (struct mc *m = mcs; m; m = m->next) if (m->grp == grp && m->n == n) { m->ref++; return 0; } struct mc *m = kzalloc(sizeof *m); *m = (struct mc){ mcs, grp, n, 1 }; mcs = m; igmp_say(n, 0x16, grp); return 0; }
long mc_leave(u32 grp, struct nif *n) { n = mc_nif(grp, n); for (struct mc **q = &mcs, *m; (m = *q); q = &m->next) if (m->grp == grp && m->n == n) { if (--m->ref) return 0; *q = m->next; igmp_say(n, 0x17, grp); kfree(m); return 0; } return -EADDRNOTAVAIL; }
static int mc_in(u32 grp, struct nif *n) { if (grp == IP4(224, 0, 0, 1)) return 1; for (struct mc *m = mcs; m; m = m->next) if (m->grp == grp && (m->n == n || n->lo)) return 1; return 0; }
static void igmp_in(struct nif *n, const u8 *h, u32 len) { if (len < 8 || h[0] != 0x11) return; u32 g; memcpy(&g, h + 4, 4); for (struct mc *m = mcs; m; m = m->next) if (m->n == n && (!g || g == m->grp)) igmp_say(n, 0x16, m->grp); }

// ---- pieces. Overlapping ones are never honest, so the whole thing goes.
static struct reas { struct reas *next; u32 src, dst, tot, got; u16 id; u8 proto; u64 at; int nr; struct rng r[48]; u8 *b; } *rea; static int nrea;
static void rea_cut(struct reas **q) { struct reas *x = *q; *q = x->next; kfree(x->b); kfree(x); nrea--; }
static void ip_give(struct nif *n, u32 src, u32 dst, u8 proto, u8 *ip, u32 hl, u8 *p, u32 len);
static void ip_piece(struct nif *n, u8 *ip, u32 hl, u8 *p, u32 len) {
    u32 src, dst; memcpy(&src, ip + 12, 4); memcpy(&dst, ip + 16, 4); u16 id = g16(ip + 4), fr = g16(ip + 6); u32 a = (fr & 0x1FFFu) * 8, b = a + len; struct reas **q = &rea;
    while (*q && !((*q)->src == src && (*q)->dst == dst && (*q)->id == id && (*q)->proto == ip[9])) q = &(*q)->next;
    if (!*q) { if (nrea >= 32) { struct reas **o = &rea; while ((*o)->next) o = &(*o)->next; rea_cut(o); } struct reas *x = kzalloc(sizeof *x); x->b = kmalloc(ROOM + 65536); x->src = src; x->dst = dst; x->id = id; x->proto = ip[9]; x->at = now_ns(); x->next = rea; rea = x; nrea++; q = &rea; }
    struct reas *x = *q; int bad = !len || b > 65515 || ((fr & 0x2000) && (len & 7)) || x->nr == 48 || (x->tot && b > x->tot);
    for (int i = 0; i < x->nr && !bad; i++) if (a < x->r[i].b && b > x->r[i].a) { if (a == x->r[i].a && b == x->r[i].b) return; bad = 1; }
    if (bad) { rea_cut(q); return; }
    x->r[x->nr++] = (struct rng){ a, b }; x->got += len; memcpy(x->b + ROOM + a, p, len); if (!(fr & 0x2000)) x->tot = b;
    if (!x->tot || x->got != x->tot) return;
    *q = x->next; nrea--; u8 *h = x->b + ROOM - 20; ip_head(h, src, dst, x->proto, x->tot + 20, id, 0, 0); (void)hl; ip_give(n, src, dst, x->proto, h, 20, x->b + ROOM, x->tot); kfree(x->b); kfree(x);
}

// ---- DHCP: ask the network for an address, and ask again before it runs out
enum { D_OFF, D_FIND, D_ASK, D_OK, D_RENEW };
static void dhcp_say(struct nif *n, u8 type) {
    struct dhcp *d = &n->d; u8 *b = kzalloc(ROOM + 320), *u = b + ROOM, *p = u + 8, *o = p + 240; int ren = d->st == D_RENEW, un = ren && now_ns() < d->t2; u32 src = ren ? n->ip : 0, dst = un ? d->srv : ~0u;
    p[0] = 1; p[1] = 1; p[2] = 6; p32(p + 4, d->xid); p16(p + 8, (u16)MIN((now_ns() - d->t0) / 1000000000, 60000ull)); if (ren) memcpy(p + 12, &n->ip, 4); memcpy(p + 28, n->mac, 6); p32(p + 236, 0x63825363);
    *o++ = 53; *o++ = 1; *o++ = type; *o++ = 61; *o++ = 7; *o++ = 1; memcpy(o, n->mac, 6); o += 6; *o++ = 57; *o++ = 2; *o++ = 5; *o++ = 220; *o++ = 55; *o++ = 7; memcpy(o, "\x01\x03\x06\x33\x36\x3a\x3b", 7); o += 7;
    if (type == 3 && !ren) { *o++ = 50; *o++ = 4; memcpy(o, &d->want, 4); o += 4; if (d->srv) { *o++ = 54; *o++ = 4; memcpy(o, &d->srv, 4); o += 4; } }
    *o++ = 255; u32 len = 8 + 300; p16(u, 68); p16(u + 2, 67); p16(u + 4, (u16)len); u16 c = fold(sum(pseudo(src, dst, 17, len), u, len)); if (!c) c = 0xFFFF; memcpy(u + 6, &c, 2);
    if (un) ip_out(src, dst, 17, u, len, 0); else { ip_head(u - 20, src, dst, 17, len + 20, ++ipid, 0, 0); frame(n, u - 20, len + 20, ff); }
    kfree(b);
}
static void dhcp_go(struct nif *n) { struct dhcp *d = &n->d; if (d->st == D_OFF) return; memset(d, 0, sizeof *d); d->st = D_FIND; d->xid = krand(); d->t0 = now_ns(); d->next = 0; net_kick(); }
// The link was away for a moment. Most likely it's the same network, so ask if the address is still ours instead of throwing it away
static void dhcp_back(struct nif *n) { struct dhcp *d = &n->d; if (d->st != D_OK && d->st != D_RENEW) return; d->st = D_ASK; d->want = n->ip; d->srv = 0; d->tries = 0; d->xid = krand(); d->t0 = now_ns(); d->next = 0; net_kick(); }
static void dhcp_lost(struct nif *n) { drop_routes(n, 16); nif_addr(n, 0, 0); n->d.dns[0] = 0; dnsnew = 1; }
static void dhcp_tick(struct nif *n, u64 t) {
    struct dhcp *d = &n->d; if (d->st == D_OFF || !n->up || (d->st != D_OK && t < d->next)) return;
    if (d->st == D_OK) { if (t < d->t1) return; d->st = D_RENEW; d->xid = krand(); d->t0 = t; d->tries = 0; }
    if (d->st == D_RENEW && t >= d->end) { dhcp_lost(n); dhcp_go(n); return; }
    if (d->st == D_ASK && d->tries >= 4) { d->st = D_FIND; d->tries = 0; }
    dhcp_say(n, d->st == D_FIND ? 1 : 3); d->tries++;
    d->next = t + (d->st == D_RENEW ? 30000000000ull : (1000000000ull << MIN(d->tries - 1, 4)) + krand() % 500000000);
}
static void dhcp_in(struct nif *n, const u8 *p, u32 len) {
    struct dhcp *d = &n->d; if (d->st == D_OFF || len < 240 || p[0] != 2 || g32(p + 4) != d->xid || memcmp(p + 28, n->mac, 6) || g32(p + 236) != 0x63825363) return;
    u32 yi, mask = 0, gw = 0, srv = 0, dns[3] = { 0 }; u64 lease = 86400, t1 = 0, t2 = 0; int ty = 0; memcpy(&yi, p + 16, 4);
    for (u32 i = 240; i < len && p[i] != 255;) { if (!p[i]) { i++; continue; } if (i + 2 > len) break; u32 k = p[i + 1]; const u8 *v = p + i + 2; if (i + 2 + k > len) break;
        switch (p[i]) { case 53: if (k) ty = v[0]; break; case 1: if (k >= 4) memcpy(&mask, v, 4); break; case 3: if (k >= 4) memcpy(&gw, v, 4); break; case 6: memcpy(dns, v, MIN(k & ~3u, 12u)); break; case 51: if (k >= 4) lease = g32(v); break; case 54: if (k >= 4) memcpy(&srv, v, 4); break; case 58: if (k >= 4) t1 = g32(v); break; case 59: if (k >= 4) t2 = g32(v); break; }
        i += 2 + k; }
    if (ty == 2 && d->st == D_FIND && yi) { d->st = D_ASK; d->want = yi; d->srv = srv; d->tries = 0; d->next = 0; net_kick(); return; }
    if (ty == 6 && (d->st == D_ASK || d->st == D_RENEW)) { dhcp_lost(n); dhcp_go(n); d->next = now_ns() + 1000000000ull; return; }
    if (ty != 5 || (d->st != D_ASK && d->st != D_RENEW) || !yi || IS_LO(yi) || IS_MC(yi)) return;
    if (!mask) mask = (yi & 255) < 128 ? 0xFF : (yi & 255) < 192 ? 0xFFFF : 0xFFFFFF;
    u64 t = now_ns(); lease = MAX(lease, 60ull); if (!t1 || t1 >= lease) t1 = lease / 2; if (!t2 || t2 <= t1 || t2 >= lease) t2 = lease * 7 / 8; int fresh = n->ip != yi;
    d->st = D_OK; if (srv) d->srv = srv; d->t1 = t + t1 * 1000000000; d->t2 = t + t2 * 1000000000; d->end = t + lease * 1000000000;
    if (fresh || n->mask != mask) { drop_routes(n, 16); nif_addr(n, yi, mask); }
    if (gw) { int have = 0; for (struct route *r = g_routes; r; r = r->next) if (r->n == n && !r->mask && r->gw == gw && r->proto == 16) have = 1; if (!have) { drop_routes(n, 16); route_add(0, 0, gw, yi, n, (n->name[0] == 'w' ? 600 : 100) + nif_ix(n), 16); } }
    if (memcmp(d->dns, dns, 12)) { memcpy(d->dns, dns, 12); dnsnew = 1; }
    if (fresh) { kprintf("[net] %s: %u.%u.%u.%u\n", n->name, yi & 255, yi >> 8 & 255, yi >> 16 & 255, yi >> 24); arp_say(n, 1, 0, yi); }
    net_kick();
}

// ---- in
static void ip_give(struct nif *n, u32 src, u32 dst, u8 proto, u8 *ip, u32 hl, u8 *p, u32 len) {
    raw_in(proto, src, ip, hl + len);
    switch (proto) { case 1: icmp_in(src, dst, p, len); break; case 2: igmp_in(n, p, len); break; case 6: tcp_in(n, src, dst, p, len); break; case 17: udp_in(n, src, dst, p, len); break; default: if (is_ours(dst)) icmp_err(src, 3, 2, ip, hl + len); }
}
static void ip_in(struct nif *n, u8 *p, u32 len) {
    if (len < 20 || p[0] >> 4 != 4) return;
    u32 hl = (p[0] & 15) * 4u, tot = g16(p + 2), src, dst; if (hl < 20 || tot < hl || tot > len || fold(sum(0, p, hl))) return;
    memcpy(&src, p + 12, 4); memcpy(&dst, p + 16, 4); n->rxb += tot; n->rxp++;
    if (IS_MC(src) || src == ~0u || (!n->lo && (IS_LO(src) || IS_LO(dst) || (src && is_ours(src))))) return;      // nobody out there is us
    if (n->b && wg_ip() && dst == wg_ip()) return;                                                                          // and nobody on this side of the tunnel gets to ask about the other
    if (!n->ip && !n->lo) { u32 k = tot - hl; if (p[9] == 17 && k >= 8 && !(g16(p + 6) & 0x3FFF) && g16(p + hl + 2) == 68) dhcp_in(n, p + hl + 8, k - 8); return; }
    if (!is_ours(dst) && dst != ~0u && dst != (n->ip | ~n->mask) && !(IS_MC(dst) && mc_in(dst, n))) return;
    if (p[9] == 17 && !n->lo && tot - hl >= 8 && !(g16(p + 6) & 0x3FFF) && g16(p + hl) == 67 && g16(p + hl + 2) == 68) { dhcp_in(n, p + hl + 8, tot - hl - 8); return; }
    if (g16(p + 6) & 0x3FFF) { ip_piece(n, p, hl, p + hl, tot - hl); return; }
    ip_give(n, src, dst, p[9], p, hl, p + hl, tot - hl);
}
void tun_in(struct nif *n, u8 *p, u32 len) { g_box = 0; if (n->up) ip_in(n, p, len); lo_run(); }
void eth_input(struct boltnif *b, const u8 *f, u16 len) {
    if (len < 14) return;
    for (int i = 1; i < NIFS; i++) { struct nif *n = &g_nif[i]; if (!n->on || n->b != b) continue; if (!n->up) return; g_box = 0; u16 ty = g16(f + 12); if (ty == 0x800) ip_in(n, (u8 *)f + 14, len - 14u); else if (ty == 0x806) arp_in(n, f + 14, len - 14u); return; }
}

// ---- lo: what goes out comes back in, once whoever sent it has let go
int g_lossy;
static struct held *loh, **lot = &loh; static int nlo;
static int lo_out(struct nif *n, u8 *p, u32 len, u32 via) {
    (void)via; if (nlo > 4096) return -ENOBUFS;
    u32 luck = g_lossy ? krand() % 1000 : 1000; if (luck < (u32)g_lossy) return 0;       // lossy=20 on the command line: a bad cable for testing, 2% lost, as many doubled and out of order
    struct held *h = kmalloc(sizeof *h + len); h->next = 0; h->len = len; h->box = g_box; memcpy(h->d, p, len);
    if (g_lossy && loh && luck < 2 * (u32)g_lossy) { h->next = loh; loh = h; nlo++; return 0; }
    if (g_lossy && luck < 3 * (u32)g_lossy) { struct held *k = kmalloc(sizeof *k + len); memcpy(k, h, sizeof *k + len); *lot = k; lot = &k->next; nlo++; }
    *lot = h; lot = &h->next; nlo++; n->txb += len; n->txp++; return 0;
}
void lo_run(void) {
    static int in; if (in) return; in = 1; int was = g_box;
    for (int k = 0; loh && k < 256; k++) { struct held *h = loh; if (!(loh = h->next)) lot = &loh; nlo--; g_box = h->box; ip_in(&g_nif[0], h->d, h->len); kfree(h); }
    in = 0; g_box = was; if (loh) net_kick();
}

// ---- the thread that keeps it all going
int g_wlhold;            // Wi-Fi went by itself, and is on its way back
extern int g_deaf; int nic_speed(struct boltnif *b); const char *nic_chip(struct boltnif *b);
static void plug(struct nif *n, int in) { char p[64], v[16]; int mb = in ? nic_speed(n->b) : 0; if (nic_chip(n->b)) { snprintf(v, 16, "%d\n", mb ? mb : -1); snprintf(p, 64, "/sys/class/net/%s/speed", n->name); sys_add(p, v); } snprintf(p, 64, "/sys/class/net/%s/operstate", n->name); sys_add(p, in ? "up\n" : "down\n"); snprintf(p, 64, "/sys/class/net/%s/carrier", n->name); sys_add(p, in ? "1\n" : "0\n"); }
static void add_new(void) {
    for (int k = 1; k < NIFS; k++) if (g_nif[k].on && g_nif[k].b) { struct boltnif *b = netif_list(); while (b && b != g_nif[k].b) b = b->next; if (!b) { struct nif *n = &g_nif[k]; plug(n, 0); dhcp_lost(n); nif_del(n); n->b = 0; static const char *const f[] = { "chip", "speed", "operstate", "carrier", "address", "type", "wireless/status", "wireless", "" }; for (u32 i = 0; i < ARRLEN(f); i++) { char p[64]; snprintf(p, 64, "/sys/class/net/%s%s%s", n->name, f[i][0] ? "/" : "", f[i]); sys_cut(p); } } }      // pulled out
    for (struct boltnif *b = netif_list(); b; b = b->next) {
        if (b->rx_hook) continue;                       // somebody else is using this one
        int k = 1, c = 0; while (k < NIFS && !(g_nif[k].on && g_nif[k].b == b)) k++;
        if (k < NIFS) continue;
        int air = b->name[0] == 'w'; char nm[16], p[64], t[32]; for (int i = 1; i; c++) { snprintf(nm, 16, air ? "wlan%d" : "eth%d", c); for (i = NIFS - 1; i > 0 && !(g_nif[i].on && !strcmp(g_nif[i].name, nm)); i--) { } }      // the first name nobody has
        struct nif *n = nif_new(nm, 1500); if (!n) return;
        n->b = b; n->out = eth_out; memcpy(n->mac, b->mac, 6); n->d.st = D_FIND; net_note(16, n, 0); if (b->link_up) { nif_up(n, 1); dhcp_go(n); }
        snprintf(p, 64, "/sys/class/net/%s/address", nm); snprintf(t, 32, "%02x:%02x:%02x:%02x:%02x:%02x\n", b->mac[0], b->mac[1], b->mac[2], b->mac[3], b->mac[4], b->mac[5]); sys_add(p, t);
        snprintf(p, 64, "/sys/class/net/%s/type", nm); sys_add(p, "1\n"); if (nic_chip(b)) { char c[72]; snprintf(c, 72, "%.70s\n", nic_chip(b)); snprintf(p, 64, "/sys/class/net/%s/chip", nm); sys_add(p, c); } if (air) { snprintf(p, 64, "/sys/class/net/%s/wireless/status", nm); sys_add(p, "0\n"); } plug(n, !air || b->link_up);
    }
}
static void write_dns(void) {
    char t[300] = "";
    if (wg_ip()) { u32 a = g_vdns[0] ? g_vdns[0] : IP4(9, 9, 9, 9), b = g_vdns[1] ? g_vdns[1] : a; snprintf(t, 300, "nameserver %u.%u.%u.%u\nnameserver %u.%u.%u.%u\noptions timeout:3 attempts:3\n", a & 255, a >> 8 & 255, a >> 16 & 255, a >> 24, b & 255, b >> 8 & 255, b >> 16 & 255, b >> 24); sys_add("/run/resolv.conf", t); return; }
    for (int k = 0; k < NIFS; k++) for (int i = 0; i < 3 && g_nif[k].on; i++) { u32 a = g_nif[k].d.dns[i]; u64 l = strlen(t); if (a && l < 200) snprintf(t + l, 300 - l, "nameserver %u.%u.%u.%u\n", a & 255, a >> 8 & 255, a >> 16 & 255, a >> 24); }
    strlcat(t, "nameserver 1.1.1.1\nnameserver 9.9.9.9\noptions timeout:2 attempts:2\n", 300); sys_add("/run/resolv.conf", t);
}
void inet_poll(void) { extern int g_wlirq; if (g_nif[1].on || g_wlirq) net_kick(); }
void net_lock(int how) { g_lock = how; for (int i = 0; i < 128; i++) while (how && at[i].q) { struct held *h = at[i].q; at[i].q = h->next; at[i].nq--; kfree(h); } net_dns(); }
static void net_thread(void *a) {
    (void)a; u64 slow = 0;
    for (;;) {
        kick = 0; g_box = 0; netif_poll_all(); lo_run(); u64 t = now_ns(), w = 100000000;
        if (t >= slow) {
            slow = t + 100000000; add_new(); arp_tick(t); wg_tick(t);
            for (int i = 1; i < NIFS; i++) { struct nif *n = &g_nif[i]; if (!n->on || !n->b) continue; if (n->b->link_up == n->up) { if (n->gone) { n->gone = 0; dhcp_back(n); } continue; }
                if (n->up && n->ip) { if (!n->gone) n->gone = t; if (t - n->gone < (n->name[0] != 'w' ? 6 : g_wlhold ? 15 : 0) * 1000000000ull) continue; }      // a hiccup is no reason to cut everybody's connections
                n->gone = 0; nif_up(n, n->b->link_up); plug(n, n->up); if (n->up) dhcp_go(n); else dhcp_lost(n);
            }
            for (struct reas **q = &rea; *q;) if (t - (*q)->at > 15000000000ull) rea_cut(q); else q = &(*q)->next;
        }
        for (int i = 1; i < NIFS; i++) if (g_nif[i].on && g_nif[i].b) dhcp_tick(&g_nif[i], t);
        if (dnsnew) { dnsnew = 0; write_dns(); }
        if (g_deaf) { static u64 busy, had; u64 now = 0; for (struct boltnif *b = netif_list(); b; b = b->next) now += b->rx_packets; if (now != had) { had = now; busy = t; } w = t - busy < 50000000 ? 200000 : 4000000; }
        if (!kick) sleep_on(&netq, now_ns() + w);
    }
}
void inet_init(void) {
    struct boltnif *b = netif_list(), *x; net_init(); for (; b; b = x) { x = b->next; netif_register(b); }      // USB ones were here first, and starting forgets them
    struct nif *l = nif_new("lo", 65535); l->lo = 1; l->out = lo_out; l->ip = IP4(127, 0, 0, 1); l->mask = 255; l->up = 1; ipid = (u16)krand();
    add_new(); task_new_kernel(net_thread, 0, "net");
}
