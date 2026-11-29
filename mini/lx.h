/* Running an unmodified aarch64 Linux program (musl, static or dynamic) on a spare core,
 * with no Linux anywhere. */
#pragma once
#include <stdint.h>

enum { LX_IDLE, LX_STARTING, LX_RUNNING, LX_DONE };

#define LX_MAXARG  24
#define LX_MAXPACK 4

typedef struct {
    const char *argv[LX_MAXARG];     /* argv[0] is the program's path in the union      */
    const char *envp[LX_MAXARG];     /* "HOME=/opt/demo" ...; NULL-terminated            */
    const char *packs[LX_MAXPACK];   /* store names, the first one winning a path       */
    const char *rw;                  /* FAT32 folder every write goes to: "/Games/demo/rw" */
    const char *cwd;                 /* "/" if NULL                                      */
    int  fb_w, fb_h;                 /* /dev/fb0's size, 0 for none                      */
    int  cache_mb;                   /* pack block cache; 0: 64                          */
} lx_config_t;

int  lx_start(const lx_config_t *c); /* 0, or -1 with lx_message() saying why          */
void lx_stop(void);                  /* asks it to end; it does at its next syscall    */
int  lx_poll(void);                  /* every main-loop turn; 1 when there is news     */
int  lx_state(void);                 /* LX_*                                           */
const char *lx_message(void);        /* "Running", "Exited with 0", "Crashed: ..."     */
int  lx_exit_code(void);
int  lx_crashed(void);
int  lx_cpu(void);                   /* the core it runs on, 0 if none                 */
uint64_t lx_elapsed_ms(void);
/* The last lines it printed (stdout and stderr, and Mini's own notes about
 * it), oldest first, NUL-terminated. */
int  lx_console(char *out, int cap);

/* /dev/fb0: the half the program last finished (FBIOPAN_DISPLAY), or the
 * only one. *seq counts finished frames; 0 until the first. The app copies
 * it out and says so with lx_fb_done, which lets the program draw into
 * that half again. */
const uint32_t *lx_fb_frame(int *w, int *h, uint32_t *seq);
void lx_fb_done(uint32_t seq);

/* GET /lx?... for testing from the Mac: run=/path[+arg...], stop, status,
 * con (its console). */
int  lx_dev(const char *q, char *out, int cap);
