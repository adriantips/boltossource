#pragma once
#include <stdint.h>
#include "netif.h"

#define ETHERTYPE_IPV6  0x86DD
#define IPPROTO_ICMPV6  58
#define IP6_HDR_LEN     40

struct eth_hdr;

typedef struct { uint8_t b[16]; } ip6_addr;

#define ICMP6_ECHO_REQUEST   128
#define ICMP6_ECHO_REPLY     129
#define ICMP6_ROUTER_SOLICIT 133
#define ICMP6_ROUTER_ADVERT  134
#define ICMP6_NEIGH_SOLICIT  135
#define ICMP6_NEIGH_ADVERT   136

#define ND_OPT_SOURCE_LLADDR 1
#define ND_OPT_TARGET_LLADDR 2
#define ND_OPT_PREFIX_INFO   3
#define ND_OPT_MTU           5

struct ip6_hdr {
    uint32_t ver_tc_flow;
    uint16_t payload_len;
    uint8_t  next_hdr;
    uint8_t  hop_limit;
    uint8_t  src[16];
    uint8_t  dst[16];
} __attribute__((packed));

struct icmp6_hdr {
    uint8_t  type, code;
    uint16_t checksum;
} __attribute__((packed));

extern ip6_addr net6_link;
extern ip6_addr net6_addr;
extern ip6_addr net6_gw;
extern int      net6_prefix_len;
extern int      net6_have_addr;
extern int      net6_have_gw;

int  ip6_is_zero(const ip6_addr *a);
int  ip6_equal(const ip6_addr *a, const ip6_addr *b);
int  ip6_is_multicast(const ip6_addr *a);
int  ip6_is_link_local(const ip6_addr *a);
void ip6_copy(ip6_addr *dst, const ip6_addr *src);
void ip6_zero(ip6_addr *a);

int  ip6_parse(const char *s, ip6_addr *out);
void ip6_format(const ip6_addr *a, char *out);

void ip6_multicast_mac(const ip6_addr *a, uint8_t mac_out[6]);
void ip6_solicited_node(const ip6_addr *a, ip6_addr *out);

void ip6_init(struct netif *nif);
int  ip6_output(struct netif *nif, const ip6_addr *dst, uint8_t next_hdr,
                const void *payload, uint16_t len);
const ip6_addr *ip6_source_for(const ip6_addr *dst);
int  ip6_nexthop(const ip6_addr *dst, ip6_addr *out);
int  ip6_output_from(struct netif *nif, const ip6_addr *src, const ip6_addr *dst,
                     uint8_t next_hdr, const void *payload, uint16_t len,
                     uint8_t hop_limit);
void ip6_input(struct netif *nif, const uint8_t *pkt, uint16_t len,
               const struct eth_hdr *eth);
int  ip6_is_ours(const ip6_addr *a);

uint16_t ip6_checksum(const ip6_addr *src, const ip6_addr *dst, uint8_t next_hdr,
                      const void *payload, uint32_t len);

void icmp6_input(struct netif *nif, const ip6_addr *src, const ip6_addr *dst,
                 const uint8_t *pkt, uint16_t len);
int  icmp6_echo_send(struct netif *nif, const ip6_addr *dst, uint16_t id, uint16_t seq);
int  icmp6_wait_reply(uint16_t id, uint16_t seq, uint32_t timeout_ms);

void nd6_input(struct netif *nif, const ip6_addr *src, const ip6_addr *dst,
               const uint8_t *pkt, uint16_t len);
int  nd6_lookup(const ip6_addr *a, uint8_t mac_out[6]);
void nd6_cache_put(const ip6_addr *a, const uint8_t mac[6]);
void nd6_solicit(struct netif *nif, const ip6_addr *target);
int  nd6_resolve(struct netif *nif, const ip6_addr *a, uint8_t mac_out[6],
                 uint32_t timeout_ms);
int  nd6_cache_dump(int i, ip6_addr *addr, uint8_t mac_out[6]);

int  nd6_autoconfigure(struct netif *nif, uint32_t timeout_ms);
int  nd6_dad(struct netif *nif, const ip6_addr *a, uint32_t timeout_ms);
