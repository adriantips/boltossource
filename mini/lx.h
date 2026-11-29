#pragma once
#include <stdint.h>

enum { LX_IDLE, LX_STARTING, LX_RUNNING, LX_DONE };

#define LX_MAXARG  24
#define LX_MAXPACK 4

typedef struct {
    const char *argv[LX_MAXARG];
    const char *envp[LX_MAXARG];
    const char *packs[LX_MAXPACK];
    const char *rw;
    const char *cwd;
    int  fb_w, fb_h;
    int  cache_mb;
} lx_config_t;

int  lx_start(const lx_config_t *c);
void lx_stop(void);
int  lx_poll(void);
int  lx_state(void);
const char *lx_message(void);
int  lx_exit_code(void);
int  lx_crashed(void);
int  lx_cpu(void);
uint64_t lx_elapsed_ms(void);
int  lx_console(char *out, int cap);

const uint32_t *lx_fb_frame(int *w, int *h, uint32_t *seq);
void lx_fb_done(uint32_t seq);

int  lx_dev(const char *q, char *out, int cap);
