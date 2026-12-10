// The machine, as far as a browser tab can be one. Time and randomness come
// from the page, memory from wasm's own linear memory, and the hardware
// nobody has here (PCI, USB, ACPI, a second CPU) politely isn't there.
#include <stdint.h>
#include "io.h"
#include "boot.h"
#include "pmm.h"
#include "mm.h"
#include "hw.h"
#include "acpi.h"
#include "power.h"
#include "sleep.h"
#include "xhci.h"
#include "interrupts.h"
#include "elf.h"
#include "kprintf.h"
#include "string.h"
#include "setjmp.h"

#define IMPORT(name) __attribute__((import_module("env"), import_name(name)))

IMPORT("wasm_idle")   void   js_idle(void);
IMPORT("wasm_halt")   void   js_halt(void);
IMPORT("wasm_bail")   void   js_bail(void);
IMPORT("wasm_now")    double js_now(void);          // performance.now(), ms
IMPORT("wasm_epoch")  double js_epoch(void);        // Date.now(), ms
IMPORT("wasm_random") void   js_random(void *buf, uint32_t len);
IMPORT("wasm_putc")   void   js_putc(int c);
IMPORT("wasm_power")  void   js_power(int what);    // 0 off, 1 reboot
IMPORT("wasm_tone")   void   js_tone(uint32_t hz);

void wasm_idle(void) { js_idle(); }
void wasm_halt(void) { js_halt(); for (;;) { } }
void wasm_bail(void) { js_bail(); for (;;) { } }
uint64_t wasm_cycles(void) { return (uint64_t)(js_now() * 1e6); }   // "1 GHz"
int wasm_random(void *buf, uint32_t len) { js_random(buf, len); return 0; }

// --- console out goes to the page's devtools ------------------------------
void serial_init(void) { }
void serial_putc(char c) { js_putc((unsigned char)c); }

// --- time ------------------------------------------------------------------
static double t0;
void     pit_init(uint32_t hz) { (void)hz; t0 = js_now(); }
uint64_t pit_ticks(void) { return (uint64_t)(js_now() - t0); }
uint32_t pit_hz(void)    { return 1000; }
void     timeout_init(void) { }
uint64_t now_us(void)    { return (uint64_t)((js_now() - t0) * 1000.0); }
uint64_t tsc_hz(void)    { return 1000000000ull; }
int      hpet_present(void) { return 0; }
uint64_t hpet_us(void)   { return now_us(); }

// Busy waits would freeze the tab, so a wait is a nap through the page.
void delay_us(uint64_t us) {
    uint64_t end = now_us() + us;
    while (now_us() < end) js_idle();
}

void rtc_now(struct rtc_time *t) {
    // civil date from Unix days (Howard Hinnant's algorithm)
    int64_t s = (int64_t)(js_epoch() / 1000.0);
    int64_t z = s / 86400, rem = s % 86400;
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    t->year = (uint16_t)(y + (m <= 2));
    t->mon = (uint8_t)m; t->day = (uint8_t)d;
    t->hour = (uint8_t)(rem / 3600); t->min = (uint8_t)(rem / 60 % 60); t->sec = (uint8_t)(rem % 60);
}

// --- memory: "physical" pages are wasm pages, P2V is the identity ----------
#define POOL_MB 320
static uint8_t  *pool;
static uint32_t  npages;
static uint8_t   used[POOL_MB * 256 / 8];

static int  bit(uint32_t i)            { return used[i >> 3] & (1 << (i & 7)); }
static void set(uint32_t i, int on)    { if (on) used[i >> 3] |= (uint8_t)(1 << (i & 7)); else used[i >> 3] &= (uint8_t)~(1 << (i & 7)); }

void pmm_init(struct bootinfo *bi) {
    (void)bi;
    if (pool) return;
    uint32_t want = POOL_MB * 16;                          // 64 KiB wasm pages
    int32_t old = __builtin_wasm_memory_grow(0, want + 1);
    if (old < 0) { kprintf("[--] the page wouldn't give us %d MB\n", POOL_MB); return; }
    pool = (uint8_t *)(uintptr_t)(((uint32_t)old * 65536u + 4095u) & ~4095u);
    npages = POOL_MB * 256;
}

