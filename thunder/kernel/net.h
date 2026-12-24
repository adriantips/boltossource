#pragma once
#include "sock.h"
// The network, all ours. Addresses stay in wire order, ports and sequence numbers in ours. Everything runs under the big lock, except long copies to and from programs.
static inline u16 H16(u16 v) { return (u16)(v << 8 | v >> 8); }
static inline u32 H32(u32 v) { return __builtin_bswap32(v); }
static inline u16 g16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static inline u32 g32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static inline void p16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static inline void p32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
#define IP4(a, b, c, d) ((u32)(a) | (u32)(b) << 8 | (u32)(c) << 16 | (u32)(d) << 24)
#define IS_LO(ip) (((ip) & 255) == 127)
#define IS_MC(ip) (((ip) & 0xF0) == 0xE0)
#define ROOM 64                                     // in front of every packet we build, for the headers of those below

struct boltnif;
struct dhcp { int st, tries; u32 xid, srv, want, dns[3]; u64 next, t0, t1, t2, end; };
struct nif {
    int on, up, lo, tun, mtu; char name[16]; u8 mac[6]; u32 ip, mask; struct boltnif *b; struct dhcp d; u64 gone;
    int (*out)(struct nif *n, u8 *p, u32 len, u32 via); void *priv; u64 rxb, rxp, txb, txp;
};
#define NIFS 8
extern int g_box;                                   // whose network this is about, 0 is the real one. A box only has a loopback, and hears nobody else's
extern struct nif g_nif[NIFS];                      // [0] is lo. An interface's index is its place here plus one
struct route { struct route *next; u32 dst, mask, gw, src; int metric, proto; struct nif *n; };
extern struct route *g_routes;
struct nif *nif_new(const char *name, int mtu); void nif_del(struct nif *n), nif_addr(struct nif *n, u32 ip, u32 mask), nif_up(struct nif *n, int up);
int nif_ix(struct nif *n); struct nif *nif_find(const char *name);
struct route *route(u32 dst, struct nif *only);
long route_add(u32 dst, u32 mask, u32 gw, u32 src, struct nif *n, int metric, int proto), route_del(u32 dst, u32 mask, u32 gw, struct nif *n);
int is_ours(u32 ip);
u64 sum(u64 s, const void *p, u64 n); u16 fold(u64 s); u64 pseudo(u32 src, u32 dst, u8 proto, u32 len);
// p has ROOM in front of it, len is what comes after the IP header. src 0: ours to pick
struct ipo { u8 ttl, tos, own; int df; struct nif *only; };
long ip_out(u32 src, u32 dst, u8 proto, u8 *p, u32 len, const struct ipo *o), ip_raw(u8 *p, u32 len, struct nif *only);
void lo_run(void), icmp_err(u32 to, u8 type, u8 code, const u8 *ip, u32 len);
long mc_join(u32 grp, struct nif *n), mc_leave(u32 grp, struct nif *n);
// ---- the tunnel, and what may leave without it. See wg.c
extern int g_under, g_lock; extern u32 g_vdns[2], g_vuid; extern u16 g_vport;
int wg_in(u32 src, u16 sp, u16 dp, u8 *m, u32 n); void wg_tick(u64 t), net_lock(int how), tun_in(struct nif *n, u8 *p, u32 len); u32 wg_ip(void);
static inline int shut(struct nif *n, const struct ipo *o) { return g_lock && !g_under && !n->lo && ((g_lock & 2 && !(o && o->own)) || (g_lock & 1 && n->b)); }
void net_note(int what, struct nif *n, struct route *r);      // netlink listeners like to know: 16/17 link, 20/21 address, 24/25 route
void net_dns(void), net_kick(void);

// ---- sockets
struct dg { struct dg *next; u32 a; u16 port; u32 len; u8 d[]; };
struct isock {
    struct sock s; struct tcb *t; struct isock *hn; u32 lip, rip, oip; u16 lp, rp, oport; int bound, conn, err, shut, listening;
    struct dg *h, *tl; int ndg; u64 rxq; struct waitq rq, wq;
    struct isock *pend, *pnext; int npend, backlog;
    u64 rto, sto; int box, reuse, share, nodelay, cork, keep, kidle, kintv, kcnt, linger, raw, echo, hdrincl, usertmo; struct ipo o;
};
void udp_in(struct nif *n, u32 src, u32 dst, const u8 *h, u32 len), raw_in(u8 proto, u32 src, const u8 *ip, u32 len), udp_err(u32 dst, u16 dp, u32 src, u16 sp, int err);
struct isock *port_find(int type, u32 dst, u16 port, u32 src, u16 sp), *isock_new(int type, int proto);
int port_pick(struct isock *s, u32 rip, u16 rp);

// ---- tcp
enum { CLOSED, SYN_SENT, SYN_RCVD, ESTAB, FIN1, FIN2, CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT };
struct rng { u32 a, b; };
struct tcb {
    struct tcb *hn; struct isock *s, *ls; int st, box; u32 lip, rip; u16 lp, rp; struct ipo o;
    u32 una, nxt, max, wnd, wl1, wl2, wmax; u8 ss, rs, wsok, sackok, tsok; u32 tsr, mss, acked;
    u32 rnx, radv, finat; int hasfin, eof, finq, nack, quick;
    u8 *sb, *rb; u32 scap, soff, sq, rcap, roff, rq; int swr, rrd; struct rng oo[16], sk[32]; int noo, nsk; u32 ood;
    u32 cw, sst, recover, rxt; int rec, dup, tlp; u32 wm, wk; u64 wt;
    u64 srtt, rvar, rto; int back, probes; u32 rtseq; u64 rtat;
    u64 at_rx, at_ack, at_tlp, at_push, at_end, at_keep, heard; struct timer tm;
    u64 dr_at; u32 dr_n;
};
long tcp_connect(struct isock *s, u32 src, u32 dst, u16 port), tcp_send(struct isock *s, struct msg *m, int nb), tcp_recv(struct isock *s, struct msg *m, int nb);
void tcp_in(struct nif *n, u32 src, u32 dst, u8 *h, u32 len), tcp_err(u32 dst, u16 dp, u32 src, u16 sp, u32 seq, int err, u32 mtu), tcp_shut(struct isock *s), tcp_close(struct isock *s), tcp_unlisten(struct isock *s), tcp_push(struct tcb *t);
struct tcb *tcb_find(u32 lip, u16 lp, u32 rip, u16 rp), *tcb_next(struct tcb *t);
u32 tcp_room(struct tcb *t); void tcp_opts(struct isock *s);
int tcp_busy(u16 lp, u32 lip);
