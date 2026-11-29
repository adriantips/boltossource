#include <stdint.h>
#include "socket.h"
#include "vfs.h"
#include "net.h"
#include "users.h"
#include "kheap.h"
#include "string.h"

#define PRIVILEGED_PORT 1024

typedef struct {
    struct tcp_conn *conn;
    uint16_t         port;
    int              listening;
} sock_t;

static int64_t sock_read(file *f, void *buf, uint64_t len) {
    sock_t *s = (sock_t *)f->priv;
    if (!s || !s->conn || len == 0) return -1;
    int n = tcp_recv(s->conn, buf, (uint32_t)len, 30000);
    return n < 0 ? -1 : (int64_t)n;
}

static int64_t sock_write(file *f, const void *buf, uint64_t len) {
    sock_t *s = (sock_t *)f->priv;
    if (!s || !s->conn) return -1;
    int n = tcp_send(s->conn, buf, (uint32_t)len);
    return n < 0 ? -1 : (int64_t)n;
}

static int64_t sock_lseek(file *f, int64_t off, int whence) {
    (void)f; (void)off; (void)whence;
    return -1;
}

static void sock_close_op(file *f) {
    sock_t *s = (sock_t *)f->priv;
    if (!s) return;
    if (s->conn)      tcp_close(s->conn);
    if (s->listening) tcp_unlisten(s->port);
    kfree(s);
    f->priv = 0;
}

static const file_ops sock_ops = {
    .read = sock_read, .write = sock_write, .lseek = sock_lseek, .close = sock_close_op,
};

int sock_is_socket(const file *f) { return f && f->ops == &sock_ops; }

static file *sock_alloc(void) {
    file *f = (file *)kmalloc(sizeof(*f));
    if (!f) return 0;
    sock_t *s = (sock_t *)kmalloc(sizeof(*s));
    if (!s) { kfree(f); return 0; }
    memset(f, 0, sizeof(*f));
    memset(s, 0, sizeof(*s));
    f->ops  = &sock_ops;
    f->priv = s;
    return f;
}

file *sock_create(int domain, int type) {
    if ((domain != AF_INET && domain != AF_INET6) || type != SOCK_STREAM) return 0;
    return sock_alloc();
}

int sock_connect_addr(file *f, const netaddr *dst, uint16_t port, uint32_t timeout_ms) {
    if (!sock_is_socket(f) || !dst) return -1;
    sock_t *s = (sock_t *)f->priv;
    if (!s || s->conn || s->listening) return -1;
    s->conn = tcp_connect_addr(dst, port, timeout_ms ? timeout_ms : 5000);
    return s->conn ? 0 : -1;
}

int sock_connect(file *f, uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    netaddr dst = netaddr_v4(ip);
    return sock_connect_addr(f, &dst, port, timeout_ms);
}

int sock_listen(file *f, uint16_t port) {
    if (!sock_is_socket(f) || !port) return -1;
    sock_t *s = (sock_t *)f->priv;
    if (!s || s->conn || s->listening) return -1;

    if (port < PRIVILEGED_PORT && !users_is_root()) return -1;

    if (tcp_listen(port) != 0) return -1;
    s->port = port;
    s->listening = 1;
    return 0;
}

file *sock_accept_addr(file *f, netaddr *peer, uint16_t *peer_port, uint32_t timeout_ms) {
    if (!sock_is_socket(f)) return 0;
    sock_t *s = (sock_t *)f->priv;
    if (!s || !s->listening) return 0;

    struct tcp_conn *c = tcp_accept(s->port, timeout_ms ? timeout_ms : 30000);
    if (!c) return 0;

    file *nf = sock_alloc();
    if (!nf) { tcp_close(c); return 0; }
    ((sock_t *)nf->priv)->conn = c;
    if (peer)      tcp_peer_addr(c, peer);
    if (peer_port) *peer_port = tcp_peer_port(c);
    return nf;
}

file *sock_accept(file *f, uint32_t *peer_ip, uint16_t *peer_port, uint32_t timeout_ms) {
    netaddr peer;
    file *nf = sock_accept_addr(f, &peer, peer_port, timeout_ms);
    if (peer_ip) *peer_ip = nf ? (peer.af == NET_AF_INET ? peer.v4 : 0) : 0;
    return nf;
}
