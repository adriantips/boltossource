// WireGuard, our end of it: one tunnel to one server, plus the rule about what may leave without it.
// Who it's to and with what key is written to /sys/kernel/thunder/vpn by root, a "name=value" on every line.
#include "crypt.h"
#define netif boltnif
#include "netif.h"
#undef netif
#undef ETH_ALEN
#include "net.h"
#define SEC 1000000000ull
struct sess { int on; u32 me, you; u8 tx[32], rx[32]; u64 born, n, top, seen[32]; };
static struct {
    int on; struct nif *n; u8 priv[32], pub[32], peer[32], psk[32], ss[32], h0[32], c0[32], mk[32], ck[32]; u32 ep; u16 eport, lport; int keep;
    struct sess now, old; u8 hsH[32], hsC[32], eph[32], mac1[16], cookie[16]; u32 hsid; u64 asked, first, ckat, sent, got, need, rx, tx; int tries;
    struct pk { struct pk *next; u32 len; u8 d[]; } *q; int nq; u32 dns[2];
} w;
int g_under, g_lock; u32 g_vdns[2];           // g_lock: 1 nothing gets out but the tunnel, 2 nothing but the I2P router's
static void hmac(u8 o[32], const u8 *k, u32 kl, const u8 *a, u64 an, const u8 *b, u64 bn) { u8 x[64], t[32]; memset(x, 0x36, 64); for (u32 i = 0; i < kl; i++) x[i] ^= k[i]; struct b2s s; b2s_init(&s, 32, 0, 0); b2s_add(&s, x, 64); b2s_add(&s, a, an); b2s_add(&s, b, bn); b2s_end(&s, t); for (int i = 0; i < 64; i++) x[i] ^= 0x36 ^ 0x5C; b2s(o, 32, 0, 0, x, 64, t, 32); }
static void kdf(int n, u8 *a, u8 *b, u8 *c, const u8 ck[32], const u8 *in, u64 len) {
    u8 t[32], o[33], one = 1; hmac(t, ck, 32, in, len, 0, 0); hmac(o, t, 32, &one, 1, 0, 0); u8 a1[32]; memcpy(a1, o, 32);
    if (n > 1) { one = 2; hmac(o, t, 32, a1, 32, &one, 1); if (b) memcpy(b, o, 32); u8 b1[32]; memcpy(b1, o, 32); if (n > 2) { one = 3; hmac(c, t, 32, b1, 32, &one, 1); } } memcpy(a, a1, 32);
}
static void mixh(const void *p, u64 n) { b2s(w.hsH, 32, 0, 0, w.hsH, 32, p, n); }

