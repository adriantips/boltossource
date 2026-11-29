#include <stdint.h>
#include "gui.h"
#include "gfx.h"
#include "font.h"
#include "icons.h"
#include "audio.h"
#include "mixer.h"
#include "sound.h"
#include "fs.h"
#include "users.h"
#include "kheap.h"
#include "keyboard.h"
#include "string.h"
#include "pit.h"

#define CHUNK_MS      500u
#define CHUNK_FRAMES  (AUDIO_RATE / 1000u * CHUNK_MS)
#define SLICES        16
#define PEAKS         256
#define PLMAX         64
#define SEEK_STEP_MS  5000u

#define AHEAD_MS      150u
#define AHEAD_FRAMES  (AUDIO_RATE / 1000u * AHEAD_MS)

static window_t *win;

static snd_t    trk;
static char     name[FS_NAME_MAX];
static int      have;
static int      playing;
static int      repeat = 1;
static const char *problem = "";

static int16_t *chunk;
static uint32_t chunk_frames;
static uint32_t chunk_pos_ms;
static uint64_t chunk_tick;
static uint32_t chunk_slice0;
static uint32_t fill;
static uint32_t fill_pos_ms;
static int      drained;

static uint8_t  peaks[PEAKS];
static uint32_t peak_head;

static char pl_dir[FS_PATH_MAX] = "/usr/share/sounds";
static char pl[PLMAX][FS_NAME_MAX];
static int  pl_n, pl_cur = -1, pl_scroll;
static int  picked;

static int load_index(int i);

static void basename_of(const char *path, char *out, uint32_t cap) {
    const char *b = path;
    for (const char *s = path; *s; s++) if (*s == '/') b = s + 1;
    strlcpy(out, b, cap);
}

static void join(const char *dir, const char *leaf, char *out, uint32_t cap) {
    out[0] = 0;
    strlcat(out, dir, cap);
    uint32_t l = (uint32_t)strlen(out);
    if (l && out[l - 1] != '/') strlcat(out, "/", cap);
    strlcat(out, leaf, cap);
}

static void mmss(uint32_t ms, char *out) {
    uint32_t s = ms / 1000, m = s / 60, h = m / 60;
    int n = 0;
    s %= 60; m %= 60;
    if (h) {
        out[n++] = (char)('0' + h % 10);
        out[n++] = ':';
        out[n++] = (char)('0' + m / 10);
    } else if (m >= 10) {
        out[n++] = (char)('0' + m / 10);
    }
    out[n++] = (char)('0' + m % 10);
    out[n++] = ':';
    out[n++] = (char)('0' + s / 10);
    out[n++] = (char)('0' + s % 10);
    out[n] = 0;
}

static void utoa_small(uint32_t v, char *out) {
    char tmp[12];
    int n = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return; }
    while (v && n < 11) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}

static void release_device(void) {
    audio_stop();
    chunk_frames = 0;
    fill = 0;
    drained = 0;
}

static void drop_track(void) {
    playing = 0;
    have = 0;
    release_device();
    snd_close(&trk);
    name[0] = 0;
}

static void measure(const int16_t *pcm, uint32_t frames) {
    if (!frames) return;
    uint32_t per = frames / SLICES;
    if (!per) per = frames;
    for (uint32_t s = 0; s < SLICES; s++) {
        uint32_t a = s * per, b = a + per;
        if (b > frames) b = frames;
        int32_t hi = 0;
        for (uint32_t i = a; i < b; i++) {
            int32_t v = pcm[i * 2];
            if (v < 0) v = -v;
            if (v > hi) hi = v;
        }
        peaks[peak_head % PEAKS] = (uint8_t)(hi >> 7);
        peak_head++;
        if (b >= frames) {
            for (uint32_t k = s + 1; k < SLICES; k++) { peaks[peak_head % PEAKS] = 0; peak_head++; }
            return;
        }
    }
}

static void decode_ahead(void) {
    if (!have || !chunk || drained) return;
    uint32_t budget = AHEAD_FRAMES;
    while (fill < CHUNK_FRAMES && budget) {
        if (!fill) fill_pos_ms = snd_position_ms(&trk);
        uint32_t want = CHUNK_FRAMES - fill;
        if (want > budget) want = budget;
        uint32_t got = snd_step(&trk, chunk + (uint64_t)fill * 2, want);
        if (!got) { drained = 1; return; }
        fill   += got;
        budget -= (got < budget) ? got : budget;
    }
}