uint64_t pmm_alloc_contig(uint64_t n) {
    if (!n || n > npages) return 0;
    for (uint32_t i = 0; i + n <= npages; ) {
        uint32_t j = 0;
        while (j < n && !bit(i + j)) j++;
        if (j == n) {
            for (j = 0; j < n; j++) set(i + j, 1);
            uint8_t *p = pool + (uint64_t)i * 4096;
            memset(p, 0, n * 4096);
            return (uint64_t)(uintptr_t)p;
        }
        i += j + 1;
    }
    return 0;
}
void pmm_free_contig(uint64_t base, uint64_t n) {
    if (!pool || base < (uintptr_t)pool) return;
    uint32_t i = (uint32_t)((base - (uintptr_t)pool) / 4096);
    for (uint64_t j = 0; j < n && i + j < npages; j++) set(i + (uint32_t)j, 0);
}
uint64_t pmm_alloc_frame(void)        { return pmm_alloc_contig(1); }
void     pmm_free_frame(uint64_t a)   { pmm_free_contig(a, 1); }
void     pmm_reserve_range(uint64_t b, uint64_t l) { (void)b; (void)l; }
uint64_t pmm_total_count(void)        { return npages; }
uint64_t pmm_free_count(void) {
    uint64_t f = 0;
    for (uint32_t i = 0; i < npages; i++) if (!bit(i)) f++;
    return f;
}

// --- one CPU, no threads ---------------------------------------------------
// Everything here runs on the page's one thread; a "thread" would need a
// stack switch the browser doesn't do, so asking for one politely fails.
int          sched_add(void (*entry)(void), const char *name) { (void)entry; (void)name; return -1; }
struct proc *sched_current_proc(void) { return 0; }
void         sched_exit_current(void) { }
uint64_t     sched_idle_ticks(int s)   { (void)s; return 0; }
int          sched_is_user(int s)      { (void)s; return 0; }
int          sched_kill(int s)         { (void)s; return -1; }
const char  *sched_name(int s)         { return s == 0 ? "desktop" : ""; }
int          sched_slot_of_pid(int p)  { (void)p; return -1; }
uint64_t     sched_switches(void)      { return 0; }
uint64_t     sched_thread_ticks(int s) { (void)s; return pit_ticks(); }
uint64_t     sched_ticks(void)         { return pit_ticks(); }
uint64_t     demo_thread_beats(int w)  { (void)w; return 0; }
int          smp_cpu_count(void)       { return 1; }
uint8_t      lapic_id(void)            { return 0; }
int          apic_active(void)         { return 0; }
void         irq_install(int irq, irq_handler_t h) { (void)irq; (void)h; }
void         stackguard_seed(void) { }

// x86-64 programs need an x86-64
static int no_x86(const char *what) {
    kprintf("%s: this is the browser build, it runs no x86-64 programs.\n"
            "Boot the real ISO for that: https://boltos.dev\n", what);
    return -1;
}
int proc_exec(const char *path) { return no_x86(path); }
int proc_exec_argv(const char *path, const char *a) { (void)a; return no_x86(path); }
int proc_exec_vec(const char *path, int argc, const char **argv) { (void)argc; (void)argv; return no_x86(path); }
int proc_wait(int pid, int *code, uint64_t t) { (void)pid; (void)t; if (code) *code = -1; return -1; }
int pe_run(const uint8_t *image, uint32_t size) { (void)image; (void)size; return no_x86("exe"); }
int elf_symbolize(const uint8_t *image, uint64_t size, uint64_t addr, char *out, uint32_t cap) {
    (void)image; (void)size; (void)addr; if (cap) out[0] = 0; return -1;
}

