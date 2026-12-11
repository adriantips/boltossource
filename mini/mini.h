#pragma once
#include <stdint.h>
#include <stddef.h>

enum { PLAT_UNKNOWN = 0, PLAT_QEMU, PLAT_H618, PLAT_A733 };
extern int g_plat;
extern const char *g_board_name;
extern uint64_t g_ram_base, g_ram_size;

static inline void     w32(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }
static inline uint32_t r32(uintptr_t a)             { return *(volatile uint32_t *)a; }
static inline void     w16(uintptr_t a, uint16_t v) { *(volatile uint16_t *)a = v; }
static inline uint16_t r16(uintptr_t a)             { return *(volatile uint16_t *)a; }
static inline void     w8(uintptr_t a, uint8_t v)   { *(volatile uint8_t *)a = v; }
static inline uint8_t  r8(uintptr_t a)              { return *(volatile uint8_t *)a; }
static inline void     set32(uintptr_t a, uint32_t m) { w32(a, r32(a) | m); }
static inline void     clr32(uintptr_t a, uint32_t m) { w32(a, r32(a) & ~m); }

#define barrier()   __asm__ volatile("" ::: "memory")
#define dsb()       __asm__ volatile("dsb sy" ::: "memory")
#define dmb()       __asm__ volatile("dmb sy" ::: "memory")
#define isb()       __asm__ volatile("isb" ::: "memory")
#define wfi()       __asm__ volatile("wfi" ::: "memory")

#define MINI_HEAP_BASE   0x41000000ull
#define MINI_HEAP_SIZE   0x06000000ull
#define MINI_DMA_BASE    0x47000000ull
#define MINI_DMA_SIZE    0x00200000ull
#define MINI_LOG_BASE    0x5F000000ull
#define MINI_LOG_SIZE    0x00100000ull
#define MINI_BIG_BASE    0x60000000ull
#define MINI_BIG_SIZE    0x18000000ull
#define MINI_LOW_BASE    0x47200000ull
#define MINI_LOW_SIZE    0x17E00000ull
#define MINI_HIGH_BASE   MINI_BIG_BASE
#define MINI_HIGH_SIZE   0x20000000ull

void  mmu_init(uint64_t dtb);
void  cores_init(void);
int   core_pooled(int cpu);
int   core_busy(int cpu);
int   core_wanted(int cpu);
int   core_run(int cpu, void (*fn)(void *), void *arg);
int   cpu_start(int cpu, void (*fn)(void *), void *arg);
void *dma_alloc(uint32_t size, uint32_t align);
static inline uint32_t dma_addr(const void *p) { return (uint32_t)(uintptr_t)p; }

void     timer_init(void);
uint64_t now_us(void);
uint64_t now_ms(void);
void     delay_us(uint64_t us);
void     delay_ms(uint64_t ms);
extern volatile uint64_t g_ticks;

int      clock_known(void);
uint64_t clock_unix(void);
void     clock_set_unix(uint64_t secs);
int      clock_tz_minutes(void);
void     clock_set_tz_minutes(int m);
void     clock_local(int *y, int *mo, int *d, int *h, int *mi, int *s, int *wday);

