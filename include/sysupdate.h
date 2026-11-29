#pragma once
#include <stdint.h>

enum {
    SU_WAITING,
    SU_CHECKING,
    SU_CURRENT,
    SU_AVAILABLE,
    SU_DOWNLOADING,
    SU_INSTALLING,
    SU_RESTART,
    SU_FAILED,
};

typedef struct {
    const char *product;
    const char *channel;
    const char *version;
    int  (*online)(void);
    int  (*fetch)(const char *url, const char *headers, char *buf, uint32_t cap, int *status);
    void (*toast)(const char *title, const char *detail);
    void (*reboot)(void);
    uint64_t (*idle_ms)(void);
} sysupd_host_t;

typedef struct {
    volatile int state;
    int      have;
    char     version[16];
    char     date[16];
    char     notes[480];
    uint32_t size;
    int      big;
    volatile uint32_t got;
    uint64_t checked;
    char     msg[128];
    char     disk[64];
} sysupd_t;

void            sysupd_init(const sysupd_host_t *host);
int             sysupd_poll(void);
const sysupd_t *sysupd_state(void);
int             sysupd_auto(void);
void            sysupd_set_auto(int on);
int             sysupd_prefs_loaded(void);
void            sysupd_prefs_get(char *out, int cap);
void            sysupd_prefs_set(const char *text);
void            sysupd_check(void);
int             sysupd_install(void);
void            sysupd_restart(void);
