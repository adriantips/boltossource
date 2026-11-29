#pragma once
#include <stdint.h>

enum { WCN_OFF, WCN_STARTING, WCN_READY, WCN_FAILED };

int  wcn_start(void);
int  wcn_state(void);
const char *wcn_why(void);
uint32_t wcn_chipid(void);
int  wcn_dt_read(uint32_t addr, void *buf, uint32_t len);
int  wcn_dt_write(uint32_t addr, const void *buf, uint32_t len);
int  wcn_reg_read(uint32_t addr, uint32_t *v);
int  wcn_reg_write(uint32_t addr, uint32_t v);
int  wcn_debug(char *out, int cap);

enum { WCN_FW_MODEM, WCN_FW_WIFI_INI, WCN_FW_BT_PSKEY, WCN_FW_BT_RF, WCN_NFW };
const uint8_t *wcn_blob(int which, uint32_t *len);
void wcn_keep_firmware(void);
int  wcn_firmware_safe(void);

typedef void (*wcn_rx_fn)(int chn, const uint8_t *data, int len);
void wcn_set_rx(int chn, wcn_rx_fn fn);
int  wcn_send(int chn, const void *data, int len);
void wcn_poll(void);
