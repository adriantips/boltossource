#pragma once
#include <stdint.h>
#include "gfx.h"

typedef struct {
    char id[12];
    char title[160];
    char channel[80];
    char meta[80];
    char badge[16];
} yt_item;

#define YT_MAX_RESULTS 40
int  yt_search(const char *query);
int  yt_search_poll(void);
const yt_item *yt_results(int *n);
const char *yt_search_error(void);

enum { YT_IDLE = 0, YT_LOADING, YT_PLAYING, YT_PAUSED, YT_ERROR = -1 };

int  yt_open(const char *id);
void yt_close(void);
int  yt_tick(uint64_t now);
int  yt_state(void);
int  yt_buffering(void);
const char *yt_message(void);
const surface_t *yt_picture(void);
void yt_toggle(void);
void yt_seek(int secs);
int  yt_pos_ms(void);
int  yt_len_ms(void);
int  yt_loaded_ms(void);
const char *yt_title(void);
const char *yt_author(void);
int  yt_has_sound(void);
