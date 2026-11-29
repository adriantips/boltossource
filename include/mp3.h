#pragma once
#include <stdint.h>

typedef struct mp3 mp3_t;

mp3_t *mp3_open(const void *file, uint32_t len, const char **err);
void   mp3_close(mp3_t *m);

uint32_t mp3_read(mp3_t *m, int16_t *out, uint32_t frames);

uint32_t mp3_step(mp3_t *m, int16_t *out, uint32_t frames);

uint32_t mp3_duration_ms(const mp3_t *m);
uint32_t mp3_position_ms(const mp3_t *m);
void     mp3_seek_ms(mp3_t *m, uint32_t ms);
int      mp3_done(const mp3_t *m);

const char *mp3_describe(const mp3_t *m);
uint32_t    mp3_rate(const mp3_t *m);
uint32_t    mp3_channels(const mp3_t *m);
uint32_t    mp3_bitrate(const mp3_t *m);

int mp3_sniff(const void *file, uint32_t len);
