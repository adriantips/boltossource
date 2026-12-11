#include <stdint.h>
#include "mini.h"
#include "fs.h"
#include "kprintf.h"
#include "kheap.h"
#include "buildid.h"
#include "font.h"
#include "stdio.h"
#include "string.h"
#include "wcn.h"
#include "wlan.h"
#include "bt.h"
#include "update.h"
#include "sound.h"
#include "music.h"

const char *mini_version(void) { return BOLT_VERSION " (" BOLT_BUILD_ID ")"; }

// No serial console on the 4 Pro yet, so the card keeps a copy of the log.
// A boot that hung in a step and got reset by the watchdog goes without that step this time
static int step(uint32_t n, const char *what) {
    if (!klog_step(n)) return 1;
    kprintf("[boot] an earlier boot hung while %s, so this one skips it\n", what);
    return 0;
}

static void card_log(void) {
    static char buf[49152];
    static int first = 1;
    if (g_plat != PLAT_A733) return;
    board_poll();   // each step of the boot buys another 16 s from the watchdog
    if (fs_mount() != 0) return;
    if (first) { first = 0; kprintf("[card] saving this log as BOOTLOG.TXT\n"); }
    uint32_t n = klog_snapshot(buf, sizeof buf);
    if (n) fs_write("/BOOTLOG.TXT", buf, n);
}

int mini_uptime_str(char *out, int cap) {
    uint64_t s = now_ms() / 1000;
    int d = (int)(s / 86400), h = (int)(s / 3600 % 24), m = (int)(s / 60 % 60);
    int n;
    if (d)      n = snprintf(out, (size_t)cap, "%dd %dh %dm", d, h, m);
    else if (h) n = snprintf(out, (size_t)cap, "%dh %dm", h, m);
    else        n = snprintf(out, (size_t)cap, "%dm %ds", m, (int)(s % 60));
    return n;
}

extern uint64_t g_idle_us;

perf_t g_perf;
int perf_report(char *out, int cap) {
    perf_t p = g_perf;
    uint64_t t = now_us(), dt = p.t0 ? t - p.t0 : 1;
    int vnc_perf(char *out, int cap, uint64_t window_us);
    memset(&g_perf, 0, sizeof g_perf);
    g_perf.t0 = t;
    uint32_t f = p.frames ? p.frames : 1, u = p.vnc_updates ? p.vnc_updates : 1;
    int n = snprintf(out, (size_t)cap,
        "window %lu ms\n"
        "frames %u (%lu.%lu/s), draw avg %lu us max %lu us, present avg %lu us\n"
        "loops %u (%lu/s), longest turn %lu us\n"
        "vnc updates %u (%lu.%lu/s), %u rects, %lu KiB (%lu KiB/s), scan avg %lu us max %lu us, pump %lu us total\n"
        "turns spent: links %lu ms, shell %lu ms, Firefox's machine %lu ms\n",
        (unsigned long)(dt / 1000),
        p.frames, (unsigned long)(p.frames * 10000000ull / dt / 10), (unsigned long)(p.frames * 10000000ull / dt % 10),
        (unsigned long)(p.draw_us / f), (unsigned long)p.draw_max, (unsigned long)(p.present_us / f),
        p.loops, (unsigned long)(p.loops * 1000000ull / dt), (unsigned long)p.busy_max,
        p.vnc_updates, (unsigned long)(p.vnc_updates * 10000000ull / dt / 10), (unsigned long)(p.vnc_updates * 10000000ull / dt % 10),
        p.vnc_rects, (unsigned long)(p.vnc_bytes >> 10), (unsigned long)((p.vnc_bytes * 1000000ull / dt) >> 10),
        (unsigned long)(p.vnc_scan_us / u), (unsigned long)p.vnc_scan_max, (unsigned long)p.vnc_pump_us,
        (unsigned long)(p.pump_us / 1000), (unsigned long)(p.shell_us / 1000), (unsigned long)(p.vm_us / 1000));
    if (n < cap) n += vnc_perf(out + n, cap - n, dt);
    return n;
}

void mini_pump(void) {
    static int depth;
    sound_pump();
    if (depth > 2) return;
    depth++;
    musb_poll();
    usbh_poll();
    eth_poll();
    wcn_poll();
    if (g_plat == PLAT_QEMU) virtio_poll();
    net_poll();
    inet_poll();
    netsvc_poll();
    board_poll();
    lcd_poll();
    depth--;
}
static uint64_t g_dtb;
uint64_t mini_dtb(void) { return g_dtb; }

