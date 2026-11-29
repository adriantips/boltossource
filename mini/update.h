#pragma once
#include <stdint.h>

enum {
    UPD_WAITING,
    UPD_CHECKING,
    UPD_CURRENT,
    UPD_AVAILABLE,
    UPD_DOWNLOADING,
    UPD_INSTALLING,
    UPD_RESTART,
    UPD_FAILED,
};

typedef struct {
    int      state;
    int      have;
    char     version[16];
    char     date[16];
    char     notes[480];
    uint32_t size;
    int      big;
    uint64_t got;
    uint64_t checked;
    char     msg[128];
} update_t;

void            update_init(void);
int             update_poll(void);
const update_t *update_state(void);
const char     *update_version(void);
int             update_auto(void);
void            update_set_auto(int on);
void            update_check(void);
int             update_install(void);
int             update_bar(char *out, int cap);
int             update_dev(const char *cmd, char *out, int cap);
