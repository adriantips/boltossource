#pragma once
#include <stdint.h>
#include "wav.h"
#include "mp3.h"

enum { SND_NONE = 0, SND_WAV, SND_MP3 };

typedef struct {
    int       kind;
    wav_t     wav;
    mp3_t    *mp3;
    uint8_t  *bytes;
    uint32_t  len;
} snd_t;

int  snd_open(const char *path, snd_t *s, const char **err);
void snd_close(snd_t *s);

uint32_t snd_read(snd_t *s, int16_t *out, uint32_t frames);
uint32_t snd_step(snd_t *s, int16_t *out, uint32_t frames);

uint32_t snd_duration_ms(const snd_t *s);
uint32_t snd_position_ms(const snd_t *s);
void     snd_seek_ms(snd_t *s, uint32_t ms);
int      snd_done(const snd_t *s);

const char *snd_describe(const snd_t *s);

int snd_is_audio_name(const char *name);
