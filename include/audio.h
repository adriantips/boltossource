#pragma once
#include <stdint.h>

#define AUDIO_RATE 48000u

void        audio_init(void);
int         audio_present(void);
const char *audio_name(void);

void audio_tone(uint32_t freq, uint32_t ms);

void audio_play_pcm(const int16_t *interleaved, uint32_t frames);

void audio_play_async(const int16_t *interleaved, uint32_t frames);
int  audio_busy(void);
void audio_stop(void);
int  audio_pcm_ok(void);

void audio_set_preempt(void (*stop_streams)(void));

void audio_set_volume(int percent);
int  audio_volume(void);

void audio_play_async_ch(int mix_ch, const int16_t *interleaved, uint32_t frames);
void audio_play_pcm_ch(int mix_ch, const int16_t *interleaved, uint32_t frames);
void audio_tone_ch(int mix_ch, uint32_t freq, uint32_t ms);

void audio_gain_changed(void);

int      audio_ring_open(void);
int      audio_ring_active(void);
uint32_t audio_ring_write(const int16_t *pcm, uint32_t frames);
uint32_t audio_ring_space(void);
uint32_t audio_ring_queued(void);
uint64_t audio_ring_played(void);
void     audio_ring_close(void);

int         audio_capture_ok(void);
const char *audio_capture_name(void);
int         audio_capture_open(void);
uint32_t    audio_capture_read(int16_t *out, uint32_t frames);
void        audio_capture_close(void);
int         audio_capture_active(void);

void        audio_capture_pump(void);

typedef struct audio_dev {
    const char *name;
    uint32_t (*capacity)(void);
    void     (*submit)(const int16_t *pcm, uint32_t frames);
    int      (*busy)(void);
    void     (*stop)(void);
    void     (*volume)(int percent);

    int         (*cap_open)(void);
    uint32_t    (*cap_read)(int16_t *out, uint32_t frames);
    void        (*cap_close)(void);
    void        (*cap_gain)(int percent);
    const char *(*cap_name)(void);

    void       *(*ring_open)(uint32_t *bytes);
    uint32_t    (*ring_pos)(void);
    void        (*ring_close)(void);
} audio_dev_t;

const audio_dev_t *hda_probe(void);
const audio_dev_t *ac97_probe(void);