static void udp(u8 *h, u32 n) {               // h has ROOM in front and eight bytes for the UDP header first
    struct ipo o = { .ttl = 64, .df = 0 }; int was = g_box; g_box = 0; g_under++; struct route *r = route(w.ep, 0);
    if (r) { u32 src = r->src ? r->src : r->n->ip; p16(h, w.lport); p16(h + 2, w.eport); p16(h + 4, (u16)(n + 8)); h[6] = h[7] = 0; u16 c = fold(sum(pseudo(src, w.ep, 17, n + 8), h, n + 8)); if (!c) c = 0xFFFF; memcpy(h + 6, &c, 2); ip_out(src, w.ep, 17, h, n + 8, &o); }
    g_under--; g_box = was; w.tx += n;
}
static void hello(u64 t) {                    // the first of two messages. There's no third
    if (w.asked && t - w.asked < 5 * SEC) return; if (!w.tries++) w.first = t; w.asked = t;
    u8 b[ROOM + 8 + 148] = { 0 }, *m = b + ROOM + 8, k[32], d[32]; memcpy(w.hsC, w.c0, 32); memcpy(w.hsH, w.h0, 32); krand_bytes(w.eph, 32); do krand_bytes(&w.hsid, 4); while (!w.hsid || w.hsid == w.now.me || w.hsid == w.old.me);
    m[0] = 1; memcpy(m + 4, &w.hsid, 4); static const u8 nine[32] = { 9 }; x25519(m + 8, w.eph, nine); kdf(1, w.hsC, 0, 0, w.hsC, m + 8, 32); mixh(m + 8, 32);
    x25519(d, w.eph, w.peer); kdf(2, w.hsC, k, 0, w.hsC, d, 32); memcpy(m + 40, w.pub, 32); seal(k, 0, w.hsH, 32, m + 40, 32); mixh(m + 40, 48);
    kdf(2, w.hsC, k, 0, w.hsC, w.ss, 32); u64 now = wall_ns(); static u64 lastw; if (now <= lastw) now = lastw + 1; lastw = now; u64 s = __builtin_bswap64((1ull << 62) + 10 + now / SEC); memcpy(m + 88, &s, 8); p32(m + 96, (u32)(now % SEC)); seal(k, 0, w.hsH, 32, m + 88, 12); mixh(m + 88, 28);
    b2s(m + 116, 16, w.mk, 32, m, 116, 0, 0); memcpy(w.mac1, m + 116, 16); if (w.ckat && t - w.ckat < 120 * SEC) b2s(m + 132, 16, w.cookie, 16, m, 132, 0, 0); udp(b + ROOM, 148);
}
static void push(struct sess *s, const u8 *p, u32 n) {
    u32 pad = MIN((n + 15) & ~15u, (u32)w.n->mtu); if (pad < n) pad = n; u8 *b = kmalloc(ROOM + 8 + 16 + pad + 16), *m = b + ROOM + 8; m[0] = 4; m[1] = m[2] = m[3] = 0; memcpy(m + 4, &s->you, 4); memcpy(m + 8, &s->n, 8);
    if (n) memcpy(m + 16, p, n); memset(m + 16 + n, 0, pad - n); seal(s->tx, s->n++, 0, 0, m + 16, pad); udp(b + ROOM, 32 + pad); kfree(b); w.sent = now_ns(); if (n) w.need = w.need ? w.need : w.sent;
}
static int wg_out(struct nif *n, u8 *p, u32 len, u32 via) {
    (void)via; if (!w.on) return -ENETUNREACH; u64 t = now_ns(); n->txb += len; n->txp++;
    if (w.now.on && t - w.now.born > 120 * SEC) hello(t);
    if (w.now.on && t - w.now.born < 180 * SEC) { push(&w.now, p, len); return 0; }
    if (w.nq < 64) { struct pk *k = kmalloc(sizeof *k + len), **q = &w.q; k->next = 0; k->len = len; memcpy(k->d, p, len); while (*q) q = &(*q)->next; *q = k; w.nq++; }
    hello(t); return 0;
}
static void empty(void) { while (w.q) { struct pk *k = w.q; w.q = k->next; kfree(k); } w.nq = 0; }
static void reply(u8 *m, u32 n) {
    u32 id; memcpy(&id, m + 8, 4); if (n != 92 || !w.hsid || id != w.hsid) return; u8 t[16], C[32], H[32], k[32], d[32], tau[32], e[16]; b2s(t, 16, w.ck, 32, m, 60, 0, 0); if (memcmp(t, m + 60, 16)) return;
    memcpy(C, w.hsC, 32); memcpy(H, w.hsH, 32); kdf(1, C, 0, 0, C, m + 12, 32); b2s(H, 32, 0, 0, H, 32, m + 12, 32); x25519(d, w.eph, m + 12); kdf(1, C, 0, 0, C, d, 32); x25519(d, w.priv, m + 12); kdf(1, C, 0, 0, C, d, 32);
    kdf(3, C, tau, k, C, w.psk, 32); b2s(H, 32, 0, 0, H, 32, tau, 32); memcpy(e, m + 44, 16); if (unseal(k, 0, H, 32, e, 0)) return;
    w.old = w.now; memset(&w.now, 0, sizeof w.now); w.now.on = 1; w.now.me = w.hsid; memcpy(&w.now.you, m + 4, 4); kdf(2, w.now.tx, w.now.rx, 0, C, 0, 0); w.now.born = w.got = now_ns(); w.hsid = 0; w.tries = 0; w.asked = 0; w.need = 0; memset(w.eph, 0, 32);
    if (!w.q) push(&w.now, 0, 0); while (w.q) { struct pk *p = w.q; w.q = p->next; push(&w.now, p->d, p->len); kfree(p); } w.nq = 0;      // the server waits for a first packet before it says anything
}
static void data(u8 *m, u32 n) {
    u32 id; u64 c; if (n < 32) return; memcpy(&id, m + 4, 4); memcpy(&c, m + 8, 8); struct sess *s = w.now.on && id == w.now.me ? &w.now : w.old.on && id == w.old.me ? &w.old : 0; u64 t = now_ns(); if (!s || t - s->born > 180 * SEC || c > ~0ull - 8192) return;
    if (c + 1984 < s->top || (c <= s->top && s->seen[c >> 6 & 31] >> (c & 63) & 1)) return; if (unseal(s->rx, c, 0, 0, m + 16, n - 32)) return;
    if (c > s->top) { for (u64 i = s->top / 64 + 1, k = 0; i <= c / 64 && k < 32; i++, k++) s->seen[i & 31] = 0; s->top = c; } s->seen[c >> 6 & 31] |= 1ull << (c & 63);
    w.got = t; w.need = 0; w.rx += n; u8 *p = m + 16; u32 l = n - 32; if (l < 20) return; u32 k = g16(p + 2); if (p[0] >> 4 != 4 || k > l || k < 20) return; if (t - w.sent > 10 * SEC && w.now.on) push(&w.now, 0, 0); tun_in(w.n, p, k);
}
// Something came in from outside. 1: it was ours
int wg_in(u32 src, u16 sp, u16 dp, u8 *m, u32 n) {
    if (!w.on || src != w.ep || sp != w.eport || dp != w.lport) return 0;
    if (n < 4 || m[1] | m[2] | m[3]) return 1;
    if (m[0] == 2) reply(m, n); else if (m[0] == 4) data(m, n);
    else if (m[0] == 3 && n == 64) { u32 id; u8 k[32]; memcpy(&id, m + 4, 4); if (id == w.hsid && w.hsid) { b2s(k, 32, 0, 0, "cookie--", 8, w.peer, 32); if (!xunseal(k, m + 8, w.mac1, 16, m + 32, 16)) { memcpy(w.cookie, m + 32, 16); w.ckat = now_ns(); } } }
    return 1;
}
void wg_tick(u64 t) {
    if (!w.on) return; g_box = 0;
    if (w.tries && t - w.asked >= 5 * SEC) { if (t - w.first > 90 * SEC && !w.keep) { w.tries = 0; empty(); } else hello(t); }
    if (w.need && t - w.need > 15 * SEC && !w.tries) { w.need = 0; hello(t); }                                   // we talk, nobody answers: the keys may have gone stale
    if (w.keep && t - w.sent > (u64)w.keep * SEC) { if (w.now.on && t - w.now.born < 180 * SEC) push(&w.now, 0, 0); else hello(t); }
    if (w.now.on && w.keep && t - w.now.born > 120 * SEC) hello(t);
}
u32 wg_ip(void) { return w.on ? w.n->ip : 0; }