static int push_chunk(void) {
    if (!have || !chunk || !fill) return 0;
    chunk_slice0 = peak_head;
    measure(chunk, fill);
    chunk_frames = fill;
    chunk_pos_ms = fill_pos_ms;
    chunk_tick = pit_ticks();
    audio_play_async_ch(MIX_MEDIA, chunk, fill);
    fill = 0;
    return 1;
}

static int prime_chunk(void) {
    if (!have || !chunk) return 0;
    while (fill < CHUNK_FRAMES && !drained) decode_ahead();
    return push_chunk();
}

static void track_finished(void) {
    release_device();
    if (pl_n > 1 && pl_cur >= 0 && pl_cur + 1 < pl_n) { load_index(pl_cur + 1); return; }
    if (repeat) {
        if (pl_n > 1) { load_index(0); return; }
        snd_seek_ms(&trk, 0);
        drained = 0;
        if (prime_chunk()) return;
    }
    playing = 0;
    if (have) snd_seek_ms(&trk, 0);
}

void media_pump(void) {
    if (!playing) return;
    if (win && !win->open) { media_halt(); return; }
    if (!audio_pcm_ok()) { playing = 0; problem = "no PCM audio device"; return; }
    if (audio_busy()) {
        decode_ahead();
        uint32_t span = chunk_frames / (AUDIO_RATE / 1000u);
        if (pit_ticks() - chunk_tick < (uint64_t)span + 500u) return;
    }
    if (!push_chunk() && !prime_chunk()) track_finished();
}

void media_halt(void) {
    if (!playing) return;
    playing = 0;
    release_device();
}

static void scan_dir(const char *dir) {
    pl_n = 0; pl_cur = -1; pl_scroll = 0;
    strlcpy(pl_dir, dir, sizeof pl_dir);
    fs_node *d = fs_lookup(dir);
    if (!d || !d->is_dir) return;
    for (fs_node *c = d->child; c && pl_n < PLMAX; c = c->next) {
        if (c->is_dir || !snd_is_audio_name(c->name)) continue;
        int at = pl_n;
        while (at > 0 && strcmp(pl[at - 1], c->name) > 0) {
            strlcpy(pl[at], pl[at - 1], FS_NAME_MAX);
            at--;
        }
        strlcpy(pl[at], c->name, FS_NAME_MAX);
        pl_n++;
    }
}

static int open_file(const char *path) {
    drop_track();
    problem = "";
    basename_of(path, name, sizeof name);

    const char *err = "cannot open";
    if (snd_open(path, &trk, &err) != 0) { problem = err; return -1; }

    if (!chunk) {
        chunk = (int16_t *)kmalloc((uint64_t)CHUNK_FRAMES * 4);
        if (!chunk) { snd_close(&trk); problem = "out of memory"; return -1; }
    }
    have = 1;
    if (!audio_pcm_ok()) problem = "no PCM audio device";
    return 0;
}

static int load_index(int i) {
    if (i < 0 || i >= pl_n) return -1;
    char path[FS_PATH_MAX];
    join(pl_dir, pl[i], path, sizeof path);
    pl_cur = i;
    if (open_file(path) != 0) { playing = 0; return -1; }
    music_halt();
    playing = audio_pcm_ok();
    if (playing && !prime_chunk()) playing = 0;
    return 0;
}

static void open_path(const char *path, int focus) {
    if (!path || !path[0]) return;
    picked = 1;
    char dir[FS_PATH_MAX], leaf[FS_NAME_MAX];
    basename_of(path, leaf, sizeof leaf);
    strlcpy(dir, path, sizeof dir);
    int cut = (int)strlen(dir) - (int)strlen(leaf) - 1;
    if (cut <= 0) strlcpy(dir, "/", sizeof dir);
    else          dir[cut] = 0;

    scan_dir(dir);
    int idx = -1;
    for (int i = 0; i < pl_n; i++) if (strcmp(pl[i], leaf) == 0) { idx = i; break; }

    if (idx >= 0) {
        load_index(idx);
    } else {
        if (open_file(path) == 0) {
            pl_n = 0; pl_cur = -1;
            music_halt();
            playing = audio_pcm_ok();
            if (playing && !prime_chunk()) playing = 0;
        }
    }
    if (win) { if (focus) gui_open(win); else gui_show_unfocused(win); }
    gui_redraw_window(win);
}

