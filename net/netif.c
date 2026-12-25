#include <stdint.h>
#include "netif.h"
#include "net.h"
#include "driver.h"
#include "kprintf.h"
#include "io.h"
#include "stdio.h"

static struct netif   *netifs;
static netif_input_fn  input_fn;

void net_init(void) {
    netifs = 0;
    input_fn = 0;
    kprintf("[net] core up; probing link drivers\n");
    netif_set_input(eth_input);
    driver_probe_all();
    if (!netifs) kprintf("[net] no network interface found\n");
}

static char *mac_str(const uint8_t *m, char *buf) {
    static const char hx[] = "0123456789abcdef";
    int p = 0;
    for (int i = 0; i < ETH_ALEN; i++) {
        buf[p++] = hx[m[i] >> 4];
        buf[p++] = hx[m[i] & 0xF];
        if (i < ETH_ALEN - 1) buf[p++] = ':';
    }
    buf[p] = 0;
    return buf;
}

void netif_register(struct netif *nif) {
    char buf[18];
    nif->next = netifs;
    netifs = nif;
    kprintf("[net] %s: %s link %s\n",
            nif->name, mac_str(nif->mac, buf), nif->link_up ? "up" : "down");
}

void netif_drop(struct netif *nif) {
    for (struct netif **q = &netifs; *q; q = &(*q)->next) if (*q == nif) { *q = nif->next; break; }
}

void netif_name_next(char name[8]) {
    static int n;
    snprintf(name, 8, "eth%d", n++);
}

struct netif *netif_default(void) {
    for (struct netif *n = netifs; n; n = n->next)
        if (n->link_up) return n;
    return netifs;
}
struct netif *netif_list(void)    { return netifs; }

int netif_send(struct netif *nif, const void *frame, uint16_t len) {
    if (!nif || !nif->send) return -1;
    uint64_t f = irq_save();
    int r = nif->send(nif, frame, len);
    irq_restore(f);
    if (r == 0) { nif->tx_packets++; nif->tx_bytes += len; }
    else        { nif->tx_errors++; }
    return r;
}

void netif_poll_all(void) {
    static int busy;
    if (busy) return;
    busy = 1;
    for (struct netif *n = netifs; n; n = n->next)
        if (n->poll) n->poll(n);
    busy = 0;
}

void netif_set_input(netif_input_fn fn) { input_fn = fn; }

void netif_rx(struct netif *nif, const uint8_t *frame, uint16_t len) {
    nif->rx_packets++;
    nif->rx_bytes += len;
    if (nif->rx_hook && nif->rx_hook(nif, frame, len)) return;
    if (input_fn) input_fn(nif, frame, len);
    else          nif->rx_dropped++;
}
