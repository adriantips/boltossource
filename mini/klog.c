#include <stdint.h>
#include <stdarg.h>
#include "mini.h"
#include "kprintf.h"

#define LOG_MAGIC 0x474F4C42u
#define PREV_OFF  (768u * 1024)
#define LOG_CAP   (PREV_OFF - 16)
#define KEEP_SIZE 4096u
#define PREV_CAP  ((uint32_t)MINI_LOG_SIZE - PREV_OFF - 4 - KEEP_SIZE)

static volatile uint32_t *hdr = (volatile uint32_t *)(uintptr_t)MINI_LOG_BASE;
static volatile char     *text = (volatile char *)(uintptr_t)(MINI_LOG_BASE + 16);
static uint32_t loglen, boots, skip;
static int ready;
static volatile uint64_t said_ms;

static volatile uint32_t *prev_len = (volatile uint32_t *)(uintptr_t)(MINI_LOG_BASE + PREV_OFF);
static volatile char     *prev = (volatile char *)(uintptr_t)(MINI_LOG_BASE + PREV_OFF + 4);

// A watchdog reset drops whatever the cache still holds, so each write goes on to RAM
static inline void to_ram(volatile const void *p) {
    __asm__ volatile("dc cvac, %0\n\tdsb sy" :: "r"(p) : "memory");
}

void klog_init(void) {
    if (hdr[0] == LOG_MAGIC && hdr[1] && hdr[1] <= LOG_CAP) {
        uint32_t n = hdr[1] < PREV_CAP ? hdr[1] : PREV_CAP, s = hdr[1] - n;
        for (uint32_t i = 0; i < n; i++) prev[i] = text[s + i];
        *prev_len = n;
    } else *prev_len = 0;
    uint32_t was = hdr[0] == LOG_MAGIC ? hdr[3] : 0;
    skip = (was >> 8 | (was & 31 ? 1u << (was & 31) : 0)) & 0xFFFFFEu;
    boots = (hdr[0] == LOG_MAGIC) ? hdr[2] + 1 : 1;
    loglen = 0;
    hdr[1] = 0;
    hdr[2] = boots;
    hdr[3] = skip << 8;
    hdr[0] = LOG_MAGIC;
    to_ram(hdr);
    ready = 1;
}

uint32_t klog_boot_count(void) { return boots; }

// The boot step we're in rides in the log header, which outlives a watchdog reset.
// A step some boot never left says so from then on (until the power goes), and the caller skips it.
int klog_step(uint32_t n) {
    hdr[3] = skip << 8 | (n & 31);
    to_ram(hdr);
    return n && n < 24 && (skip >> n & 1);
}

uint64_t klog_quiet_since(void) { return said_ms; }

void kputc(char c) {
    if (c == '\n') { uart_putc('\r'); said_ms = now_ms(); }
    uart_putc(c);
    if (ready && loglen < LOG_CAP) {
        text[loglen++] = c;
        hdr[1] = loglen;
        to_ram(&text[loglen - 1]);
        to_ram(hdr);
    }
}

uint32_t klog_previous(char *out, uint32_t cap) {
    if (!cap) return 0;
    uint32_t len = *prev_len > PREV_CAP ? 0 : *prev_len;
    uint32_t n = len < cap - 1 ? len : cap - 1, start = len - n;
    for (uint32_t i = 0; i < n; i++) out[i] = prev[start + i];
    out[n] = 0;
    return n;
}

uint32_t klog_snapshot(char *out, uint32_t cap) {
    if (!cap) return 0;
    uint32_t n = loglen < cap - 1 ? loglen : cap - 1;
    uint32_t start = loglen - n;
    for (uint32_t i = 0; i < n; i++) out[i] = text[start + i];
    out[n] = 0;
    return n;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);

void kprintf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    for (char *p = line; *p; p++) kputc(*p);
}

void panic(const char *msg) {
    irq_off();
    kprintf("\n*** BoltOS Mini panic: %s ***\n", msg);
    kprintf("    (the watchdog restarts the Pi; `pi.py log` shows this)\n");
    for (int i = 0;; i++) {
        board_led(1, (i / 4) & 1);
        delay_ms(60);
    }
}

