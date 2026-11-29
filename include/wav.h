#pragma once
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    uint32_t bytes;
    uint32_t rate;
    uint16_t channels;
    uint16_t bits;
    uint32_t frames;
    uint64_t step;
    uint64_t posf;
} wav_t;

int wav_open(const void *file, uint32_t len, wav_t *w, const char **err);

uint32_t wav_read(wav_t *w, int16_t *out, uint32_t frames);

uint32_t wav_duration_ms(const wav_t *w);
uint32_t wav_position_ms(const wav_t *w);
void     wav_seek_ms(wav_t *w, uint32_t ms);
int      wav_done(const wav_t *w);

int wav_load(const char *path, wav_t *w, uint8_t **buf, const char **err);

#define WAV_HDR_BYTES 44
void wav_header(uint8_t *out44, uint32_t rate, uint16_t channels, uint32_t frames);
void wav_fix_length(uint8_t *hdr44, uint16_t channels, uint32_t frames);

int wav_save(const char *path, const int16_t *pcm, uint32_t frames,
             uint32_t rate, uint16_t channels, const char **err);
