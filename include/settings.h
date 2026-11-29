#pragma once
#include <stdint.h>
#include "gui.h"

enum { WALL_GRADIENT = 0, WALL_SOLID, WALL_GLOW, WALL_GRID, WALL_COUNT };

typedef struct {
    int      theme;
    uint32_t accent;
    int      wall_style;
    uint32_t wall_color;
    int      res_index;
    int      aspect_index;
    int      audio_device;
    int      font;
    int      scale_index;
    int      motion;
} settings_t;

enum { MOTION_AUTO = 0, MOTION_FULL, MOTION_REDUCED, MOTION_COUNT };

extern settings_t g_settings;

void settings_init(void);
void settings_apply(void);

int         settings_theme_count(void);
const char *settings_theme_name(int i);
uint32_t    settings_theme_accent(int i);
uint32_t    settings_theme_swatch(int i);
const theme_t *settings_theme_preset(int i);

int         settings_accent_count(void);
uint32_t    settings_accent_color(int i);

int         settings_wallcolor_count(void);
uint32_t    settings_wallcolor(int i);

const char *settings_wallstyle_name(int i);

int         settings_res_count(void);
const char *settings_res_name(int i);
void        settings_res_dims(int i, int *w, int *h);

int         settings_aspect_count(void);
const char *settings_aspect_name(int i);
void        settings_aspect_ratio(int i, int *num, int *den);

int         settings_scale_count(void);
const char *settings_scale_name(int i);
int         settings_scale_percent(int i, int panel_w, int panel_h);

int         settings_audio_count(void);
const char *settings_audio_name(int i);

int         settings_font_count(void);
const char *settings_font_name(int i);

const char *settings_motion_name(int i);
