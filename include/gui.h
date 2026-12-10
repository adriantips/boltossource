#pragma once
#include <stdint.h>

typedef struct {
    uint32_t accent, accent_dim;
    uint32_t text, text_dim;
    uint32_t panel, panel2, panel3;
    uint32_t good, warn, bad;
    int      dark;
    uint32_t titlebar;
    uint32_t text_mute;
    uint32_t sep;
    uint32_t glass;
    int      glass_a;
    uint32_t sel;
} theme_t;
extern theme_t g_theme;

#define COL_ACCENT      (g_theme.accent)
#define COL_ACCENT_DIM  (g_theme.accent_dim)
#define COL_TEXT        (g_theme.text)
#define COL_TEXT_DIM    (g_theme.text_dim)
#define COL_PANEL       (g_theme.panel)
#define COL_PANEL_2     (g_theme.panel2)
#define COL_PANEL_3     (g_theme.panel3)
#define COL_GOOD        (g_theme.good)
#define COL_WARN        (g_theme.warn)
#define COL_BAD         (g_theme.bad)
#define COL_TITLEBAR    (g_theme.titlebar)
#define COL_TEXT_MUTE   (g_theme.text_mute)
#define COL_SEP         (g_theme.sep)
#define COL_SEL         (g_theme.sel)
#define THEME_DARK      (g_theme.dark)

void g_fill (int x, int y, int w, int h, uint32_t color);
void g_blend(int x, int y, int w, int h, uint32_t color, uint8_t alpha);
void g_rect (int x, int y, int w, int h, uint32_t color);
void g_hline(int x, int y, int w, uint32_t color);
void g_vline(int x, int y, int h, uint32_t color);
void g_round(int x, int y, int w, int h, int r, uint32_t color, uint8_t alpha);
void g_char (int x, int y, char c, uint32_t color, int scale);
void g_text (int x, int y, const char *s, uint32_t color, int scale);
int  g_text_width(const char *s, int scale);
enum { FONT_RETRO = 0, FONT_ARIAL = 1 };
void g_set_font(int face);
int  g_get_font(void);
void g_text_retro(int x, int y, const char *s, uint32_t color, int scale);
int  g_font_height(int scale);
int  g_underline_y(int scale);
int  g_glyph_ink(char c);
int  g_glyph_adv(char c, int scale);
void g_char_p(int x, int y, char c, uint32_t color, int scale, int italic);
int  g_text_width_pn(const char *s, int len, int scale);
int  g_text_pn(int x, int y, const char *s, int len, uint32_t color, int scale, int italic);
void g_blit(int dx, int dy, int dw, int dh, const uint32_t *src, int sw, int sh);
void g_set_clip(int x, int y, int w, int h);
void g_clear_clip(void);
void gui_icon(int id, int x, int y, int scale, uint32_t color);

typedef struct window window_t;
struct window {
    char     title[40];
    int      x, y, w, h;
    int      min_w, min_h;
    int      open;
    int      pinned;
    int      minimized, maximized;
    int      snapped;
    int      desk;
    int      rx, ry, rw, rh;
    int      z;
    uint32_t accent;
    int      icon;
    void (*draw) (window_t *, int cx, int cy, int cw, int ch);
    void (*key)  (window_t *, char c);
    void (*click) (window_t *, int lx, int ly);
    void (*rclick)(window_t *, int lx, int ly);
    void (*drag) (window_t *, int lx, int ly);
    void (*scroll)(window_t *, int delta);
    void (*tick) (window_t *);
    void  *st;
    int    track_hover;
    int    lazy_tick;
};

enum { SNAP_NONE = 0, SNAP_L, SNAP_R, SNAP_TL, SNAP_TR, SNAP_BL, SNAP_BR, SNAP_MAX };

enum { ICON_NONE = 0, ICON_TERMINAL, ICON_TASKMGR, ICON_START, ICON_FILES, ICON_SETTINGS,
       ICON_BROWSER, ICON_FOLDER, ICON_FILE, ICON_TRASH, ICON_CALC, ICON_CLOCK, ICON_NOTES, ICON_CALENDAR, ICON_PIANO, ICON_PAINT, ICON_MINES, ICON_SNAKE, ICON_2048, ICON_STOPWATCH, ICON_SYSINFO, ICON_LIFE, ICON_TTT, ICON_COLOR, ICON_MEMORY, ICON_MATRIX, ICON_CODE, ICON_DOOM, ICON_OLDBROWSER, ICON_SHEETS, ICON_IMAGE, ICON_MUSIC, ICON_TASKS, ICON_CONTACTS, ICON_INSTALL, ICON_SECURITY, ICON_SOFTWARE, ICON_MEDIA, ICON_NETWORK, ICON_MIXER, ICON_DEVICE, ICON_CHARMAP, ICON_SNIP, ICON_CARDS, ICON_CLIPBOARD, ICON_STRIKE, ICON_GAMEBOY, ICON_CRAFT,
       ICON_LOGS, ICON_PC, ICON_DRIVE, ICON_USB, ICON_HOME, ICON_DESKTOPF, ICON_DOCS, ICON_DOWNLOADS,
       ICON_PICTURES, ICON_MUSICF, ICON_VIDEOS, ICON_TRASH_FULL, ICON_FILE_TEXT, ICON_FILE_CODE,
       ICON_FILE_IMAGE, ICON_FILE_AUDIO, ICON_FILE_VIDEO, ICON_FILE_ARCHIVE, ICON_FILE_EXE,
       ICON_FILE_WEB, ICON_FILE_SHEET, ICON_USER, ICON_COUNT };