void gic_init(uintptr_t dist, uintptr_t cpu, int v3);
void gic_enable(int irq);
static inline void irq_on(void)  { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static inline void irq_off(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }

void board_early(uint64_t dtb);
void board_init(void);
void board_poll(void);
void board_led(int green, int on);
void board_reboot(void) __attribute__((noreturn));
void board_poweroff(void) __attribute__((noreturn));
void uart_putc(char c);
int  uart_getc(void);
int  board_temp_mc(void);
int  board_sensor_mc(int i);
uint32_t board_cpu_mhz(void);
void     board_cpus_up(void);          /* 4 Pro: the CPU PLLs and rails up to the vendor maximum */
void     board_cores_log(void);        /* 4 Pro: each core's clock, measured */
const char *board_cpu_name(void);
uint64_t board_cpu_mpidr(int cpu);
int board_gic_v3(void);
void board_gpio_out(int bank, int pin, int val);
void a733_pin_func(int bank, int pin, int func);
void a733_pin_pull(int bank, int pin, int pull);
void a733_pin_drive(int bank, int pin, int level);
int  a733_pin_get(int bank, int pin);
void a733_gate_on(uint32_t reg, uint32_t key, uint32_t bits);
void a733_rpin_func(int bank, int pin, int func);
void a733_rpin_out(int bank, int pin, int val);
int  a733_rpin_get(int bank, int pin);
int  a733_wifi_rails(void);
int  a733_audio_rail(void);
void eqos_say(void);

// What U-Boot left on the HDMI port (A733): a framebuffer we just keep drawing into.
typedef struct { uint64_t base, size; int w, h, stride; } bootfb_t;
extern bootfb_t g_bootfb;
int  mmu_map_fb(uint64_t base, uint64_t size);
extern const void *g_fdt;

void     klog_init(void);
uint32_t klog_snapshot(char *out, uint32_t cap);
uint32_t klog_previous(char *out, uint32_t cap);
uint32_t klog_boot_count(void);
int      klog_step(uint32_t n);
uint64_t klog_quiet_since(void);
int      keep_get(const char *tag, void *out, int cap);
void     keep_put(const char *tag, const void *data, int len);

int         fdt_valid(const void *fdt);
const char *fdt_root_compat(const void *fdt);
int         fdt_compat_has(const void *fdt, const char *s);
int         fdt_memory(const void *fdt, uint64_t *base, uint64_t *size);
const char *fdt_prop_str(const void *fdt, const char *path, const char *prop);
const char *fdt_model(const void *fdt);
int         fdt_find_node(const void *fdt, int from, const char *prop, const char *val, int *parent);
const void *fdt_node_prop(const void *fdt, int node, const char *prop, int *len);
const char *fdt_node_str(const void *fdt, int node, const char *prop);
int         fdt_node_okay(const void *fdt, int node);
int         fdt_node_u32(const void *fdt, int node, const char *prop, uint32_t *out);
int         fdt_node_reg(const void *fdt, int node, int parent, int idx, uint64_t *addr, uint64_t *size);

#include "gfx.h"
extern surface_t g_back;
extern uint32_t *g_front;
extern int scr_w, scr_h;
extern volatile uint32_t g_front_gen;
#define SCR_TILE 16
extern uint32_t *g_tile_gen;
extern int scr_tw, scr_th;
int  screen_init(int w, int h);
void screen_present(int x, int y, int w, int h);
void screen_pointer(int x, int y, int shown);
void screen_pointer_poll(void);
int  hdmi_beam_near(int y0, int y1);
int  screen_resize(int w, int h);
void screen_scanout(int on);
void screen_fixed(uint32_t *fb, int w, int h);

typedef struct {
    uint16_t w, h, hz;
    uint32_t khz;
    uint16_t hfp, hs, hbp, vfp, vs, vbp;
    uint8_t  hpos, vpos;
} video_mode_t;
int  hdmi_init(void);
int  hdmi_connected(void);
int  hdmi_modes(const video_mode_t **m);
const char *hdmi_monitor(void);
const video_mode_t *hdmi_shown(void);
int  hdmi_show(const video_mode_t *m, const uint32_t *fb);
void hdmi_off(void);
void display_start(int *w, int *h);
void display_show(void);
void display_poll(void);
void display_restore(void);
int  display_count(void);
int  display_current(void);
void display_label(int i, char *out, int cap);
void display_choose(int i);
void display_status(char *out, int cap);
int  display_lit(void);
int  display_plugged(void);
int  display_sleep(void);
void display_wake(void);
void display_lcd_changed(void);

#define LCD_W 480
#define LCD_H 320
int  lcd_start(void);
int  lcd_restore(void);
void lcd_poll(void);
int  lcd_on(void);
int  lcd_lit(void);
int  lcd_found(void);
int  lcd_touch(void);
int  lcd_scaled(void);
int  lcd_mode(void);
void lcd_set_mode(int m);
int  lcd_flipped(void);
void lcd_set_flip(int on);
void lcd_calibrate(void);
int  lcd_sleep(void);
void lcd_wake(void);

int  screen_sleep_minutes(void);
void screen_sleep_cycle(int dir);
void screen_sleep_label(char *out, int cap);
int  screen_is_dark(void);

enum {
    KEY_NONE = 0,
    KEY_CHAR,
    KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_TAB, KEY_DELETE, KEY_INSERT,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9,
    KEY_F10, KEY_F11, KEY_F12,
    KEY_SUPER,
};
enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_SUPER = 8 };
enum { EV_KEY = 1, EV_POINTER };
typedef struct {
    uint8_t  type;
    uint8_t  key;
    uint8_t  mods;
    uint8_t  buttons;
    int32_t  ch;
    int16_t  x, y;
    int8_t   wheel;
    uint8_t  source;
} input_ev_t;
enum { SRC_USB = 1, SRC_VNC, SRC_QEMU, SRC_SERIAL, SRC_BT, SRC_TOUCH };

