#pragma once
#include <stdint.h>

enum {
    FONT_REGULAR = 0,
    FONT_MEDIUM,
    FONT_SEMIBOLD,
    FONT_BOLD,
    FONT_DISPLAY,
    FONT_MONO,
    FONT_MONO_BOLD,
    FONT_FACES
};

#define TXT_ELLIPSIS "\x85"
#define TXT_BULLET   "\x95"
#define TXT_ENDASH   "\x96"
#define TXT_EMDASH   "\x97"
#define TXT_RARROW   "\x81"
#define TXT_LARROW   "\x8D"
#define TXT_CHECK    "\x9D"

int  font_init(void);
int  font_ready(void);

int  font_draw(int face, int px, int x, int y, const char *s, int len, uint32_t color, int alpha);
int  font_width(int face, int px, const char *s, int len);
int  font_draw_italic(int face, int px, int x, int y, const char *s, int len, uint32_t color, int alpha);

int  font_draw_fit(int face, int px, int x, int y, const char *s, int max_w, uint32_t color, int alpha);
int  font_fit(int face, int px, const char *s, int len, int max_w);

int  font_ascent(int face, int px);
int  font_descent(int face, int px);
int  font_capheight(int face, int px);
int  font_has(int face, unsigned char c);

int  text_l(int x, int cy, const char *s, int face, int px, uint32_t color);
int  text_c(int cx, int cy, const char *s, int face, int px, uint32_t color);
int  text_r(int rx, int cy, const char *s, int face, int px, uint32_t color);
int  text_fit_l(int x, int cy, const char *s, int max_w, int face, int px, uint32_t color);
int  text_wrap(int x, int top, int w, const char *s, int face, int px, int line_h,
               int max_lines, uint32_t color);
