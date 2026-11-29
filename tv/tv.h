#pragma once
#include <stdint.h>
#include "gfx.h"
#include "font.h"

extern int tv_w, tv_h;
#define UI_DENSITY 80
#define S(v)  ((int)(((long)(v) * tv_h * UI_DENSITY + 54000) / 108000))

uint64_t tv_now_ms(void);
void     tv_clock(int *h, int *m, int *s, int *wday, int *day, int *mon, int *year);
const char *tv_month_name(int mon);
const char *tv_day_name(int wday);

enum {
    K_NONE = 0,
    K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK, K_HOME,
    K_CHUP, K_CHDN, K_VOLUP, K_VOLDN, K_MUTE, K_GUIDE, K_INFO,
    K_CHAR,
    K_ERASE,
    K_TAB,
};
typedef struct { int k; int ch; } tvkey_t;

enum {
    BG_FILM = 0,
    BG_FILM_DIM,
    BG_NONE,
};
typedef struct view {
    const char *name;
    int  backdrop;
    void (*enter)(void);
    void (*leave)(void);
    void (*key)(tvkey_t k);
    void (*pointer)(int x, int y, int click, int wheel);
    void (*draw)(uint64_t now);
    void (*tick)(uint64_t now);
} view_t;

void tv_push(const view_t *v);
void tv_redraw(void);
float tv_view_t(void);
void tv_text_mode(int on);
uint32_t tv_log_snapshot(char *out, uint32_t cap);
void tv_pop(void);
uint64_t tv_idle_ms(void);
void tv_update_init(void);
void tv_go_home(void);
const view_t *tv_top(void);
int  tv_pointer_visible(void);

void tv_toast(const char *title, const char *detail);
void tv_volume_changed(void);
void tv_set_brightness(int pct);
int  tv_brightness(void);

typedef struct {
    const char    *key;
    const char    *title;
    const char    *place;
    const char    *channel;
    const char    *blurb;
    const char    *credit;
    uint32_t       tint;
    const uint8_t *m1v, *m1v_end;
    const uint8_t *jpg, *jpg_end;
} film_t;
extern const film_t tv_films[];
extern const int    tv_nfilms;

typedef struct plm_video_t plm_video_t;
typedef struct plm_buffer_t plm_buffer_t;
typedef struct {
    plm_video_t  *v;
    plm_buffer_t *buf;
    int        film;
    int        w, h;
    double     fps;
    uint64_t   t0;
    uint64_t   shown;
    uint32_t  *rgb;
    uint32_t   cap;
    int        have;
    uint64_t   decoded;
    uint32_t   decode_us;
} player_t;

int  player_open(player_t *p, int film);
void player_close(player_t *p);
int  player_tick(player_t *p, uint64_t now);
void player_draw(const player_t *p, int x, int y, int w, int h, int alpha);
uint32_t player_average(const player_t *p);

void shell_film_lock(int film);
void shell_film_unlock(void);
int  shell_film_current(void);
const player_t *shell_player(void);

const uint32_t *film_still(int film, int *w, int *h);

enum {
    ART_LIVE = 0, ART_APPLETV, ART_HDMI, ART_WEB, ART_SHIELD, ART_SETTINGS,
    ART_YOUTUBE, ART_NETFLIX, ART_PRIME, ART_DISNEY, ART_HBOMAX,
    ART_TILES,
    GL_BOLT = 0, GL_CHEV_R, GL_CHEV_L, GL_CHEV_U, GL_CHEV_D, GL_VOL, GL_MUTE,
    GL_WIFI, GL_ETHER, GL_GLOBE, GL_SHIELD, GL_SHIELD_OFF, GL_SEARCH, GL_BACK,
    GL_RELOAD, GL_LOCK, GL_CLOSE, GL_POWER, GL_MOON, GL_SUN, GL_IMAGE, GL_INFO,
    GL_TV, GL_FILM, GL_CHECK, GL_PLAY, GL_UNPLUG, GL_CLOCK, GL_HOME, GL_KEYBOARD,
    GL_STAR, GL_LIST, GL_CPU, GL_RESTART,
    GL_COUNT
};
void art_init(void);
void art_tile(int id, int x, int y, int size, int alpha);
void art_glyph(int id, int cx, int cy, int size, uint32_t color, int alpha);