void media_open_path(const char *path) { open_path(path, 1); }

void media_open_path_bg(const char *path) { open_path(path, 0); }

void media_toggle(void) {
    if (!have) { if (pl_n > 0) load_index(pl_cur >= 0 ? pl_cur : 0); return; }
    if (playing) {
        uint32_t audible = media_position_ms();
        playing = 0;
        release_device();
        snd_seek_ms(&trk, audible);
        return;
    }
    if (!audio_pcm_ok()) { problem = "no PCM audio device"; return; }
    music_halt();
    playing = 1;
    if (snd_done(&trk)) { snd_seek_ms(&trk, 0); drained = 0; }
    if (!prime_chunk()) playing = 0;
}

void media_stop(void) {
    playing = 0;
    release_device();
    if (have) snd_seek_ms(&trk, 0);
}

int media_skip(int delta) {
    if (pl_n <= 0) return -1;
    int i = pl_cur < 0 ? 0 : pl_cur + delta;
    if (i < 0) i = pl_n - 1;
    if (i >= pl_n) i = 0;
    return load_index(i);
}

int media_select(int i) { return load_index(i); }

void media_seek_ms(uint32_t ms) {
    if (!have) return;
    uint32_t dur = snd_duration_ms(&trk);
    if (ms > dur) ms = dur;
    snd_seek_ms(&trk, ms);
    release_device();
    if (playing && !prime_chunk()) playing = 0;
    gui_redraw_window(win);
}

uint32_t media_position_ms(void) {
    if (!have) return 0;
    if (!chunk_frames) return snd_position_ms(&trk);
    uint32_t span = chunk_frames / (AUDIO_RATE / 1000u);
    uint64_t el = pit_ticks() - chunk_tick;
    if (el > span) el = span;
    return chunk_pos_ms + (uint32_t)el;
}

uint32_t    media_duration_ms(void) { return have ? snd_duration_ms(&trk) : 0; }
int         media_playing(void)     { return playing; }
int         media_loaded(void)      { return have; }
const char *media_track(void)       { return have ? name : ""; }
const char *media_format(void)      { return have ? snd_describe(&trk) : ""; }
const char *media_status(void)      { return problem; }
const char *media_folder(void)      { return pl_dir; }
int         media_repeat(void)      { return repeat; }
void        media_set_repeat(int on){ repeat = on ? 1 : 0; }
int         media_index(void)       { return pl_cur; }

int media_list(int i, const char **out) {
    if (out && i >= 0 && i < pl_n) *out = pl[i];
    return pl_n;
}

enum { H_PLAY = 1, H_STOP, H_PREV, H_NEXT, H_REPEAT, H_MUTE, H_SEEK, H_VOL, H_TRACK0 };

typedef struct { int x, y, w, h, id; } hot_t;
static hot_t hots[PLMAX + 12];
static int   nhot, ox, oy;
static int   grab;
static int   list_y, list_rows = 1;
static const int row_h = 30;

static void reg(int x, int y, int w, int h, int id) {
    if (nhot < (int)(sizeof hots / sizeof hots[0])) {
        hots[nhot].x = x - ox; hots[nhot].y = y - oy;
        hots[nhot].w = w;      hots[nhot].h = h;
        hots[nhot].id = id;
        nhot++;
    }
}

static void icon_btn(int x, int y, int r, int glyph, int gsz, int id, int on) {
    gfx_circle((float)x, (float)y, (float)r, on ? COL_ACCENT : (THEME_DARK ? 0xFFFFFF : 0x000000),
               on ? 46 : (THEME_DARK ? 14 : 10));
    glyph_draw_c(glyph, x, y, gsz, on ? COL_ACCENT : COL_TEXT, 255);
    reg(x - r, y - r, 2 * r, 2 * r, id);
}

