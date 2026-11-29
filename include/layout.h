#pragma once
#include <stdint.h>
#include "dom.h"

enum { DISP_INLINE = 0, DISP_BLOCK, DISP_INLINE_BLOCK, DISP_LIST_ITEM, DISP_FLEX, DISP_GRID, DISP_NONE };
#define GRID_MAX_COLS 12
enum { TA_LEFT = 0, TA_CENTER, TA_RIGHT };
enum { S_TOP = 0, S_RIGHT, S_BOTTOM, S_LEFT };
enum { FLEX_ROW = 0, FLEX_COLUMN };
enum { JUST_START = 0, JUST_CENTER, JUST_END, JUST_BETWEEN, JUST_AROUND };
enum { ALIGN_STRETCH = 0, ALIGN_START, ALIGN_CENTER, ALIGN_END };

typedef struct {
    uint32_t color;
    uint32_t bg;
    uint8_t  display;
    uint8_t  talign;
    uint8_t  fscale;
    uint8_t  bold, italic;
    int16_t  margin[4], padding[4], border[4];
    int32_t  width, height;
    uint8_t  flex_dir;
    uint8_t  justify;
    uint8_t  align;
    int16_t  gap;
    int16_t  flex_grow;
    int16_t  gcols[GRID_MAX_COLS];
    uint8_t  ngcols;
} computed_style;

typedef struct layout_box {
    dom_node       *node;
    computed_style  st;
    int             x, y, w, h;
    int             cx, cy, cw, ch;
    int             is_text;
    const char     *text;
    void           *pix;
    int             link;
    struct layout_box *first_child, *last_child, *next, *parent;
} layout_box;

typedef struct {
    layout_box *root;
    void       *arena;
    int         doc_w, doc_h;
} layout_tree;

layout_tree *layout_build(dom_document *doc, const char *css, uint32_t csslen, int viewport_w);
void         layout_free(layout_tree *t);
void layout_set_media_width(int w);
layout_tree *layout_styles(dom_document *doc, const char *css, uint32_t csslen);

uint32_t css_color(const char *v);

void layout_set_text_measurer(int (*fn)(const char *, int, int));
int  layout_line_height(int scale);