typedef struct {
    backdrop_t bd;
    int        x, y, w, h;
    uint64_t   when;
} glasscache_t;
void ui_glass(glasscache_t *gc, int x, int y, int w, int h, int r, int strength, int alpha);
void ui_rim(int x, int y, int w, int h, int r, int alpha);
void ui_focus(int x, int y, int w, int h, int r, int alpha);
void ui_spinner(int cx, int cy, int r, uint64_t now, uint32_t color);
void ui_glow(int cx, int cy, int rx, int ry, uint32_t color, int alpha);
void ui_slider(int x, int y, int w, int pct, int focused);
void ui_switch(int x, int cy, int on, int focused);
void ui_progress(int x, int y, int w, int h, int pct, uint32_t color);
int  ui_hit(int px, int py, int x, int y, int w, int h);
float ui_ease(float cur, float target, uint64_t dt, int ms);
void ui_scrim_top(int h, int alpha);
void ui_scrim_bottom(int h, int alpha);
void ui_scrim_left(int w, int alpha);
int  ui_text(int face, int px, int x, int cy, const char *s, uint32_t color, int alpha, int align);
int  ui_text_shadow(int face, int px, int x, int cy, const char *s, uint32_t color, int alpha, int align);
int  ui_wrap(int face, int px, int x, int top, int w, int line_h, int max_lines,
             const char *s, uint32_t color, int alpha);
void fmt_int(char *out, int cap, long v);
void fmt_time(char *out, int cap, int h, int m);

typedef struct {
    char        text[256];
    int         r, c, last_typed, active;
    const char *title, *done;
} osk_t;
void osk_begin(osk_t *k, const char *initial, const char *title, const char *done);
int  osk_key(osk_t *k, tvkey_t key);
void osk_draw(const osk_t *k, uint64_t now, int alpha);

extern const view_t view_home, view_live, view_input, view_web, view_adblock,
                    view_settings, view_youtube, view_ytplay, view_stream;
enum { SVC_NETFLIX = 0, SVC_PRIME, SVC_DISNEY, SVC_HBOMAX, SVC_COUNT };
void stream_select(int service);
void settings_open_streaming(void);
void settings_open_about(void);
void input_select(int which);
void web_open(const char *url);
void live_tune(int channel);
int  live_channel(void);

typedef struct {
    int volume;
    int muted;
    int brightness;
    int picture;
    int film;
    int film_info;
    int clock24;
    int utc_offset;
    int sounds;
    int sleep_min;
    uint64_t sleep_at;
    int adblock;
} tvsettings_t;
extern tvsettings_t tvs;
void settings_defaults(void);
void settings_apply_picture(void);
const uint8_t *settings_picture_lut(void);

enum { NET_DOWN = 0, NET_PROBING, NET_DHCP, NET_UP, NET_NOLINK };
void netsvc_start(void);
int  netsvc_get(const char *url, const char *headers, char *buf, uint32_t cap, int *status);
int  netsvc_state(void);
const char *netsvc_nic(void);
uint32_t netsvc_ip(void);
uint32_t netsvc_gw(void);
uint32_t netsvc_dns(void);
int  netsvc_clock_synced(void);
void fmt_ip(char *out, uint32_t ip);

enum { FETCH_IDLE = 0, FETCH_QUEUED, FETCH_RUNNING, FETCH_DONE, FETCH_FAILED, FETCH_CANCELLED };
typedef struct fetch {
    char      url[1024];
    char     *buf;
    uint32_t  cap;
    volatile int state;
    int       len;
    int       status;
    char      location[1024];
    const char *headers;
    void      (*run)(struct fetch *f);
    void       *arg;
} fetch_t;
int  netsvc_fetch(fetch_t *f);
int  netsvc_call(fetch_t *f, void (*run)(fetch_t *f), void *arg);
void netsvc_cancel(fetch_t *f);

int  adblock_host_blocked(const char *host);
int  adblock_url_blocked(const char *url);
int  adblock_element_hidden(const char *tag, const char *id, const char *cls);
int  adblock_list_size(void);
uint32_t adblock_blocked_total(void);
uint32_t adblock_blocked_dns(void);
uint32_t adblock_blocked_web(void);
uint32_t adblock_hidden_elements(void);
void adblock_note_hidden(int n);
int  adblock_recent(int i, const char **host, uint32_t *count);

void sfx_init(void);
void sfx_move(void);
void sfx_select(void);
void sfx_back(void);
void sfx_volume(void);
