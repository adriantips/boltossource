#pragma once
#include <stdint.h>

enum {
    MIX_MASTER = 0,
    MIX_MEDIA,
    MIX_SYSTEM,
    MIX_APP,
    MIX_CAPTURE,
    MIX_COUNT
};

void mixer_init(void);
int  mixer_load(void);
int  mixer_save(void);
void mixer_reset(void);

int         mixer_count(void);
const char *mixer_name(int ch);
const char *mixer_label(int ch);
const char *mixer_describe(int ch);
int         mixer_channel_by_name(const char *name);
int         mixer_is_input(int ch);

int  mixer_volume(int ch);
void mixer_set_volume(int ch, int pct);
int  mixer_muted(int ch);
void mixer_set_mute(int ch, int on);
void mixer_toggle_mute(int ch);

int  mixer_effective(int ch);

int  mixer_active(void);
void mixer_set_active(int ch);

void mixer_note_peak(int ch, const int16_t *pcm, uint32_t frames);
int  mixer_peak(int ch);
