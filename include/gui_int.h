#pragma once
#include <stdint.h>
#include "gui.h"
#include "gfx.h"
#include "font.h"
#include "icons.h"

#define TITLE_H     32
#define WIN_R       10
#define MAX_WIN     48
#define NDESK       4
#define ISLAND_H    56
#define ISLAND_GAP  6
#define SHELF_H     (ISLAND_H + 2 * ISLAND_GAP)

enum { L_DESK = 0, L_WIN, L_SHELL, L_POPUP, L_TOAST, L_MODAL, L_NLAYERS };

extern window_t wm_wins[MAX_WIN];
extern int      wm_nwin;
extern int      wm_focus;
extern int      wm_desk;
extern int      wm_ztop;
extern int      wm_drag;

int  wm_on_desk(const window_t *w);
int  wm_topmost(void);
int  wm_index(const window_t *w);
void wm_desk_goto(int d);
void wm_close(int i);
void wm_minimize(int i);
void wm_toggle_from_dock(int i);
void wm_snap(window_t *w, int zone);
void wm_maximize_toggle(window_t *w);
int  wm_visual(int i, rect_t *r, int *alpha);
const surface_t *wm_surface(int i);

void gui_damage(int x, int y, int w, int h, int layer);
void gui_damage_all(void);
void gui_window_stale(int i);
void gui_all_stale(void);
void gui_animating(void);
uint64_t gui_now(void);

int  gui_mx(void);
int  gui_my(void);
uint32_t *gui_wallpaper_px(void);
int  gui_wallpaper_version(void);
int  gui_wallpaper_is_image(void);
const char *gui_wallpaper_path(void);
void gui_set_wallpaper_style(void);
int  gui_snap_hint(void);
void gui_snap_rect(int zone, rect_t *r);
int  gui_damage_under(int x, int y, int w, int h, int layer);
surface_t *gui_bb(void);
void gui_present_all(void);
void gui_present_rect(int x, int y, int w, int h);
void gui_cursor_show(int on);
void gui_cursor_update(void);
extern uint64_t gui_last_input_tick;
void gui_screenshot_now(void);
void gui_record_toggle_now(void);

static inline float ease_out(float t)   { t = 1.0f - t; return 1.0f - t * t * t; }
static inline float ease_in(float t)    { return t * t * t; }
static inline float ease_inout(float t) {
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - (-2.0f * t + 2.0f) * (-2.0f * t + 2.0f) * (-2.0f * t + 2.0f) / 2.0f;
}
static inline float ease_back(float t)  {
    const float c1 = 1.70158f, c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}
static inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
extern int gui_motion_off;
static inline int motion_ms(int ms) { return gui_motion_off ? 0 : ms; }

static inline float anim_t(uint64_t now, uint64_t t0, int dur) {
    if (now < t0) return 0.0f;
    if (dur <= 0 || gui_motion_off || now >= t0 + (uint64_t)dur) return 1.0f;
    return (float)(now - t0) / (float)dur;
}

void shell_init(void);
void shell_tick(uint64_t now);
int  shell_update(uint64_t now);
void shell_prepare(void);
void shell_capture(int layer);
void shell_draw(int layer);
void shell_draw_desktop(void);
void shell_draw_snap(void);
int  shell_mouse_down(int x, int y, int button);
int  shell_mouse_desktop(int x, int y, int button);
void shell_window_menu(int win, int x, int y);
void shell_mouse_move(int x, int y, int buttons);
void shell_mouse_up(int x, int y, int button);
int  shell_dragging(void);
int  shell_wheel(int x, int y, int dz);
int  shell_key(char c);
int  shell_modal(void);
int  shell_cursor(int x, int y);
void shell_toggle_start(void);
void shell_close_popups(void);
void shell_switcher(int dir);
void shell_switcher_poll(void);
int  shell_dock_rect(int win, rect_t *r);
void shell_launched(int win);
void shell_theme_changed(void);
void shell_note(void);

void chrome_draw(window_t *w, int focused, int hot, int maximized);
void chrome_edge(window_t *w, int maximized);
int  chrome_button_at(window_t *w, int x, int y);
int  chrome_group_at(window_t *w, int x, int y);
void window_shadow(int x, int y, int w, int h, int r, int focused, int alpha);

extern int login_active;
void login_begin(void);
void login_lock(void);
int  login_frame(uint64_t now);
void login_key(char c);
void login_mouse(int x, int y, int down);
int  login_transition(uint64_t now, int *alpha);
void login_draw_over(int alpha);
