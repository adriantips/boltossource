#include <stdint.h>
#include "kprintf.h"
#include "serial.h"
#include "fs.h"
#include "proc.h"
#include "interrupts.h"
#include "usb.h"
#include "tv.h"

#define LOGCAP (32 * 1024)
static char     logbuf[LOGCAP];
static uint32_t loghead;
static uint64_t logtotal;

void kputc(char c) {
    serial_putc(c);
    logbuf[loghead] = c;
    loghead = (loghead + 1) % LOGCAP;
    logtotal++;
}

void console_reveal(void) { }

uint32_t tv_log_snapshot(char *out, uint32_t cap) {
    if (!cap) return 0;
    uint32_t have = logtotal < LOGCAP ? (uint32_t)logtotal : LOGCAP;
    if (have > cap - 1) have = cap - 1;
    uint32_t start = (loghead + LOGCAP - have) % LOGCAP;
    for (uint32_t i = 0; i < have; i++) out[i] = logbuf[(start + i) % LOGCAP];
    out[have] = 0;
    return have;
}

static int crashing;
void crash_record(const char *kind, const char *name, struct registers *r) {
    (void)r;
    crashing = 1;
    kprintf("[tv] %s%s%s -- no disk to keep a crash log on; the above is all of it\n",
            kind ? kind : "crash", name ? ": " : "", name ? name : "");
}
int crash_in_progress(void) { return crashing; }

uint64_t syscall_kstack_top;
int  proc_pid_of(proc_t *p) { (void)p; return -1; }
void proc_release(proc_t *p) { (void)p; }
void proc_note_exit(int pid, int code) { (void)pid; (void)code; }
struct registers *proc_fault_kill(struct registers *r) { return r; }

fs_node *fs_lookup(const char *path) { (void)path; return 0; }
fs_node *fs_create(const char *path, int is_dir) { (void)path; (void)is_dir; return 0; }
int      fs_write(fs_node *n, const void *data, uint32_t len) { (void)n; (void)data; (void)len; return -1; }

uint32_t netcfg_hosts_lookup(const char *name) { (void)name; return 0; }

void gui_request_redraw(void) { }

int dns_blocked(const char *host) {
    return tvs.adblock && adblock_host_blocked(host);
}

void h264_trace(const char *fmt, ...) { (void)fmt; }
