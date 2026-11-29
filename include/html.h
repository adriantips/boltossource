#pragma once
#include <stdint.h>

enum {
    HSTYLE_NORMAL = 0,
    HSTYLE_H1, HSTYLE_H2, HSTYLE_H3,
    HSTYLE_BOLD,
    HSTYLE_LINK,
    HSTYLE_PRE,
    HSTYLE_ITALIC,
    HSTYLE_CODE,
};

enum { HRUN_TEXT = 0, HRUN_IMG, HRUN_INPUT };
enum { HALIGN_LEFT = 0, HALIGN_CENTER, HALIGN_RIGHT };

#define HCOL_NONE 0u

typedef struct {
    char    *text;
    uint8_t  style;
    int      link;
    uint8_t  brk;
    uint8_t  kind;
    uint8_t  align;
    uint8_t  indent;
    uint32_t color;
    uint32_t bg;
    uint8_t  fscale;
    int      img;
    int      iw, ih;
    void    *pix;
    char    *name;
    char    *elid;
} html_run;

typedef struct {
    html_run *runs;   int nruns;
    char    **hrefs;  int nhrefs;
    char    **imgs;   int nimgs;
    char     *title;
    uint32_t  page_bg;
    uint32_t  page_fg;
    char    **scripts; int nscripts, scripts_cap;
    char    **csslinks; int ncsslinks, csslinks_cap;
    char     *arena;  uint32_t arena_len, arena_cap;
    int       runs_cap, hrefs_cap, imgs_cap;
    char     *cur_id;
} html_doc;

html_doc *html_parse(const char *src, uint32_t len);
html_doc *html_parse_ext(const char *src, uint32_t len, const char *css, uint32_t csslen);
html_doc *html_parse_text(const char *src, uint32_t len);
void      html_free(html_doc *d);
