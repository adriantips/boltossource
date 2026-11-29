#include <stdint.h>
#include "net.h"
#include "net6.h"
#include "netif.h"
#include "netcfg.h"
#include "pit.h"
#include "string.h"

__attribute__((weak)) int dns_blocked(const char *host) { (void)host; return 0; }

#define DNS_TYPE_A     1
#define DNS_TYPE_AAAA 28

static netaddr           dns_result;
static volatile int      dns_done;
static volatile uint16_t dns_want_id;
static volatile uint16_t dns_want_type;
static volatile uint32_t dns_ttl;

#define DNS_CACHE_N    16
#define DNS_NAME_MAX   64
#define DNS_TTL_MIN    30u
#define DNS_TTL_MAX    3600u

struct dns_entry {
    char     name[DNS_NAME_MAX];
    netaddr  addr;
    uint64_t expires_tick;
};
static struct dns_entry cache[DNS_CACHE_N];
static int              cache_next;

static int name_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return 0;
    }
    return *a == 0 && *b == 0;
}

static int cache_get(const char *host, uint8_t af, netaddr *out) {
    for (int i = 0; i < DNS_CACHE_N; i++) {
        if (cache[i].addr.af != af || !name_eq(cache[i].name, host)) continue;
        if (pit_ticks() >= cache[i].expires_tick) { cache[i].addr.af = 0; return 0; }
        *out = cache[i].addr;
        return 1;
    }
    return 0;
}

static void cache_put(const char *host, const netaddr *a, uint32_t ttl_secs) {
    if (!a || !a->af || netaddr_is_unspecified(a)) return;
    if (ttl_secs < DNS_TTL_MIN) ttl_secs = DNS_TTL_MIN;
    if (ttl_secs > DNS_TTL_MAX) ttl_secs = DNS_TTL_MAX;

    int slot = -1;
    for (int i = 0; i < DNS_CACHE_N && slot < 0; i++)
        if (!cache[i].addr.af ||
            (cache[i].addr.af == a->af && name_eq(cache[i].name, host))) slot = i;
    if (slot < 0) { slot = cache_next; cache_next = (cache_next + 1) % DNS_CACHE_N; }

    strncpy(cache[slot].name, host, DNS_NAME_MAX - 1);
    cache[slot].name[DNS_NAME_MAX - 1] = 0;
    cache[slot].addr         = *a;
    cache[slot].expires_tick = pit_ticks() + (uint64_t)ttl_secs * 1000ull;
}

void dns_cache_flush(void) {
    for (int i = 0; i < DNS_CACHE_N; i++) cache[i].addr.af = 0;
}

int dns_cache_dump(int i, const char **name, netaddr *addr, uint32_t *secs_left) {
    if (i < 0 || i >= DNS_CACHE_N || !cache[i].addr.af) return 0;
    uint64_t now = pit_ticks();
    *name = cache[i].name;
    *addr = cache[i].addr;
    *secs_left = now >= cache[i].expires_tick ? 0
               : (uint32_t)((cache[i].expires_tick - now) / 1000ull);
    return 1;
}

static int encode_qname(const char *host, uint8_t *out) {
    int o = 0;
    const char *s = host;
    while (*s) {
        const char *dot = s;
        while (*dot && *dot != '.') dot++;
        int seglen = (int)(dot - s);
        if (seglen <= 0 || seglen > 63) return -1;
        out[o++] = (uint8_t)seglen;
        for (int i = 0; i < seglen; i++) out[o++] = (uint8_t)s[i];
        s = (*dot == '.') ? dot + 1 : dot;
    }
    out[o++] = 0;
    return o;
}

static uint32_t skip_name(const uint8_t *msg, uint32_t len, uint32_t off) {
    while (off < len) {
        uint8_t b = msg[off];
        if ((b & 0xC0) == 0xC0) return off + 2;
        if (b == 0) return off + 1;
        off += 1u + b;
    }
    return len;
}

static void dns_recv(const netaddr *src, uint16_t sport, const uint8_t *msg, uint16_t len) {
    (void)src; (void)sport;
    if (len < 12) return;
    uint16_t id = (uint16_t)((msg[0] << 8) | msg[1]);
    if (id != dns_want_id) return;
    uint16_t qd = (uint16_t)((msg[4] << 8) | msg[5]);
    uint16_t an = (uint16_t)((msg[6] << 8) | msg[7]);
    if ((msg[3] & 0x0F) != 0) { dns_done = 1; return; }

    uint32_t off = 12;
    for (uint16_t i = 0; i < qd; i++) off = skip_name(msg, len, off) + 4;

    for (uint16_t i = 0; i < an && off + 10 <= len; i++) {
        off = skip_name(msg, len, off);
        if (off + 10 > len) break;
        uint16_t type   = (uint16_t)((msg[off] << 8) | msg[off + 1]);
        uint16_t rdlen  = (uint16_t)((msg[off + 8] << 8) | msg[off + 9]);
        uint32_t rdata  = off + 10;
        int match = (type == DNS_TYPE_A    && dns_want_type == DNS_TYPE_A &&
                     rdlen == 4  && rdata + 4  <= len) ||
                    (type == DNS_TYPE_AAAA && dns_want_type == DNS_TYPE_AAAA &&
                     rdlen == 16 && rdata + 16 <= len);
        if (match) {
            if (type == DNS_TYPE_A) {
                dns_result = netaddr_v4(
                    ((uint32_t)msg[rdata] << 24) | ((uint32_t)msg[rdata + 1] << 16) |
                    ((uint32_t)msg[rdata + 2] << 8) | (uint32_t)msg[rdata + 3]);
            } else {
                ip6_addr a;
                memcpy(a.b, msg + rdata, 16);
                dns_result = netaddr_v6(&a);
            }
            dns_ttl    = ((uint32_t)msg[off + 4] << 24) | ((uint32_t)msg[off + 5] << 16) |
                         ((uint32_t)msg[off + 6] << 8)  |  (uint32_t)msg[off + 7];
            dns_done = 1;
            return;
        }
        off = rdata + rdlen;
    }
    dns_done = 1;
}

