// The browser's kmain: kernel/main.c's boot order, minus the hardware it
// can't have. boltos.js calls wasm_main once, then feeds it keys and mice.
#include <stdint.h>
#include "boot.h"
#include "framebuffer.h"
#include "console.h"
#include "serial.h"
#include "kprintf.h"
#include "kheap.h"
#include "pmm.h"
#include "pit.h"
#include "timeout.h"
#include "keyboard.h"
#include "mouse.h"
#include "fs.h"
#include "vfs.h"
#include "ns.h"
#include "users.h"
#include "keymap.h"
#include "kbdlayout.h"
#include "net.h"
#include "gui.h"
#include "string.h"
#include "buildid.h"

#define EXPORT(name) __attribute__((export_name(name)))

void stackguard_seed(void);
int  ttf_init(void);
void sysreg_init(void);
void gui_loop(void);
void shell_run(void);

static uint32_t g_boot_flags;
uint32_t    boot_flags(void)       { return g_boot_flags; }
int         boot_is_safe(void)     { return 0; }
int         boot_is_recovery(void) { return 0; }
const char *boot_mode_name(void)   { return "browser"; }

extern const uint8_t _binary_chime_wav_start[], _binary_chime_wav_end[];
extern const uint8_t _binary_blip_wav_start[], _binary_blip_wav_end[];
#define WP(n) extern const uint8_t _binary_##n##_jpg_start[], _binary_##n##_jpg_end[];
WP(mountain_1024x768) WP(mountain_1280x720) WP(mountain_1920x1080)
WP(aurora_1024x768) WP(aurora_1280x720) WP(aurora_1920x1080)
WP(aurora_light_1024x768) WP(aurora_light_1280x720) WP(aurora_light_1920x1080)

static void seed(const char *path, const uint8_t *start, const uint8_t *end) {
    char dir[FS_PATH_MAX];
    for (int i = 1; path[i]; i++) {
        if (path[i] != '/' || i >= (int)sizeof dir) continue;
        memcpy(dir, path, (uint64_t)i); dir[i] = 0;
        if (!fs_lookup(dir)) fs_create(dir, 1);
    }
    fs_node *n = fs_lookup(path);
    if (!n) n = fs_create(path, 0);
    if (n) fs_write(n, start, (uint32_t)(end - start));
}
#define SEEDWP(file, n) seed("/usr/share/wallpapers/" file ".jpg", _binary_##n##_jpg_start, _binary_##n##_jpg_end)

static struct bootinfo bi;

EXPORT("wasm_main") void wasm_main(int w, int h) {
    stackguard_seed();
    pmm_init(&bi);
    uint64_t pages = ((uint64_t)w * h * 4 + 4095) / 4096;
    bi.fb_addr = pmm_alloc_contig(pages);
    bi.fb_width = (uint32_t)w; bi.fb_height = (uint32_t)h;
    bi.fb_pitch = (uint32_t)w * 4; bi.fb_bpp = 32;

    serial_init();
    fb_init(&bi);
    console_init();
    kprintf("BoltOS %s in a browser tab: wasm32, %dx%d\n", BOLT_BUILD_ID, w, h);

    kheap_init();
    pit_init(1000);
    timeout_init();
    keyboard_init();
    mouse_init(w, h);

    fs_init();
    vfs_init();
    ns_init(); ns_boot();
    seed("/usr/share/sounds/chime.wav", _binary_chime_wav_start, _binary_chime_wav_end);
    seed("/usr/share/sounds/blip.wav",  _binary_blip_wav_start,  _binary_blip_wav_end);
    SEEDWP("mountain-1024x768", mountain_1024x768);
    SEEDWP("mountain-1280x720", mountain_1280x720);
    SEEDWP("mountain-1920x1080", mountain_1920x1080);
    SEEDWP("aurora-1024x768", aurora_1024x768);
    SEEDWP("aurora-1280x720", aurora_1280x720);
    SEEDWP("aurora-1920x1080", aurora_1920x1080);
    SEEDWP("aurora-light-1024x768", aurora_light_1024x768);
    SEEDWP("aurora-light-1280x720", aurora_light_1280x720);
    SEEDWP("aurora-light-1920x1080", aurora_light_1920x1080);

    users_init();
    keymap_init();
    kbd_layout_init();
    ttf_init();
    sysreg_init();
    net_init();
    kprintf("BoltOS is up. Launching desktop.\n");
    gui_run();
    shell_run();
}

// After wasm_bail (a fatal error deep in an app) the page calls this to put
// the desktop back on its feet, the way the real kernel's longjmp would.
EXPORT("wasm_resume") void wasm_resume(void) {
    void terminal_unwound(void);
    kprintf("(stopped by that error; the desktop carries on)\n");
    terminal_unwound();
    console_set_sink(0);
    gui_loop();
}

EXPORT("wasm_key") void wasm_key(int sc, int ext) { kbd_feed_set1((uint8_t)sc, ext); }

EXPORT("wasm_mouse") void wasm_mouse(int x, int y, int buttons, int wheel) {
    mouse_warp(x, y);
    mouse_inject(0, 0, (uint8_t)buttons, wheel);
}

EXPORT("wasm_fb") uint32_t wasm_fb(void) { return (uint32_t)bi.fb_addr; }
extern volatile uint32_t wasm_fb_gen;
EXPORT("wasm_fb_gen") uint32_t wasm_fb_generation(void) { return wasm_fb_gen; }

// Asyncify's save area: the call stack goes here while the page has its turn.
#define ASYNC_WORDS (1 << 18)
static uint32_t async_area[2 + ASYNC_WORDS];
EXPORT("wasm_async") uint32_t wasm_async(void) { return (uint32_t)(uintptr_t)async_area; }
EXPORT("wasm_async_size") uint32_t wasm_async_size(void) { return ASYNC_WORDS * 4; }
