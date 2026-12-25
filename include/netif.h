#pragma once
#include <stdint.h>

#define ETH_ALEN   6
#define NETIF_MTU  1500
#define ETH_FRAME_MAX 1522

struct netif {
    char     name[8];
    uint8_t  mac[ETH_ALEN];
    int      link_up;
    void    *drv;
    int    (*send)(struct netif *nif, const void *frame, uint16_t len);
    void   (*poll)(struct netif *nif);

    int    (*rx_hook)(struct netif *nif, const uint8_t *frame, uint16_t len);

    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
    struct netif *next;
};

void          net_init(void);
void          netif_register(struct netif *nif);
void          netif_drop(struct netif *nif);
void          netif_name_next(char name[8]);
struct netif *netif_default(void);
struct netif *netif_list(void);
int           netif_send(struct netif *nif, const void *frame, uint16_t len);
void          netif_poll_all(void);

void netif_rx(struct netif *nif, const uint8_t *frame, uint16_t len);

typedef void (*netif_input_fn)(struct netif *nif, const uint8_t *frame, uint16_t len);
void netif_set_input(netif_input_fn fn);