static void down(void) { if (!w.on) return; w.on = 0; empty(); nif_del(w.n); memset(&w, 0, sizeof w); g_vdns[0] = g_vdns[1] = 0; net_dns(); }
static int hexv(const char *s, u8 *o, int n) { for (int i = 0; i < n * 2; i++) { char c = s[i]; int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; if (v < 0) return -1; o[i / 2] = (u8)(i & 1 ? o[i / 2] | v : v << 4); } return 0; }
static const char *ipv(const char *s, u32 *o) { u32 v = 0; for (int i = 0; i < 4; i++) { u32 k = 0; int d = 0; while (*s >= '0' && *s <= '9' && d < 3) { k = k * 10 + (u32)(*s++ - '0'); d++; } if (!d || k > 255 || (i < 3 && *s++ != '.')) return 0; v |= k << (8 * i); } *o = v; return s; }
extern void sys_add(const char *path, const char *text); void net_lock(int how);
static long up(char *t) {
    static u8 bad = 2; if (bad == 2) bad = (u8)(crypt_test() != 0); if (bad) { kprintf("[vpn] the sums don't add up on this machine\n"); return -EIO; }
    u8 priv[32], peer[32], psk[32] = { 0 }; u32 ip = 0, ep = 0, dns[2] = { 0 }, net[16], mk[16]; int have = 0, nn = 0, keep = 0, port = 0, nd = 0, mtu = 1420;
    for (char *l = t, *e; *l; l = e) {
        e = l; while (*e && *e != '\n') e++; if (*e) *e++ = 0; char *v = l; while (*v && *v != '=') v++; if (!*v) continue; *v++ = 0; const char *r;
        if (!strcmp(l, "key")) { if (hexv(v, priv, 32)) return -EINVAL; have |= 1; } else if (!strcmp(l, "peer")) { if (hexv(v, peer, 32)) return -EINVAL; have |= 2; } else if (!strcmp(l, "psk")) { if (hexv(v, psk, 32)) return -EINVAL; }
        else if (!strcmp(l, "ip")) { if (!ipv(v, &ip)) return -EINVAL; } else if (!strcmp(l, "at")) { if (!(r = ipv(v, &ep)) || *r != ':') return -EINVAL; port = atoi(r + 1); }
        else if (!strcmp(l, "dns")) { if (nd < 2 && ipv(v, &dns[nd])) nd++; } else if (!strcmp(l, "keep")) keep = atoi(v); else if (!strcmp(l, "mtu")) mtu = atoi(v);
        else if (!strcmp(l, "net")) { if (nn > 13 || !(r = ipv(v, &net[nn])) || *r != '/') return -EINVAL; int n = atoi(r + 1); if (n < 0 || n > 32) return -EINVAL; mk[nn++] = n ? H32(~0u << (32 - n)) : 0; }
    }
    if (have != 3 || !ip || !ep || port < 1 || port > 65535 || !nn || mtu < 576 || mtu > 1420) return -EINVAL;
    down(); struct nif *n = nif_new("wg0", mtu); if (!n) return -ENOSPC;
    w.on = 1; w.n = n; n->tun = 1; n->out = wg_out; memcpy(w.priv, priv, 32); memcpy(w.peer, peer, 32); memcpy(w.psk, psk, 32); w.ep = ep; w.eport = (u16)port; w.lport = (u16)(20000 + krand() % 12000); w.keep = MIN(MAX(keep, 0), 600);
    static const u8 nine[32] = { 9 }; x25519(w.pub, w.priv, nine); x25519(w.ss, w.priv, w.peer); b2s(w.c0, 32, 0, 0, "Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s", 37, 0, 0); b2s(w.h0, 32, 0, 0, w.c0, 32, "WireGuard v1 zx2c4 Jason@zx2c4.com", 34); b2s(w.h0, 32, 0, 0, w.h0, 32, w.peer, 32); b2s(w.mk, 32, 0, 0, "mac1----", 8, w.peer, 32); b2s(w.ck, 32, 0, 0, "mac1----", 8, w.pub, 32);
    nif_addr(n, ip, ~0u); nif_up(n, 1); for (int i = 0; i < nn; i++) if (!mk[i]) { route_add(0, H32(0x80000000u), 0, ip, n, 0, 3); route_add(128, H32(0x80000000u), 0, ip, n, 0, 3); } else route_add(net[i], mk[i], 0, ip, n, 0, 3);      // two halves beat one whole, so the way out underneath stays as it is
    g_vdns[0] = dns[0]; g_vdns[1] = dns[1]; net_dns(); memset(priv, 0, 32); hello(now_ns()); lo_run(); return 0;
}
static long v_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = u->left; if (n > 4000) return -EINVAL; char *t = kmalloc(n + 1); if (uio_get(u, t, n) != (long)n) { kfree(t); return -EFAULT; } t[n] = 0; long r = 0;
    if (!strncmp(t, "off", 3)) down(); else if (!strncmp(t, "lock", 4)) net_lock(g_lock | 1); else if (!strncmp(t, "unlock", 6)) net_lock(g_lock & ~1); else r = up(t);
    memset(t, 0, n); kfree(t); return r ? r : (long)n;
}
static long v_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char b[300]; u64 t = now_ns(); int fresh = w.on && w.now.on && t - w.now.born < 180 * SEC;
    int n = snprintf(b, 300, "state=%s\nlock=%d\n", !w.on ? "off" : fresh ? "on" : "waiting", g_lock & 1); if (w.on) n += snprintf(b + n, (u64)(300 - n), "server=%u.%u.%u.%u:%u\nip=%u.%u.%u.%u\nrx=%lu\ntx=%lu\nheard=%ld\n", w.ep & 255, w.ep >> 8 & 255, w.ep >> 16 & 255, w.ep >> 24, w.eport, w.n->ip & 255, w.n->ip >> 8 & 255, w.n->ip >> 16 & 255, w.n->ip >> 24, w.rx, w.tx, w.got ? (long)((t - w.got) / SEC) : -1L);
    if (*pos >= (u64)n) return 0; long r = uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; return r;
}
const struct fops vpn_fops = { .read = v_rd, .write = v_wr };