static void draw_meter(int x, int y, int w, int h) {
    gfx_rrect(x, y, w, h, 10, 0x000000, THEME_DARK ? 70 : 14);
    x += 10; w -= 20;
    int bw = 4, gap = 2, n = w / (bw + gap);
    if (n > PEAKS) n = PEAKS;

    uint32_t cur = peak_head;
    if (playing && chunk_frames) {
        uint32_t span = chunk_frames / (AUDIO_RATE / 1000u);
        if (!span) span = 1;
        uint64_t el = pit_ticks() - chunk_tick;
        if (el > span) el = span;
        cur = chunk_slice0 + (uint32_t)(el * SLICES / span);
        if (cur > peak_head) cur = peak_head;
    }

    int mid = y + h / 2;
    for (int i = 0; i < n; i++) {
        int32_t slot = (int32_t)cur - (n - i);
        int lvl = 0;
        if (slot >= 0 && (uint32_t)slot + PEAKS > peak_head) lvl = peaks[(uint32_t)slot % PEAKS];
        int bh = lvl * (h - 12) / 255;
        int bx = x + i * (bw + gap);
        if (bh < 2) { gfx_fill(bx, mid, bw, 1, THEME_DARK ? 0x3A3A44 : 0xC7C7CC); continue; }
        gfx_rrect(bx, mid - bh / 2, bw, bh, 2, lvl > 200 ? COL_WARN : COL_ACCENT, 255);
    }
}

static void draw_slider(int x, int y, int w, int pct, int id, uint32_t fill) {
    gfx_rrect(x, y - 2, w, 4, 2, THEME_DARK ? 0xFFFFFF : 0x000000, THEME_DARK ? 36 : 22);
    int fw = w * pct / 100;
    if (fw > 0) gfx_rrect(x, y - 2, fw, 4, 2, fill, 255);
    gfx_shadow(x + fw - 6, y - 6, 12, 12, 6, 4, 1, 0, 70);
    gfx_circle((float)(x + fw), (float)y, 6.5f, 0xFFFFFF, 255);
    gfx_ring((float)(x + fw), (float)y, 6.5f, 1.0f, 0x000000, 30);
    reg(x - 6, y - 10, w + 12, 20, id);
}

