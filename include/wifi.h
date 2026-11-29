#pragma once
#include <stdint.h>
#include "netif.h"

#define IEEE80211_ADDR_LEN 6

#define FC_TYPE_MASK    0x000C
#define FC_SUBTYPE_MASK 0x00F0
#define FC_TYPE_MGMT    0x0000
#define FC_TYPE_CTRL    0x0004
#define FC_TYPE_DATA    0x0008
#define FC_TODS         0x0100
#define FC_FROMDS       0x0200
#define FC_RETRY        0x0800
#define FC_PROTECTED    0x4000

#define MGMT_ASSOC_REQ  0x0000
#define MGMT_ASSOC_RESP 0x0010
#define MGMT_PROBE_REQ  0x0040
#define MGMT_PROBE_RESP 0x0050
#define MGMT_BEACON     0x0080
#define MGMT_DISASSOC   0x00A0
#define MGMT_AUTH       0x00B0
#define MGMT_DEAUTH     0x00C0

struct ieee80211_hdr {
    uint16_t frame_control;
    uint16_t duration_id;
    uint8_t  addr1[IEEE80211_ADDR_LEN];
    uint8_t  addr2[IEEE80211_ADDR_LEN];
    uint8_t  addr3[IEEE80211_ADDR_LEN];
    uint16_t seq_ctrl;
} __attribute__((packed));

struct ieee80211_beacon {
    uint64_t timestamp;
    uint16_t beacon_interval;
    uint16_t capability;
} __attribute__((packed));
#define CAP_PRIVACY 0x0010

struct ieee80211_ie { uint8_t id, len; uint8_t data[]; } __attribute__((packed));
#define IE_SSID    0
#define IE_RATES   1
#define IE_DSPARAM 3
#define IE_RSN     48

struct llc_snap {
    uint8_t  dsap, ssap, control;
    uint8_t  oui[3];
    uint16_t ethertype;
} __attribute__((packed));
#define LLC_SNAP_AA 0xAA

enum wifi_akm { WIFI_AKM_NONE = 0, WIFI_AKM_PSK, WIFI_AKM_PSK_SHA256, WIFI_AKM_SAE };

struct wifi_bss {
    uint8_t  bssid[IEEE80211_ADDR_LEN];
    char     ssid[33];
    uint8_t  channel;
    int8_t   rssi;
    uint16_t capability;
    int      privacy;
    int      rsn;
    int      akm;
    int      ccmp;
};

enum wifi_state { WIFI_IDLE, WIFI_SCANNING, WIFI_AUTH, WIFI_ASSOC, WIFI_4WAY, WIFI_RUN };

int ieee80211_data_to_eth(const uint8_t *frame, uint16_t len,
                          uint8_t *out, uint16_t out_cap);

int ieee80211_parse_beacon(const uint8_t *frame, uint16_t len, struct wifi_bss *bss);

int ieee80211_build_probe_req(uint8_t *out, const uint8_t src[6], const char *ssid);

const char *wifi_state_name(enum wifi_state s);

int ieee80211_parse_rsn(const uint8_t *ie, uint8_t len, struct wifi_bss *bss);

int ieee80211_build_auth(uint8_t *out, const uint8_t src[6], const uint8_t bssid[6],
                         uint16_t seq);
int ieee80211_build_assoc_req(uint8_t *out, const uint8_t src[6], const uint8_t bssid[6],
                              const char *ssid, int rsn);
int ieee80211_build_deauth(uint8_t *out, const uint8_t src[6], const uint8_t bssid[6],
                           uint16_t reason);
int ieee80211_build_beacon(uint8_t *out, const uint8_t bssid[6], const char *ssid,
                           uint8_t channel, int rsn, int probe_resp,
                           const uint8_t *da);
int ieee80211_build_mgmt_resp(uint8_t *out, uint16_t subtype, const uint8_t bssid[6],
                              const uint8_t da[6], uint16_t status, uint16_t aid);

int ieee80211_eth_to_data(const uint8_t *eth, uint16_t ethlen,
                          const uint8_t bssid[6], uint16_t seq, int tods,
                          uint8_t *out, uint16_t out_cap);

uint16_t ieee80211_snap_ethertype(const uint8_t *frame, uint16_t len, uint32_t hdrlen);

#define WIFI_FRAME_MAX 2048

struct wifi_radio;
struct wifi_ops {
    int  (*start)(struct wifi_radio *r);
    int  (*set_channel)(struct wifi_radio *r, int channel);
    int  (*tx)(struct wifi_radio *r, const void *frame, uint16_t len);
    void (*poll)(struct wifi_radio *r);
    void (*stop)(struct wifi_radio *r);
};

struct wifi_radio {
    char                   name[8];
    uint8_t                mac[IEEE80211_ADDR_LEN];
    const char            *chip;
    int                    max_channel;
    const struct wifi_ops *ops;
    void                  *drv;
    uint64_t               rx_frames, tx_frames, rx_dropped;
};

void wifi_radio_register(struct wifi_radio *r);
struct wifi_radio *wifi_radio_get(void);

void wifi_rx(struct wifi_radio *r, const uint8_t *frame, uint16_t len, int8_t rssi);

#define WIFI_MAX_BSS 16

int  wifi_scan(int ms);
int  wifi_scan_count(void);
const struct wifi_bss *wifi_scan_get(int i);

#define WIFI_ENORADIO   -1
#define WIFI_ENOTFOUND  -2
#define WIFI_EAUTH      -3
#define WIFI_EKEY       -4
#define WIFI_EUNSUPP    -5
#define WIFI_ETIMEOUT   -6
int  wifi_connect(const char *ssid, const char *psk, int timeout_ms);
void wifi_disconnect(void);
const char *wifi_err_str(int rc);

enum wifi_state        wifi_get_state(void);
const struct wifi_bss *wifi_current(void);
struct netif          *wifi_netif(void);
int                    wifi_signal(void);

void wifi_sta_poll(void);

void wifi_autoconnect(void);

int         wifi_sim_start(const char *ssid, const char *psk);
void        wifi_sim_stop(void);
int         wifi_sim_running(void);
const char *wifi_sim_ssid(void);
