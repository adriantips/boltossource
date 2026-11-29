#include <stdint.h>
#include "gui.h"
#include "pit.h"
#include "keyboard.h"

extern uint32_t *DG_ScreenBuffer;
extern void  dg_boltos_create(void);
extern void  dg_boltos_tick(void);
extern int   dg_boltos_status(void);
extern void  dg_boltos_key(int pressed, int scancode, int ext);

#define DOOM_W 640
#define DOOM_H 400
#define FRAME_MS 28

static window_t *g_win;
static int       g_loading;
static int       g_created;
static uint64_t  g_last_frame;

static int doom_active(void) {
    return g_win && g_win->open && !g_win->minimized && gui_window_focused(g_win);
}

void doom_pump(void) {
    if (!g_win) return;

    int ev;
    while ((ev = kbd_raw_get()) >= 0) {
        if (!doom_active()) continue;
        dg_boltos_key(!(ev & 0x100), ev & 0x7F, (ev & 0x200) != 0);
    }

    if (!doom_active()) return;

    if (!g_created) {
        if (!g_loading) { g_loading = 1; gui_request_redraw(); return; }
        g_created = 1;
        dg_boltos_create();
        g_last_frame = pit_ticks();
        gui_request_redraw();
        return;
    }
    if (dg_boltos_status() != 1) return;

    uint64_t now = pit_ticks();
    if (now - g_last_frame < FRAME_MS) return;
    g_last_frame = now;
    dg_boltos_tick();
    gui_request_redraw();
}

static void doom_draw(window_t *w, int cx, int cy, int cw, int ch) {
    (void)w;
    int st = g_created ? dg_boltos_status() : 0;

    if (st == 1 && DG_ScreenBuffer) {
        g_blit(cx, cy, cw, ch, DG_ScreenBuffer, DOOM_W, DOOM_H);
        return;
    }

    g_fill(cx, cy, cw, ch, 0x000000);
    const char *msg = (st == 2)   ? "DOOM failed to start (see serial log)"
                    : g_loading    ? "Loading DOOM  -  first run builds the level..."
                    :                "Opening DOOM...";
    g_text(cx + (cw - g_text_width(msg, 2)) / 2, cy + ch / 2 - 8, msg,
           st == 2 ? COL_BAD : COL_ACCENT, 2);
}

void doom_app_init(void) {
    window_t *win = gui_add_window("DOOM", DOOM_W, DOOM_H + 32, 0xB31312, ICON_DOOM);
    if (!win) return;
    win->draw  = doom_draw;
    win->min_w = 320;
    win->min_h = 240;
    win->x = 150; win->y = 40;
    g_win = win;

    kbd_raw_enable(1);
}