// no setjmp in wasm without exception handling: the libc test notices
int  setjmp(jmp_buf env)          { (void)env; return 0; }
void longjmp(jmp_buf env, int v)  { (void)env; (void)v; wasm_bail(); }

// --- the hardware this machine doesn't have --------------------------------
void     hw_cpu_vendor(char out[13]) { strcpy(out, "WebAssembly"); }
void     hw_cpu_brand(char out[49])  { strcpy(out, "your browser's wasm32 engine"); }
uint32_t hw_cpu_max_leaf(void)       { return 0; }

static struct acpi_info no_acpi;
const struct acpi_info *acpi_get(void) { return &no_acpi; }
void acpi_poweroff(void) { js_power(0); wasm_halt(); }
void acpi_reboot(void)   { js_power(1); wasm_halt(); }

int         power_battery(battery_t *b) { b->present = 0; b->percent = 0; b->charging = 0; return 0; }
const char *power_summary(void)  { return "browser tab"; }
int         power_is_mobile(void) { return 0; }
int         sleep_s3_ok(void)    { return 0; }
const char *sleep_why(void)      { return "a browser tab has no S3"; }
int         sleep_suspend(void)  { return -1; }
uint32_t    sleep_count(void)    { return 0; }
const char *backlight_name(void) { return 0; }
int         backlight_get(void)  { return -1; }
int         backlight_set(int p) { (void)p; return -1; }

static int spk_on = 1;
void pcspk_tone(uint32_t hz)     { if (spk_on) js_tone(hz); }
void pcspk_off(void)             { js_tone(0); }
void pcspk_set_enabled(int on)   { spk_on = on; if (!on) js_tone(0); }

const char *gpu_name(void)       { return "canvas"; }
int         gpu_present(void)    { return 0; }
uint64_t    gpu_vram_bytes(void) { return 0; }

int         pci_scan(struct pci_dev *buf, int max) { (void)buf; (void)max; return 0; }
int         pci_bar(const struct pci_dev *d, int i, struct pci_bar *o) { (void)d; (void)i; (void)o; return -1; }
const char *pci_class_name(uint8_t c)   { (void)c; return "?"; }
const char *pci_vendor_name(uint16_t v) { (void)v; return "?"; }
uint8_t     pci_interrupt_line(const struct pci_dev *d) { (void)d; return 0; }

void xhci_poll(void) { }
int  xhci_irq_driven(void) { return 0; }
void xhci_hid_counts(int *k, int *m) { *k = 0; *m = 0; }
int  xhci_hid_get(int i, struct xhci_hid *o) { (void)i; (void)o; return -1; }
int  xhci_dev_get(int i, struct xhci_devinfo *o) { (void)i; (void)o; return -1; }
int         usbstor_count(void) { return 0; }
const char *usbstor_name(int i) { (void)i; return ""; }
int  usbnet_count(void) { return 0; }
int  usbnet_describe(int i, char *o, int c) { (void)i; if (c) o[0] = 0; return -1; }
int  usbnet_switch(const char *n, const char *p) { (void)n; (void)p; return -1; }
int         usbserial_count(void) { return 0; }
const char *usbserial_name(int i) { (void)i; return ""; }
int  usbserial_find(const char *n) { (void)n; return -1; }
int  usbserial_baud(int i, uint32_t b) { (void)i; (void)b; return -1; }
int  usbserial_describe(int i, char *o, int c) { (void)i; if (c) o[0] = 0; return -1; }
int  usbserial_read(int i, void *b, int c) { (void)i; (void)b; (void)c; return -1; }
int  usbserial_write(int i, const void *b, int l) { (void)i; (void)b; (void)l; return -1; }

const char *wifi_sim_ssid(void) { return ""; }
int  wifi_sim_start(const char *s, const char *p) { (void)s; (void)p; return -1; }
void wifi_sim_stop(void) { }

// the NetSurf-based Old Browser stays on the real build
void oldbrowser_app_init(void) { }
int  cmd_nstest(int argc, char **argv) { (void)argc; (void)argv; return no_x86("nstest") ? 1 : 0; }
