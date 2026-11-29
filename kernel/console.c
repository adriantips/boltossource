#include <stdint.h>
#include "console.h"
#include "klog.h"
#include "kprintf.h"
#include "serial.h"
#include "framebuffer.h"
#include "pit.h"
#include "io.h"
#include "boot.h"
#include "boltmark.h"

extern const unsigned char font8x8_basic[128][8];
extern const unsigned char font8x8_latin1[128][8];

#define SCALE   2
#define CELL    (8 * SCALE)
#define MARGIN  16
#define MAXCOLS 200
#define MAXROWS 80

static uint32_t W, H, bottom;
static uint32_t cols, rows;
static uint32_t ccol, crow;
static uint32_t fg = 0xF0F0F5;
static int on_fb = 0;

static void (*sink)(char) = 0;
void console_set_sink(void (*fn)(char)) { sink = fn; }
void (*console_get_sink(void))(char) { return sink; }
void console_detach(void) { on_fb = 0; }

static char grid[MAXROWS][MAXCOLS];

static int      cur_on = 0;
static uint64_t cur_last = 0;

static uint32_t lerp_color(uint32_t a, uint32_t b, int n, int d) {
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    int r = ar + (br - ar) * n / d, g = ag + (bg - ag) * n / d, c = ab + (bb - ab) * n / d;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)c;
}

static int quiet;

static void fb_mark(int x, int y, int size, uint32_t col, int a, uint32_t bg) {
    static uint8_t row[2048];
    if (size <= 0 || size > (int)sizeof row) return;
    bm_pose_t p = BM_STILL;
    p.stroke = bm_stroke_for(size);
    for (int j = 0; j < size; j++) {
        boltmark_raster(&p, (float)size, 0, j, size, 1, row, 0, 0, size);
        for (int i = 0; i < size; i++)
            if (row[i] && x + i >= 0 && y + j >= 0)
                fb_pixel((uint32_t)(x + i), (uint32_t)(y + j), lerp_color(bg, col, row[i] * a, 255 * 255));
    }
}

void console_boot_mark(int W, int H, int *x, int *y, int *size) {
    *size = H * 22 / 100;
    boltmark_center(W / 2, H * 46 / 100, *size, x, y);
}

static uint32_t bg_at(uint32_t py) {
    return lerp_color(0x0F0C29, 0x24243E, (int)(py + CELL / 2), (int)H);
}

static void draw_cell(uint32_t col, uint32_t row) {
    if (quiet) return;
    uint32_t px = MARGIN + col * CELL, py = MARGIN + row * CELL;
    fb_rect(px, py, CELL, CELL, bg_at(py));
    unsigned char ch = (unsigned char)grid[row][col];
    if (ch >= 32 && ch < 128) {
        const unsigned char *g = (unsigned char)ch >= 0x80
                               ? font8x8_latin1[(unsigned char)ch - 0x80]
                               : font8x8_basic[(unsigned char)ch];
        for (int ry = 0; ry < 8; ry++) {
            unsigned char bits = g[ry];
            for (int rx = 0; rx < 8; rx++)
                if (bits & (1u << rx))
                    fb_rect(px + rx * SCALE, py + ry * SCALE, SCALE, SCALE, fg);
        }
    }
}

static void cursor_erase(void) {
    if (cur_on) { cur_on = 0; if (on_fb) draw_cell(ccol, crow); }
}
static void cursor_draw(void) {
    if (!on_fb || quiet) return;
    uint32_t px = MARGIN + ccol * CELL, py = MARGIN + crow * CELL;
    fb_rect(px, py + CELL - 3, CELL - 2, 2, fg);
    cur_on = 1;
}

void console_cursor_tick(void) {
    if (!on_fb) return;
    uint64_t t = pit_ticks();
    if (t - cur_last >= 500) {
        cur_last = t;
        if (cur_on) cursor_erase(); else cursor_draw();
    }
}

static void repaint(void) {
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++)
            draw_cell(c, r);
}

static void scroll(void) {
    for (uint32_t r = 1; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++)
            grid[r - 1][c] = grid[r][c];
    for (uint32_t c = 0; c < cols; c++) grid[rows - 1][c] = 0;
    if (on_fb) repaint();
    crow = rows - 1;
}

static void newline(void) {
    ccol = 0;
    if (++crow >= rows) scroll();
}

