#pragma once
#include <stdint.h>

typedef struct mini_netif {
    const char *name;
    uint8_t  mac[6];
    uint32_t ip, mask, gw, dns;
    int      up;
    int    (*tx)(struct mini_netif *nif, const void *frame, int len);
    uint64_t rx_pkts, tx_pkts, rx_bytes, tx_bytes, tx_drops;
} netif_t;

void     net_init(void);
void     net_poll(void);
void     net_register(netif_t *nif);
netif_t *net_if(int i);
void     net_rx(netif_t *nif, const uint8_t *frame, int len);
uint32_t net_parse_ip(const char *s, int *ok);
void     net_fmt_ip(uint32_t ip, char *out);

typedef struct {
    netif_t *nif;
    uint32_t src_ip, dst_ip;
    uint16_t sport, dport;
    uint8_t  src_mac[6];
} udp_meta_t;
typedef void (*udp_fn)(const udp_meta_t *m, const uint8_t *data, int len);
int  udp_bind(uint16_t port, udp_fn fn);
int  udp_bound(uint16_t port);
void udp_unbind(uint16_t port);
int  udp_send(netif_t *nif, uint32_t src_ip, uint32_t dst_ip, const uint8_t *dst_mac,
              uint16_t sport, uint16_t dport, const void *data, int len);

typedef struct tcb tcb_t;
int    tcp_listen(uint16_t port);
tcb_t *tcp_accept(uint16_t port);
int    tcp_write(tcb_t *c, const void *data, int len);
int    tcp_space(tcb_t *c);
int    tcp_unsent(tcb_t *c);
int    tcp_read(tcb_t *c, void *buf, int cap);
int    tcp_avail(tcb_t *c);
int    tcp_open(tcb_t *c);
int    tcp_peer_closed(tcb_t *c);
void   tcp_close(tcb_t *c);
void   tcp_abort(tcb_t *c);
uint32_t tcp_peer(tcb_t *c, uint16_t *port);
int    tcp_conn_count(void);
tcb_t *tcp_connect(uint32_t ip, uint16_t port);
int    tcp_connecting(tcb_t *c);
netif_t *net_route(uint32_t dst);

extern int (*net_nat_in)(netif_t *nif, const uint8_t *ip, int len);
int      net_ip_out(uint8_t *frame, int iplen);
uint32_t net_ip_of(uint32_t dst);

void     inet_init(void);
void     inet_poll(void);
uint32_t inet_dns_server(void);
uint32_t inet_resolve(const char *host, uint32_t timeout_ms);
void     mini_pump(void);
void     inet_wait_clock(uint32_t ms);
