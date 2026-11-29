#pragma once
#include <stdint.h>
#include "dom.h"
#include "layout.h"
#include "image.h"

struct browser_window;

static inline char *ob_strstr(const char *h, const char *n) {
    if (!n || !*n) return (char *)h;
    for (; *h; h++) {
        const char *a = h, *b = n;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return (char *)h;
    }
    return 0;
}

typedef struct nsurl {
    int   refcount;
    char  scheme[16];
    char  host[160];
    int   port;
    char  path[1024];
    char  query[1024];
    char  fragment[256];
    char  full[2048];
} nsurl;

enum nsurl_component { NSURL_SCHEME, NSURL_HOST, NSURL_PATH, NSURL_QUERY,
                       NSURL_FRAGMENT, NSURL_COMPLETE };

nsurl      *nsurl_create(const char *s);
nsurl      *nsurl_join(nsurl *base, const char *rel);
nsurl      *nsurl_ref(nsurl *u);
void        nsurl_unref(nsurl *u);
const char *nsurl_access(nsurl *u);
int         nsurl_get_component(nsurl *u, enum nsurl_component c,
                                char *out, uint32_t cap);
int         nsurl_compare(nsurl *a, nsurl *b);

enum content_type { CONTENT_NONE = 0, CONTENT_HTML, CONTENT_TEXTPLAIN,
                    CONTENT_IMAGE, CONTENT_ERROR };

typedef struct content {
    enum content_type type;
    char    title[160];
    int     status;
    int     width, height;
    nsurl  *url;
    char   *source; uint32_t source_len;
    dom_document *dom;
    layout_tree  *box;
    char   *css; uint32_t css_len;
    int     laid_w;
    void   *nspage;
    image_t *img;
    char    errmsg[200];
} content;

content    *content_create(nsurl *url, const char *data, uint32_t len, int status);
content    *content_create_error(nsurl *url, const char *msg);
void        content_destroy(content *c);
void        content_reformat(content *c, int width);
void        content_redraw(content *c, struct browser_window *bw,
                           int ox, int oy, int cl, int cr, int clipT, int clipB);
const char *content_get_title(content *c);
int         content_get_height(content *c);
const char *content_href_at(content *c, int cx, int cy);

int  llcache_fetch(nsurl *url, char **out, int *status, nsurl **final);

typedef struct browser_window browser_window;

browser_window *browser_window_create(void);
void   browser_window_destroy(browser_window *bw);
int    browser_window_navigate(browser_window *bw, nsurl *url, int add_to_hist);
void   browser_window_go(browser_window *bw, const char *addr);
void   browser_window_reformat(browser_window *bw, int width);
void   browser_window_redraw(browser_window *bw, int ox, int oy,
                             int cl, int cr, int clipT, int clipB);
void   browser_window_mouse_click(browser_window *bw, int cx, int cy);
void   browser_window_key(browser_window *bw, char c);
void   browser_window_scroll(browser_window *bw, int delta, int viewport_h);
int    browser_window_back_available(browser_window *bw);
int    browser_window_forward_available(browser_window *bw);
void   browser_window_history_back(browser_window *bw);
void   browser_window_history_forward(browser_window *bw);
void   browser_window_reload(browser_window *bw);
void   browser_window_stop(browser_window *bw);
void   browser_window_home(browser_window *bw);
nsurl *browser_window_get_url(browser_window *bw);
const char *browser_window_get_title(browser_window *bw);
const char *browser_window_get_status(browser_window *bw);
int    browser_window_get_scroll(browser_window *bw);
int    browser_window_content_height(browser_window *bw);
int    browser_window_is_loading(browser_window *bw);
content *browser_window_get_content(browser_window *bw);
int    browser_window_link_at(browser_window *bw, int cx, int cy,
                              char *out, uint32_t cap);

void hotlist_init(void);
int  hotlist_add(const char *url, const char *title);
int  hotlist_remove(const char *url);
int  hotlist_has(const char *url);
int  hotlist_count(void);
int  hotlist_get(int i, char *url, uint32_t ucap, char *title, uint32_t tcap);

enum fbtk_type { FBTK_FILL = 0, FBTK_LABEL, FBTK_BUTTON, FBTK_TEXT, FBTK_THROBBER };

typedef struct fbtk_widget {
    int   type;
    int   x, y, w, h;
    char  text[256];
    int   caret;
    int   enabled;
    int   pressed;
    int   id;
    uint32_t accent;
} fbtk_widget;

fbtk_widget *fbtk_create(int type, int id, int x, int y, int w, int h,
                         const char *text);
void         fbtk_set_text(fbtk_widget *wd, const char *s);
void         fbtk_set_enabled(fbtk_widget *wd, int en);
void         fbtk_redraw(fbtk_widget *wd, int ox, int oy, int throb_frame);
int          fbtk_hit(fbtk_widget *wd, int ox, int oy, int px, int py);

void ob_gui_init(void);
void ob_gui_draw(int cx, int cy, int cw, int ch);
void ob_gui_click(int lx, int ly);
void ob_gui_key(char c);
void ob_gui_scroll(int delta);
void ob_gui_tick(void);

void ob_log(const char *fmt, ...);
