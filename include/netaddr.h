#pragma once
#include <stdint.h>
#include "net6.h"

#define NET_AF_INET   4
#define NET_AF_INET6  6

typedef struct {
    uint8_t  af;
    uint32_t v4;
    ip6_addr v6;
} netaddr;

#define NETADDR_STRLEN 46

static inline int netaddr_is_v6(const netaddr *a) { return a && a->af == NET_AF_INET6; }
static inline int netaddr_is_v4(const netaddr *a) { return a && a->af == NET_AF_INET;  }

netaddr netaddr_v4(uint32_t ip);
netaddr netaddr_v6(const ip6_addr *a);

int  netaddr_equal(const netaddr *a, const netaddr *b);
int  netaddr_is_unspecified(const netaddr *a);

int  netaddr_parse(const char *s, netaddr *out);
void netaddr_format(const netaddr *a, char *out);
