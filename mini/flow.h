#pragma once
#include <stdint.h>
#include "layout.h"

enum { FL_TEXT, FL_RECT, FL_IMAGE, FL_CONTROL, FL_BULLET };
enum { FLF_ITALIC = 1, FLF_LINK = 2 };

typedef struct {
    uint8_t     kind, face, flags, px;
    uint32_t    color;
    int         x, y, w, h;
    int         a;
    const char *s; int len;
    const char *href;
    dom_node   *node;
    int         img;
    char        num[8];
} fl_item;

typedef struct {
    fl_item *it; int n, cap;
    int      doc_h;
    uint32_t paper;
} flow_t;

typedef void (*flow_img_fn)(dom_node *n, int maxw, int *w, int *h, int *slot, void *ud);

int  flow_layout(flow_t *f, layout_box *root, int width, flow_img_fn img, void *ud);
void flow_free(flow_t *f);
int  flow_px(int fscale);