#define KEEP_MAGIC 0x5045454Bu
static volatile uint8_t *keep = (volatile uint8_t *)(uintptr_t)(MINI_LOG_BASE + MINI_LOG_SIZE - KEEP_SIZE);

static uint32_t keep_sum(const uint8_t *p, uint32_t n) {
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static int keep_load(uint8_t *buf) {
    for (uint32_t i = 0; i < KEEP_SIZE; i++) buf[i] = keep[i];
    uint32_t magic, len, sum;
    __builtin_memcpy(&magic, buf, 4); __builtin_memcpy(&len, buf + 4, 4); __builtin_memcpy(&sum, buf + 8, 4);
    if (magic != KEEP_MAGIC || len > KEEP_SIZE - 12 || keep_sum(buf + 12, len) != sum) return 0;
    return (int)len;
}

int keep_get(const char *tag, void *out, int cap) {
    static uint8_t buf[KEEP_SIZE];
    int len = keep_load(buf);
    for (int o = 0; o + 10 <= len; ) {
        int n = buf[12 + o + 8] | buf[12 + o + 9] << 8;
        if (o + 10 + n > len) break;
        if (!__builtin_strncmp((const char *)buf + 12 + o, tag, 8)) {
            if (n > cap) n = cap;
            __builtin_memcpy(out, buf + 12 + o + 10, (size_t)n);
            return n;
        }
        o += 10 + n;
    }
    return -1;
}

void keep_put(const char *tag, const void *data, int len) {
    static uint8_t buf[KEEP_SIZE], out[KEEP_SIZE];
    int have = keep_load(buf), n = 0;
    for (int o = 0; o + 10 <= have; ) {
        int l = buf[12 + o + 8] | buf[12 + o + 9] << 8;
        if (o + 10 + l > have) break;
        if (__builtin_strncmp((const char *)buf + 12 + o, tag, 8) && n + 10 + l <= (int)KEEP_SIZE - 12) {
            __builtin_memcpy(out + 12 + n, buf + 12 + o, (size_t)(10 + l));
            n += 10 + l;
        }
        o += 10 + l;
    }
    if (len >= 0 && n + 10 + len <= (int)KEEP_SIZE - 12) {
        __builtin_memset(out + 12 + n, 0, 8);
        for (int i = 0; i < 8 && tag[i]; i++) out[12 + n + i] = (uint8_t)tag[i];
        out[12 + n + 8] = (uint8_t)len; out[12 + n + 9] = (uint8_t)(len >> 8);
        __builtin_memcpy(out + 12 + n + 10, data, (size_t)len);
        n += 10 + len;
    }
    uint32_t magic = KEEP_MAGIC, ln = (uint32_t)n, sum = keep_sum(out + 12, (uint32_t)n);
    __builtin_memcpy(out, &magic, 4); __builtin_memcpy(out + 4, &ln, 4); __builtin_memcpy(out + 8, &sum, 4);
    for (int i = 0; i < 12 + n; i++) keep[i] = out[i];
    void fs_keep_changed(void);
    fs_keep_changed();
}

int keep_blob(uint8_t *out, int cap) {
    static uint8_t buf[KEEP_SIZE];
    int len = keep_load(buf);
    if (12 + len > cap) return -1;
    __builtin_memcpy(out, buf, (size_t)(12 + len));
    return 12 + len;
}

int keep_restore_blob(const uint8_t *blob, int len) {
    static uint8_t buf[KEEP_SIZE];
    if (keep_load(buf) > 0 || len < 12 || len > (int)KEEP_SIZE) return 0;
    uint32_t magic, n, sum;
    __builtin_memcpy(&magic, blob, 4); __builtin_memcpy(&n, blob + 4, 4); __builtin_memcpy(&sum, blob + 8, 4);
    if (magic != KEEP_MAGIC || (int)n != len - 12 || keep_sum(blob + 12, n) != sum) return 0;
    for (int i = 0; i < len; i++) keep[i] = blob[i];
    return (int)n;
}
