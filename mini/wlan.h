#pragma once
#include <stdint.h>
#include "minet.h"

enum { WIFI_OFF, WIFI_STARTING, WIFI_FAILED, WIFI_READY, WIFI_CONNECTING, WIFI_CONNECTED };
enum { WIFI_SEC_OPEN, WIFI_SEC_WPA2, WIFI_SEC_OTHER };
#define WIFI_MAXNETS 32

typedef struct {
    char    ssid[33];
    uint8_t bssid[6];
    int8_t  rssi;
    uint8_t channel;
    uint8_t security;
    uint8_t group;
} wifi_net_t;

int  wifi_start(void);
void wifi_stop(void);
int  wifi_state(void);
const char *wifi_why(void);
int  wifi_scan(void);
int  wifi_scanning(void);
int  wifi_nets(const wifi_net_t **out);
int  wifi_connect(const char *ssid, const char *pass);
void wifi_disconnect(void);
void wifi_leave(void);
void wifi_poll(void);
const char *wifi_ssid(void);
int  wifi_rssi(void);
netif_t *wifi_netif(void);
void wifi_got_ip(netif_t *nif);
int  wifi_debug(char *out, int cap);
int  wifi_parse_beacon(int channel, int8_t rssi, const uint8_t *f, int len, wifi_net_t *out);