// ---- the veil: nothing gets out but the I2P router, which has a user of its own. Everybody else's connections end up at a port of ours
u32 g_vuid; u16 g_vport;
static long l_wr(struct file *f, struct uio *u, u64 *pos) {      // "uid port", or "uid 0" to only shut the door, or "off"
    (void)f; (void)pos; if (cur->p->euid || cur->p->un) return -EPERM; char b[40] = { 0 }; u64 n = MIN(u->left, 39ull); if (uio_get(u, b, n) != (long)n) return -EFAULT;
    if (!strncmp(b, "off", 3)) { g_vport = 0; g_vuid = 0; net_lock(g_lock & ~2); return (long)n; }
    int id = atoi(b), p = 0; const char *c = b; while (*c && *c != ' ') c++; if (*c) p = atoi(c + 1); if (id < 1 || p < 0 || p > 65535) return -EINVAL; g_vuid = (u32)id; g_vport = (u16)p; net_lock(g_lock | 2); return (long)n;
}
static long l_rd(struct file *f, struct uio *u, u64 *pos) { (void)f; char b[60]; int n = g_lock & 2 ? snprintf(b, 60, "on\nuid=%u\nport=%u\n", g_vuid, g_vport) : snprintf(b, 60, "off\n"); if (*pos >= (u64)n) return 0; long r = uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; return r; }
const struct fops veil_fops = { .read = l_rd, .write = l_wr };