window_t *gui_add_window(const char *title, int w, int h, uint32_t accent, int icon);
void      gui_open(window_t *win);
void      gui_focus(window_t *win);
void      gui_show_unfocused(window_t *win);
void      gui_request_redraw(void);
void      gui_redraw_window(window_t *win);
int       gui_mouse_x(void);
int       gui_mouse_y(void);
int       gui_cpu_load(void);
void      gui_frame_stats(int *frames, int *last_ms10, int *avg_ms10, int *max_ms10);
void      gui_frame_stages(int ms10[4], int *ndmg_worst);
void      gui_bench(void);
void      gui_motion_apply(void);
int       gui_motion_reduced(void);
int       gui_frame_copy_us(void);
int       gui_blend_us(void);
int       gui_screen_w(void);
int       gui_screen_h(void);
int       gui_panel_w(void);
int       gui_panel_h(void);
int       gui_window_focused(window_t *win);
void      gui_run(void);
void      gui_loop(void);
void      gui_pump(void);
void      gui_logout(void);

int  gui_desk_count(void);
int  gui_desk_current(void);
int  gui_desk_goto(int d);
int  gui_desk_send(int d);
int  gui_desk_windows(int d, char *out, uint32_t cap);

int  gui_snap_focused(int zone);
int  gui_focused_rect(char *title, uint32_t cap,
                      int *x, int *y, int *w, int *h, int *zone);

void      gui_lock(void);
int       gui_locked(void);
void      gui_set_idle_lock(int minutes);
int       gui_idle_lock(void);

void      gui_apply_display(void);

struct fs_node;
void gui_desktop_add(struct fs_node *node, const char *label, int icon);
void gui_desktop_add_app(window_t *win, const char *label, int icon);
void gui_begin_item_drag(struct fs_node *node, const char *label, int icon);

void terminal_app_init(void);
void oldbrowser_app_init(void);
void taskmgr_app_init(void);
void settings_app_init(void);
void installer_app_init(void);
void software_app_init(void);
void logs_app_init(void);
void security_app_init(void);
void network_app_init(void);
void network_app_open(void);
void mixer_app_init(void);
void mixer_app_open(void);
void browser_app_init(void);
void files_app_init(void);
void ide_app_init(void);
void calc_app_init(void);
void clock_app_init(void);
void notes_app_init(void);
void tasks_app_init(void);
void contacts_app_init(void);
void notes_open_path(const char *path);
void sheets_app_init(void);
void sheets_open_path(const char *path);
void imgview_app_init(void);
void imgview_open_path(const char *path);
void music_app_init(void);
void music_halt(void);

void media_app_init(void);
void media_open_path(const char *path);
void media_open_path_bg(const char *path);
void media_pump(void);
void media_halt(void);
void media_toggle(void);
void media_stop(void);
int  media_skip(int delta);
int  media_select(int i);
void media_seek_ms(uint32_t ms);
uint32_t media_position_ms(void);
uint32_t media_duration_ms(void);
int  media_playing(void);
int  media_loaded(void);
const char *media_track(void);
const char *media_format(void);
const char *media_status(void);
const char *media_folder(void);
int  media_repeat(void);
void media_set_repeat(int on);
int  media_index(void);
int  media_list(int i, const char **name);
void gui_set_wallpaper_image(const char *path);
const char *gui_wallpaper_path(void);
uint32_t   *gui_wallpaper_px(void);
int         gui_wallpaper_version(void);
void gui_clear_wallpaper_image(void);
void gui_toast(const char *msg);
void gui_notify(int level, const char *source, const char *text);
void gui_prompt(const char *title, const char *initial, void (*cb)(const char *));
void calendar_app_init(void);
void piano_app_init(void);
void paint_app_init(void);
void mines_app_init(void);
void snake_app_init(void);
void g2048_app_init(void);
void stopwatch_app_init(void);
void devmgr_app_init(void);
void charmap_app_init(void);
void snip_app_init(void);
void solitaire_app_init(void);
void clipboard_app_init(void);
void clipboard_app_open(void);
void sysinfo_app_init(void);
void life_app_init(void);
void ttt_app_init(void);
void colorpick_app_init(void);
void memory_app_init(void);
void matrix_app_init(void);
void doom_app_init(void);
void doom_pump(void);
void strike_app_init(void);
void strike_pump(void);
void gameboy_app_init(void);
void gameboy_pump(void);
void boltcraft_app_init(void);
void files_open_node(struct fs_node *n);
void files_launch(struct fs_node *n);