void kmain(uint64_t dtb) {
    uint64_t t0 = now_ms();
    g_dtb = dtb;
    board_early(dtb);
    klog_init();
    kprintf("\n==================================================\n");
    kprintf("   BoltOS Mini %s\n", mini_version());
    kprintf("   %s, %lu MiB RAM, boot #%u\n", g_board_name,
            (unsigned long)(g_ram_size >> 20), klog_boot_count());
    kprintf("==================================================\n");
    uint64_t el; __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    extern uint32_t hyp_present;
    kprintf("[ok] EL%lu%s, MMU and caches on, dtb at %lx\n", el >> 2, hyp_present ? " (came in at EL2, kept for guests)" : "", dtb);

    kheap_init();
    board_init();
    irq_on();
    if (g_plat == PLAT_A733 && step(8, "raising the CPU clocks")) board_cpus_up();
    klog_step(0);
    kprintf("[ok] GIC and timer (1 kHz); CPU %u MHz\n", board_cpu_mhz());
    cores_init();
    card_log();

    font_init();
    kprintf("[%4lu ms] fonts\n", now_ms() - t0);
    int sw = 1024, sh = 600;
    display_start(&sw, &sh);
    screen_init(sw, sh);
    display_show();
    kprintf("[%4lu ms] screen\n", now_ms() - t0);
    card_log();

    int link = musb_init();
    if (link == 0) kprintf("[ok] USB-C port is a network adapter to the Mac\n");
    kprintf("[%4lu ms] USB-C\n", now_ms() - t0);
    usbh_init();
    kprintf("[%4lu ms] USB host\n", now_ms() - t0);
    card_log();
    if (g_plat == PLAT_QEMU) virtio_init();
    if (eth_init() == 0) kprintf("[%4lu ms] Ethernet\n", now_ms() - t0);
    card_log();
    net_init();
    netsvc_init();
    inet_init();
    shell_init();
    if (step(1, "reading the kept settings") && fs_mount() == 0) { fs_keep_restore(); wcn_keep_firmware(); }
    void shell_settings_restore(void);
    if (step(2, "restoring the settings")) shell_settings_restore();
    if (step(3, "starting sound")) sound_init();
    if (step(4, "checking for updates")) update_init();
    kprintf("[%4lu ms] the card's files\n", now_ms() - t0);
    void pkg_init(void);
    if (step(5, "loading packages")) pkg_init();
    kprintf("[%4lu ms] shell (wallpaper)\n", now_ms() - t0);
    board_led(1, 1);
    kprintf("[ok] up in %lu ms (%lu since power-on)\n", now_ms() - t0, now_ms());
    board_cores_log();
    int log_to_card = step(6, "saving the boot log");
    if (log_to_card) card_log();
    step(0, 0);

    splash_start();
    extern volatile uint64_t g_loop_ms;
    uint64_t next_card_log = now_ms() + 5000, next_alive = now_ms() + 15000;
    for (;;) {
        g_loop_ms = now_ms();
        // a line now and then, so a log that stops says when the loop did
        if (g_plat == PLAT_A733 && g_loop_ms >= next_alive && g_loop_ms - t0 < 300000) {
            next_alive = g_loop_ms + 15000;
            kprintf("[alive] %lu s up, %u turns of the main loop\n", (unsigned long)(g_loop_ms / 1000), g_perf.loops);
            eqos_say();
        }
        if (log_to_card && g_plat == PLAT_A733 && g_loop_ms >= next_card_log && g_loop_ms - t0 < 300000) {
            next_card_log = g_loop_ms + 5000;
            card_log();
        }
        uint64_t t_turn = now_us();
        mini_pump();
        uint64_t t_pump = now_us();
        g_perf.pump_us += t_pump - t_turn;
        int pkg_poll(void);
        if (!shell_quiet()) {
            if (pkg_poll()) shell_request_frame();
            if (update_poll()) shell_request_frame();
        }
        shell_frame();
        music_poll();
        uint64_t t_shell = now_us();
        g_perf.shell_us += t_shell - t_pump;
        netsvc_jobs();
        fs_poll();
        int lx_poll(void);
        lx_poll();
        void vm_poll(void);
        uint64_t t_vm = now_us();
        vm_poll();
        g_perf.vm_us += now_us() - t_vm;
        wifi_poll();
        bt_poll();
        uint64_t t = now_us();
        g_perf.loops++;
        if (t - t_turn > g_perf.busy_max) g_perf.busy_max = t - t_turn;
        if (musb_busy()) continue;
        wfi();
        g_idle_us += now_us() - t;
    }
}