static int dns_query(const char *host, uint16_t qtype, netaddr *out, uint32_t timeout_ms) {
    struct netif *nif = netif_default();
    if (!nif) return 0;

    uint8_t q[300];
    static uint16_t seq = 0x1000;
    uint16_t id = ++seq;
    q[0] = id >> 8; q[1] = id & 0xFF;
    q[2] = 0x01; q[3] = 0x00;
    q[4] = 0; q[5] = 1;
    q[6] = q[7] = q[8] = q[9] = q[10] = q[11] = 0;
    int qn = encode_qname(host, q + 12);
    if (qn < 0) return 0;
    int o = 12 + qn;
    q[o++] = (uint8_t)(qtype >> 8); q[o++] = (uint8_t)qtype;
    q[o++] = 0; q[o++] = 1;

    uint16_t sport = 50000 + (id & 0x0FFF);
    dns_done = 0; dns_ttl = 0; dns_want_id = id; dns_want_type = qtype;
    memset(&dns_result, 0, sizeof dns_result);
    udp_listen(sport, dns_recv);

    int got = 0;
    for (int attempt = 0; attempt < 3 && !got; attempt++) {
        udp_send(nif, net_dns, sport, 53, q, (uint16_t)o);
        uint64_t start = pit_ticks();
        while (pit_ticks() - start < timeout_ms / 3 + 1) {
            netif_poll_all();
            if (dns_done) { got = 1; break; }
            __asm__ volatile("hlt");
        }
    }

    udp_unlisten(sport);
    if (!got || !dns_result.af || netaddr_is_unspecified(&dns_result)) return 0;
    *out = dns_result;
    cache_put(host, out, dns_ttl);
    return 1;
}

int dns_resolve(const char *host, uint32_t *ip_out, uint32_t timeout_ms) {
    if (!host || !host[0] || !ip_out) return 0;

    int ok = 0;
    uint32_t lit = net_parse_ipv4(host, &ok);
    if (ok) { *ip_out = lit; return 1; }

    if (dns_blocked(host)) return 0;

    uint32_t hip = netcfg_hosts_lookup(host);
    if (hip) { *ip_out = hip; return 1; }

    netaddr a;
    if (cache_get(host, NET_AF_INET, &a) || dns_query(host, DNS_TYPE_A, &a, timeout_ms)) {
        *ip_out = a.v4;
        return 1;
    }
    return 0;
}

int dns_resolve6(const char *host, ip6_addr *out, uint32_t timeout_ms) {
    if (!host || !host[0] || !out) return 0;
    if (ip6_parse(host, out)) return 1;
    if (dns_blocked(host)) return 0;

    netaddr a;
    if (cache_get(host, NET_AF_INET6, &a) || dns_query(host, DNS_TYPE_AAAA, &a, timeout_ms)) {
        ip6_copy(out, &a.v6);
        return 1;
    }
    return 0;
}

int dns_resolve_addr(const char *host, netaddr *out, uint32_t timeout_ms) {
    if (!host || !host[0] || !out) return 0;

    if (netaddr_parse(host, out)) return 1;
    if (dns_blocked(host)) return 0;

    uint32_t hip = netcfg_hosts_lookup(host);
    if (hip) { *out = netaddr_v4(hip); return 1; }

    uint16_t first  = net_ip ? DNS_TYPE_A : DNS_TYPE_AAAA;
    uint16_t second = net_ip ? DNS_TYPE_AAAA : DNS_TYPE_A;
    uint8_t  af1    = first  == DNS_TYPE_A ? NET_AF_INET : NET_AF_INET6;
    uint8_t  af2    = second == DNS_TYPE_A ? NET_AF_INET : NET_AF_INET6;

    if (cache_get(host, af1, out)) return 1;
    if (cache_get(host, af2, out)) return 1;
    if (dns_query(host, first,  out, timeout_ms)) return 1;
    if (!net6_have_addr && second == DNS_TYPE_AAAA) return 0;
    return dns_query(host, second, out, timeout_ms);
}