void input_key(int key, int ch, int mods, int source);
void input_pointer(int x, int y, int buttons, int wheel, int source);
void input_touch(int x, int y, int down, int source);
void input_touch_tick(void);
int  input_pop(input_ev_t *ev);
uint32_t input_count(int source);
uint64_t input_idle_ms(void);
int  input_from_hid(uint8_t usage, int shift, int *ch);
int  input_from_keysym(uint32_t sym, int *ch);
typedef struct { uint16_t type, code; int32_t value; } input_raw_t;
void input_raw_enable(int on);
int  input_raw_on(void);
void input_raw(int type, int code, int value);
int  input_raw_pop(input_raw_t *e);
int  input_raw_pending(void);
int  input_hid_to_evdev(int usage);
int  input_keysym_to_evdev(uint32_t sym);
void input_raw_keys(uint8_t old_mods, const uint8_t *old_keys, int nold, uint8_t mods, const uint8_t *keys, int n);
void input_raw_mouse(int dx, int dy, int wheel, int buttons);

int  musb_init(void);
void musb_poll(void);
int  musb_configured(void);
int  musb_busy(void);
int  usbh_init(void);
void usbh_poll(void);
int  usbh_device_list(char *out, int cap);
int  usbh_keyboards(void);
int  usbh_mice(void);
int  usbh_touchscreens(void);
const char *usbh_touch_name(void);

int  eth_init(void);
void eth_poll(void);
int  eth_link(void);
struct mini_netif *eth_netif(void);
int  eth_debug(char *out, int cap);
int  eqos_init(void);
void eqos_poll(void);
int  eqos_link(void);
struct mini_netif *eqos_netif(void);
int  eqos_debug(char *out, int cap);
int  eqos_tune(const char *q, char *out, int cap);

int  qemu_ramfb_init(uint32_t *fb, int w, int h);
int  virtio_init(void);
void virtio_poll(void);

#include "minet.h"

void netsvc_init(void);
void netsvc_poll(void);
void netsvc_jobs(void);
int  vnc_clients(void);
int  vnc_init(uint16_t port);
void vnc_poll(void);
extern char g_vnc_password[9];

void shell_init(void);
int  shell_frame(void);
void shell_toast(const char *title, const char *detail);
int  shell_quiet(void);
void shell_request_frame(void);

void splash_start(void);
int  splash_active(void);
void splash_dismiss(void);
void splash_draw(void);

typedef struct {
    uint32_t frames;
    uint64_t draw_us, draw_max;
    uint64_t present_us;
    uint32_t loops;
    uint64_t busy_max;
    uint32_t vnc_updates, vnc_rects;
    uint64_t vnc_bytes, vnc_scan_us, vnc_scan_max, vnc_pump_us;
    uint64_t pump_us, shell_us, vm_us;
    uint64_t t0;
} perf_t;
extern perf_t g_perf;
int perf_report(char *out, int cap);

uint32_t mini_rand(void);
const char *mini_version(void);
int  mini_uptime_str(char *out, int cap);