void console_clear(void) {
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++)
            grid[r][c] = 0;
    ccol = crow = 0;
    if (on_fb) repaint();
    cur_on = 0;
    cur_last = pit_ticks();
}

static void vbe_ping(void) {
    outw(0x01CE, 4);
    outw(0x01CF, 0);
    outw(0x01CE, 4);
    outw(0x01CF, 0xC1);
}

static void paint_text_backdrop(void) {
    for (uint32_t y = 0; y < H; y++) {
        uint32_t c = lerp_color(0x0F0C29, 0x24243E, (int)y, (int)H);
        fb_rect(0, y, W, 1, c);
    }
    fb_rect(0, H - 52, W, 52, 0x0D0D0F);
    fb_rect(0, H - 52, W, 1,  0x2E2E38);
    fb_mark(22, (int)H - 44, 36, 0xFFFFFF, 230, 0x0D0D0F);
}

void console_init(void) {
    if (!fb_present()) { on_fb = 0; return; }
    on_fb = 1;
    W = fb_width();
    H = fb_height();
    quiet = !boot_is_safe();

    if (quiet) {
        int mx, my, ms;
        fb_fill(BOOT_BG);
        console_boot_mark((int)W, (int)H, &mx, &my, &ms);
        fb_mark(mx, my, ms, 0xFFFFFF, BOOT_GHOST, BOOT_BG);
    } else {
        paint_text_backdrop();
    }
    vbe_ping();

    bottom = H - 60;
    cols = (W - 2 * MARGIN) / CELL; if (cols > MAXCOLS) cols = MAXCOLS;
    rows = (bottom - MARGIN) / CELL; if (rows > MAXROWS) rows = MAXROWS;
    ccol = crow = 0;
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++)
            grid[r][c] = 0;
    cur_on = 0;
    cur_last = 0;
}

void console_reveal(void) {
    if (!on_fb || !quiet) return;
    quiet = 0;
    paint_text_backdrop();
    repaint();
    vbe_ping();
}

static int      esc_state;
static char     esc_buf[16];
static uint32_t esc_len;

static void csi_apply(char final) {
    uint32_t a = 0;
    for (uint32_t i = 0; i < esc_len; i++) {
        if (esc_buf[i] == ';') break;
        if (esc_buf[i] >= '0' && esc_buf[i] <= '9') a = a * 10 + (uint32_t)(esc_buf[i] - '0');
    }
    switch (final) {
    case 'D': {
        uint32_t at = crow * cols + ccol;
        uint32_t n = a ? a : 1;
        cursor_erase();
        at = at > n ? at - n : 0;
        crow = at / cols; ccol = at % cols;
        break;
    }
    case 'J':
        if (a == 2) console_clear();
        break;
    case 'H':
        ccol = crow = 0;
        break;
    case 'K':
        for (uint32_t c = ccol; c < cols; c++) { grid[crow][c] = 0; draw_cell(c, crow); }
        break;
    default:
        break;
    }
}

static void putc_fb(char c) {
    if (esc_state == 1) { esc_state = (c == '[') ? 2 : 0; esc_len = 0; return; }
    if (esc_state == 2) {
        if ((unsigned char)c >= 0x40 && (unsigned char)c <= 0x7E) { csi_apply(c); esc_state = 0; }
        else if (esc_len < sizeof esc_buf) esc_buf[esc_len++] = c;
        return;
    }
    if (c == 0x1B) { esc_state = 1; return; }
    cursor_erase();
    if (c == '\r') { ccol = 0; return; }
    if (c == '\n') { newline(); return; }
    if (c == '\b') {
        if (ccol > 0)      ccol--;
        else if (crow > 0) { crow--; ccol = cols - 1; }
        grid[crow][ccol] = 0;
        draw_cell(ccol, crow);
        return;
    }
    if (c == '\t') {
        uint32_t n = 4 - (ccol & 3);
        while (n--) {
            grid[crow][ccol] = ' ';
            draw_cell(ccol, crow);
            if (++ccol >= cols) newline();
        }
        return;
    }
    if ((unsigned char)c < 32) return;
    grid[crow][ccol] = c;
    draw_cell(ccol, crow);
    if (++ccol >= cols) newline();
}

void kputc(char c) {
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
    klog_putc(c);
    if (sink)       sink(c);
    else if (on_fb) putc_fb(c);
}