static void media_draw(window_t *w, int cx, int cy, int cw, int ch) {
    (void)w;
    nhot = 0; ox = cx; oy = cy;
    gfx_fill(cx, cy, cw, ch, COL_PANEL);
    int pad = 20, y = cy + 18;

    int art = 72;
    gfx_shadow(cx + pad, y, art, art, 14, 12, 4, 0, THEME_DARK ? 110 : 50);
    gfx_rrect_vgrad(cx + pad, y, art, art, 14, gfx_lerp(COL_ACCENT, 0xFFFFFF, 28, 100),
                    gfx_lerp(COL_ACCENT, 0x000000, 30, 100), 255);
    glyph_draw_c(GLYPH_MUSIC, cx + pad + art / 2, y + art / 2, 32, 0xFFFFFF, 240);

    int tx = cx + pad + art + 16, tw = cx + cw - pad - tx;
    text_fit_l(tx, y + 22, have ? name : "Nothing playing", tw, FONT_SEMIBOLD, 17, COL_TEXT);
    char sub[96]; sub[0] = 0;
    if (!have && problem[0]) {
        text_wrap(tx, y + 36, tw, problem, FONT_REGULAR, 12, 16, 2, COL_BAD);
    } else if (have) {
        strlcat(sub, snd_describe(&trk), sizeof sub);
        strlcat(sub, "  " TXT_BULLET "  ", sizeof sub);
        strlcat(sub, problem[0] ? problem : audio_name(), sizeof sub);
        text_wrap(tx, y + 36, tw, sub, FONT_REGULAR, 12, 16, 2, problem[0] ? COL_WARN : COL_TEXT_DIM);
    } else {
        text_wrap(tx, y + 36, tw, "Open a .wav or .mp3 from File Explorer, or pick one below",
                  FONT_REGULAR, 12, 16, 2, COL_TEXT_DIM);
    }
    y += art + 16;

    draw_meter(cx + pad, y, cw - 2 * pad, 52);
    y += 52 + 20;

    uint32_t pos = media_position_ms(), dur = media_duration_ms();
    int pct = dur ? (int)((uint64_t)pos * 100 / dur) : 0;
    draw_slider(cx + pad, y, cw - 2 * pad, pct, H_SEEK, COL_ACCENT);
    char tl[12], tr[12];
    mmss(pos, tl); mmss(dur, tr);
    text_l(cx + pad, y + 16, tl, FONT_REGULAR, 11, COL_TEXT_MUTE);
    text_r(cx + cw - pad, y + 16, tr, FONT_REGULAR, 11, COL_TEXT_MUTE);
    y += 30;

    int mid = cx + cw / 2, ty = y + 26;
    icon_btn(mid - 118, ty, 17, GLYPH_REPEAT, 18, H_REPEAT, repeat);
    icon_btn(mid - 62, ty, 19, GLYPH_PREV, 20, H_PREV, 0);
    gfx_shadow(mid - 26, ty - 26, 52, 52, 26, 10, 3, 0, 90);
    gfx_circle((float)mid, (float)ty, 26.0f, COL_ACCENT, 255);
    glyph_draw_c(playing ? GLYPH_PAUSE : GLYPH_PLAY, mid + (playing ? 0 : 2), ty, 24, 0xFFFFFF, 255);
    reg(mid - 26, ty - 26, 52, 52, H_PLAY);
    icon_btn(mid + 62, ty, 19, GLYPH_NEXT, 20, H_NEXT, 0);
    icon_btn(mid + 118, ty, 17, GLYPH_STOP, 18, H_STOP, 0);
    y += 52 + 16;

    int vol = audio_volume();
    int muted = mixer_muted(MIX_MASTER);
    glyph_draw_c(muted || !vol ? GLYPH_VOL_MUTE : vol > 66 ? GLYPH_VOL_2 : vol > 25 ? GLYPH_VOL_1 : GLYPH_VOL_0,
                 cx + pad + 10, y + 10, 18, muted ? COL_BAD : COL_TEXT_DIM, 255);
    reg(cx + pad - 4, y - 4, 30, 28, H_MUTE);
    draw_slider(cx + pad + 36, y + 10, cw - 2 * pad - 36 - 48, vol, H_VOL, COL_TEXT_DIM);
    char pc[8];
    utoa_small((uint32_t)vol, pc);
    strlcat(pc, "%", sizeof pc);
    text_r(cx + cw - pad, y + 10, pc, FONT_REGULAR, 12, COL_TEXT_DIM);
    y += 32;

    gfx_fill(cx + pad, y, cw - 2 * pad, 1, COL_SEP);
    y += 12;
    glyph_draw_c(GLYPH_FOLDER, cx + pad + 8, y + 9, 16, COL_TEXT_MUTE, 255);
    text_fit_l(cx + pad + 24, y + 9, pl_dir, cw - 2 * pad - 24, FONT_MEDIUM, 12, COL_TEXT_DIM);
    y += 24;

    list_y = y;
    list_rows = (cy + ch - 8 - y) / row_h;
    if (list_rows < 1) list_rows = 1;
    if (pl_cur >= 0) {
        if (pl_cur < pl_scroll) pl_scroll = pl_cur;
        if (pl_cur >= pl_scroll + list_rows) pl_scroll = pl_cur - list_rows + 1;
    }
    if (pl_scroll > pl_n - list_rows) pl_scroll = pl_n - list_rows;
    if (pl_scroll < 0) pl_scroll = 0;

    if (pl_n == 0)
        text_l(cx + pad, y + row_h / 2, "No sound files in this folder", FONT_REGULAR, 13, COL_TEXT_DIM);

    for (int i = pl_scroll; i < pl_n && i < pl_scroll + list_rows; i++) {
        int ry = list_y + (i - pl_scroll) * row_h;
        int sel = (i == pl_cur);
        if (sel) gfx_rrect(cx + pad - 8, ry, cw - 2 * pad + 16, row_h - 2, 8, COL_ACCENT, THEME_DARK ? 46 : 34);
        int ry_c = ry + (row_h - 2) / 2;
        if (sel && playing) glyph_draw_c(GLYPH_VOL_2, cx + pad + 6, ry_c, 15, COL_ACCENT, 255);
        else {
            char num[8]; utoa_small((uint32_t)(i + 1), num);
            text_c(cx + pad + 6, ry_c, num, FONT_REGULAR, 11, COL_TEXT_MUTE);
        }
        text_fit_l(cx + pad + 26, ry_c, pl[i], cw - 2 * pad - 26, sel ? FONT_MEDIUM : FONT_REGULAR, 13,
                   sel ? COL_ACCENT : COL_TEXT);
        reg(cx + pad - 8, ry, cw - 2 * pad + 16, row_h - 2, H_TRACK0 + i);
    }
}

