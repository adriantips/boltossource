#pragma once
#include <stdint.h>
typedef struct ns_page ns_page;

ns_page *ns_html_build(const char *html, uint32_t len, const char *base_url,
                       int width, char *title_out, int title_cap);

int  ns_page_height(ns_page *p);
void ns_page_paint(ns_page *p, int ox, int oy, int cl, int cr,
                   int clipT, int clipB);
const char *ns_page_href_at(ns_page *p, int cx, int cy);
void ns_page_free(ns_page *p);
