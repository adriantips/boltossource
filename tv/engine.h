#pragma once
#include <stdint.h>
#include "gfx.h"

enum { ENG_OFF = 0, ENG_CONNECTING, ENG_LIVE, ENG_ERROR = -1 };

void engine_get_address(char *out, int cap);
void engine_set_address(const char *addr);
int  engine_configured(void);

int  engine_start(const char *url, int w, int h);
void engine_stop(void);
int  engine_state(void);
const char *engine_message(void);
int  engine_tick(void);
const surface_t *engine_picture(void);
void engine_page(char *url, int ucap, char *title, int tcap, int *loading, int *back, int *fwd);
void engine_go(const char *url);
void engine_back(void);
void engine_reload(void);
void engine_mouse(int x, int y, int buttons);
void engine_wheel(int dy);
void engine_keysym(uint32_t sym, int mods);
const uint32_t *engine_cursor(int *w, int *h, int *hx, int *hy);
void engine_stats(char *out, int cap);
