#pragma once
#include <stdint.h>
#include "netaddr.h"

struct tls_conn;

struct tls_conn *tls_connect_addr(const netaddr *dst, uint16_t port,
                                  const char *sni, uint32_t timeout_ms);
struct tls_conn *tls_connect(uint32_t dst_ip, uint16_t port,
                             const char *sni, uint32_t timeout_ms);

int  tls_send(struct tls_conn *c, const void *data, uint32_t len);
int  tls_recv(struct tls_conn *c, void *buf, uint32_t cap, uint32_t timeout_ms);
void tls_close(struct tls_conn *c);
