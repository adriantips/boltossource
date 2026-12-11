#pragma once
#include <stdint.h>

// Sound out: the H618's line out and HDMI, fed from one ring by two DMA channels, the
// 4 Pro's headphone jack off the same ring, and a USB speaker reading it too.
enum { SND_LINEOUT = 1, SND_HDMI = 2, SND_USB = 4 };

typedef int (*sound_fill_fn)(int16_t *lr, int frames, void *ctx);

void     sound_init(void);
void     sound_pump(void);
int      sound_start(int rate, sound_fill_fn fill, void *ctx);
void     sound_stop(void *ctx);
void     sound_flush(void);
int      sound_rate(void);
uint64_t sound_played(void);
uint64_t sound_written(void);
int      sound_buffered_ms(void);
int      sound_underruns(void);
int      sound_level(void);
uint32_t sound_gen(void);
int      sound_active(void *ctx);

int  sound_volume(void);
void sound_set_volume(int pct);
int  sound_muted(void);
void sound_set_mute(int on);
int  sound_outputs(void);
int  sound_hdmi_wanted(void);
void sound_set_hdmi(int on);
int  sound_lineout_wanted(void);
void sound_set_lineout(int on);
void sound_beep(int hz, int ms);
void sound_describe(char *out, int cap);
int  sound_debug(const char *q, char *out, int cap);
int  sound_take_wav(uint8_t **buf, uint32_t *len);

int  sound_usb_wanted(void);
void sound_set_usb(int on);

// The ring as the USB speaker reads it. epoch moves whenever queued sound changes under it;
// filled is how far real sound (not silence) has been written.
typedef struct {
    const int16_t *ring;
    int frames, rate;
    uint64_t rd, filled;
    uint32_t epoch;
} sound_tap_t;
void sound_tap(sound_tap_t *t);

// The Orange Pi 4 Pro's audio jack (jack.c): an ES8389 behind the A733's I2S4.
int      jack_init(void);
int      jack_start(int rate, const int16_t *ring, uint32_t bytes, int periods);
void     jack_stop(void);
uint32_t jack_dma_src(void);
void     jack_swap(int on);
int      jack_debug(char *out, int cap);
int      jack_poke(const char *q, char *out, int cap);

int  hdmi_audio(int rate);
int  hdmi_sink_hdmi(void);
void hdmi_set_sink_hdmi(int on);

// USB speakers (usbaudio.c): USB Audio Class 1 over OHCI isochronous OUT.
int  uac_probe(int slot, const char *name, const uint8_t *cfg, int len);
void uac_gone(int slot);
void uac_pump(void);
int  uac_slot(void);
const char *uac_name(void);
int  uac_playing(void);
int  uac_debug(char *out, int cap);
