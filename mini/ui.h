#pragma once
#include <stdint.h>
#include "mini.h"
#include "gfx.h"
#include "font.h"
#include "boltmark.h"

#define S(v) ((int)(((long)(v) * scr_h + 300) / 600))

typedef struct app {
    const char *name;
    uint32_t    tint;
    int         glyph;
    void (*open)(void);
    void (*key)(const input_ev_t *e);
    void (*pointer)(const input_ev_t *e, int x, int y, int w, int h);
    void (*draw)(int x, int y, int w, int h);
    int  (*tick)(void);
    int  (*esc)(void);
} app_t;

extern const app_t app_browser, app_code, app_terminal, app_monitor, app_notes, app_clock, app_settings, app_packages,
                   app_soundcloud;

enum { G_TERMINAL, G_MONITOR, G_NOTES, G_CLOCK, G_SETTINGS, G_MAC, G_KEYBOARD,
       G_POWER, G_CHECK, G_CHEVRON, G_CLOSE, G_DOT, G_GLOBE, G_WIFI, G_BLUETOOTH, G_LOCK,
       G_PACKAGE, G_CHAT, G_CODE, G_FOLDER, G_FILE, G_PLAY, G_STOP, G_UPDATE, G_MUSIC, G_SPEAKER };

typedef struct {
    int      wallpaper;
    int      accent_i;
    uint32_t accent;
    uint32_t bg, bar, surface, line;
    uint32_t sel;
    uint32_t text, sub, faint;
    uint32_t panel;
    int      panel_a;
    int      dark;
} theme_t;
extern theme_t th;
extern const char *const wallpaper_names[3];
extern const char *const accent_names[6];
void theme_set(int wallpaper, int accent);

void ui_card(int id, int x, int y, int w, int h, int r);
void ui_glyph(int id, int cx, int cy, int size, uint32_t color);
void ui_tile(const app_t *a, int x, int y, int size, int on);
int  ui_row(int x, int y, int w, const char *label, const char *value, int sel);
void ui_keycap(int x, int cy, const char *label);
int  ui_hit(int px, int py, int x, int y, int w, int h);

void shell_go_home(void);
void shell_fullscreen(int on);
int  shell_is_fullscreen(void);
void shell_quiet_mode(int quiet, int awake);
void shell_open(const app_t *a);
int  shell_add_app(const app_t *a);
void shell_remove_app(const app_t *a);
const app_t *shell_current(void);
void shell_request_frame(void);
int  shell_cpu_load(void);
int  shell_cpu_history(uint8_t *out, int n);
int  shell_mac_connected(void);
extern uint64_t g_idle_us;
void clock_text(char *hm, int hm_cap, char *date, int date_cap);
void shell_settings_save(void);
void settings_show_updates(void);
void clip_set(const char *s, int n);
const char *clip_get(int *n);
void clip_from_viewer(const char *s, int n);
uint32_t clip_gen(void);
void shell_settings_restore(void);
