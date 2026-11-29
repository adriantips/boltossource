#pragma once
#include <stdint.h>
#include "netaddr.h"

/* TLS client: 1.3 (X25519, AES-GCM) with a fallback to 1.2. The server's chain is checked
 * against the hostname, the dates and the trust store (net/x509.c). */

struct tls_conn;

/* Open a TLS session to an address and port. `sni` is the hostname sent in the
 * SNI extension (required by most CDNs). Returns a connection or 0 on failure.
 * The v4-only form is kept for the callers that hold a uint32_t. */
struct tls_conn *tls_connect_addr(const netaddr *dst, uint16_t port,
                                  const char *sni, uint32_t timeout_ms);
struct tls_conn *tls_connect(uint32_t dst_ip, uint16_t port,
                             const char *sni, uint32_t timeout_ms);

int  tls_send(struct tls_conn *c, const void *data, uint32_t len);
/* Returns bytes read (>0), 0 on clean close, -1 on error/timeout. */
int  tls_recv(struct tls_conn *c, void *buf, uint32_t cap, uint32_t timeout_ms);
void tls_close(struct tls_conn *c);
