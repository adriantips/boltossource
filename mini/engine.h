#pragma once
#include <stdint.h>
#include "gfx.h"

enum { ENG_OFF = 0, ENG_CONNECTING, ENG_LIVE, ENG_ERROR = -1 };

int  engine_enabled(void);
void engine_configure(const char *addr, const char *key, int on);
void engine_get_config(char *addr, int acap, char *key, int kcap, int *on);

int  engine_start(int w, int h);
void engine_stop(void);
int  engine_state(void);
const char *engine_message(void);

int  engine_tick(int *x, int *y, int *w, int *h);
const surface_t *engine_picture(void);

void engine_page(char *url, int ucap, char *title, int tcap, int *loading, int *back, int *fwd);
void engine_go(const char *url);
void engine_back(void);
void engine_forward(void);
void engine_reload(void);
void engine_halt(void);

void engine_pointer(int x, int y, int buttons, int wheel);
void engine_key(int key, int ch, int mods);
const uint32_t *engine_cursor(int *w, int *h, int *hx, int *hy, uint32_t *gen);

int  engine_dev(const char *query, char *out, int cap);
