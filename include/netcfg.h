#pragma once
#include <stdint.h>

#define NETCFG_PATH   "/etc/network.conf"
#define WIFICFG_PATH  "/etc/wifi.conf"
#define NETCFG_HOSTS  "/etc/hosts"

#define NETCFG_SSID_MAX 33
#define NETCFG_PSK_MAX  64
#define NETCFG_HOST_MAX 32

typedef struct {
    int      use_dhcp;
    uint32_t ip, mask, gw, dns;
    char     hostname[NETCFG_HOST_MAX];
    int      ntp_enabled;
    uint32_t ntp_server;
    int      sim_radio;
} netcfg_t;

extern netcfg_t g_netcfg;

int  netcfg_load(void);
int  netcfg_save(void);
void netcfg_apply(void);

int  netcfg_wifi_save(const char *ssid, const char *psk);
int  netcfg_wifi_find(const char *ssid, char *psk_out, int cap);
int  netcfg_wifi_count(void);
const char *netcfg_wifi_ssid(int i);
int  netcfg_wifi_forget(const char *ssid);

uint32_t netcfg_hosts_lookup(const char *name);
int      netcfg_hosts_add(const char *name, uint32_t ip);

int  netcfg_parse_ip(const char *s, uint32_t *out);
void netcfg_format_ip(uint32_t ip, char *out);
