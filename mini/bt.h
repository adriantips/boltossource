#pragma once
#include <stdint.h>

enum { BT_OFF, BT_STARTING, BT_FAILED, BT_READY };
enum { BTD_FOUND, BTD_PAIRING, BTD_PAIRED, BTD_CONNECTED };
#define BT_MAXDEV 40

typedef struct {
    uint8_t  addr[6];
    uint8_t  le, addr_type;
    char     name[48];
    char     addr_str[18];
    const char *kind;
    int8_t   rssi;
    int      state;
    uint32_t cod;
    uint16_t appearance;
} bt_device_t;

int  bt_start(void);
int  bt_state(void);
const char *bt_why(void);
int  bt_scan(void);
int  bt_scanning(void);
int  bt_device_count(void);
const bt_device_t *bt_device(int i);
int  bt_pair(int i);
int  bt_forget(int i);
int  bt_cancel(int i);
int  bt_disconnect(int i);
void bt_stop(void);
int  bt_changes(void);
void bt_poll(void);
int  bt_debug(char *out, int cap);