static void set_from_slider(int id, int lx) {
    for (int i = 0; i < nhot; i++) {
        if (hots[i].id != id) continue;
        int inner_x = hots[i].x + 6, inner_w = hots[i].w - 12;
        if (inner_w < 1) inner_w = 1;
        int pct = (lx - inner_x) * 100 / inner_w;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        if (id == H_SEEK) media_seek_ms((uint32_t)((uint64_t)media_duration_ms() * pct / 100));
        else              audio_set_volume(pct);
        return;
    }
}

static void media_click(window_t *w, int lx, int ly) {
    (void)w;
    grab = 0;
    for (int i = 0; i < nhot; i++) {
        hot_t *h = &hots[i];
        if (lx < h->x || lx >= h->x + h->w || ly < h->y || ly >= h->y + h->h) continue;
        switch (h->id) {
        case H_PLAY:   media_toggle(); break;
        case H_STOP:   media_stop(); break;
        case H_PREV:   media_skip(-1); break;
        case H_NEXT:   media_skip(1); break;
        case H_REPEAT: repeat = !repeat; break;
        case H_MUTE:   mixer_toggle_mute(MIX_MASTER); audio_gain_changed(); break;
        case H_SEEK:   grab = H_SEEK; set_from_slider(H_SEEK, lx); break;
        case H_VOL:    grab = H_VOL;  set_from_slider(H_VOL, lx); break;
        default:       if (h->id >= H_TRACK0) media_select(h->id - H_TRACK0); break;
        }
        gui_redraw_window(win);
        return;
    }
}

static void media_drag(window_t *w, int lx, int ly) {
    (void)w; (void)ly;
    if (grab) { set_from_slider(grab, lx); gui_redraw_window(win); }
}

static void media_scroll(window_t *w, int delta) {
    (void)w;
    pl_scroll -= delta;
    if (pl_scroll > pl_n - list_rows) pl_scroll = pl_n - list_rows;
    if (pl_scroll < 0) pl_scroll = 0;
    gui_redraw_window(win);
}

static void media_key(window_t *w, char c) {
    (void)w;
    uint32_t pos = media_position_ms();
    switch (c) {
    case ' ': media_toggle(); break;
    case 'n': case 'N': media_skip(1); break;
    case 'p': case 'P': media_skip(-1); break;
    case 's': case 'S': media_stop(); break;
    case 'r': case 'R': repeat = !repeat; break;
    case 'm': case 'M': mixer_toggle_mute(MIX_MASTER); audio_gain_changed(); break;
    case KEY_RIGHT: media_seek_ms(pos + SEEK_STEP_MS); break;
    case KEY_LEFT:  media_seek_ms(pos > SEEK_STEP_MS ? pos - SEEK_STEP_MS : 0); break;
    case KEY_UP:    audio_set_volume(audio_volume() + 5); break;
    case KEY_DOWN:  audio_set_volume(audio_volume() - 5); break;
    default: return;
    }
    gui_redraw_window(win);
}

static void pick_start_folder(void) {
    char p[FS_PATH_MAX];
    strlcpy(p, users_home(), sizeof p);
    strlcat(p, "/Music", sizeof p);
    scan_dir(p);
    if (pl_n == 0) scan_dir("/usr/share/sounds");
}

static void media_tick(window_t *w) {
    (void)w;
    if (!picked && !have) { picked = 1; pick_start_folder(); gui_redraw_window(win); }
    if (playing) gui_redraw_window(win);
}

void media_app_init(void) {
    scan_dir(pl_dir);
    win = gui_add_window("Media", 480, 580, 0x5AC8FA, ICON_MEDIA);
    if (!win) return;
    win->draw   = media_draw;
    win->click  = media_click;
    win->drag   = media_drag;
    win->scroll = media_scroll;
    win->key    = media_key;
    win->tick   = media_tick;
    win->min_w  = 380; win->min_h = 460;
    win->lazy_tick = 1;
    win->x = 260; win->y = 70;
}
