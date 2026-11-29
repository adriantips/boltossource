#include <stdint.h>
#include <stddef.h>
#include "audio.h"
#include "mixer.h"
#include "kheap.h"
#include "pcspk.h"
#include "pit.h"
#include "kprintf.h"

static const audio_dev_t *dev;
static void (*preempt)(void);

void audio_set_preempt(void (*stop_streams)(void)) { preempt = stop_streams; }

int         audio_present(void) { return 1; }
const char *audio_name(void)    { return dev ? dev->name : "PC speaker"; }
int         audio_pcm_ok(void)  { return dev != 0; }
int         audio_volume(void)  { return dev ? mixer_volume(MIX_MASTER) : 100; }

static void apply_gain(int mix_ch) {
    if (!dev) return;
    mixer_set_active(mix_ch);
    dev->volume(mixer_effective(mix_ch));
}

void audio_gain_changed(void) { apply_gain(mixer_active()); }

void audio_set_volume(int percent) {
    mixer_set_volume(MIX_MASTER, percent);
    audio_gain_changed();
}

static int ring_on;

void audio_play_async_ch(int mix_ch, const int16_t *interleaved, uint32_t frames) {
    if (!dev || !interleaved || !frames || ring_on) return;
    uint32_t cap = dev->capacity();
    if (frames > cap) frames = cap;
    apply_gain(mix_ch);
    mixer_note_peak(mix_ch, interleaved, frames);
    dev->submit(interleaved, frames);
}

void audio_play_async(const int16_t *interleaved, uint32_t frames) {
    audio_play_async_ch(MIX_APP, interleaved, frames);
}

int  audio_busy(void) { return dev && !ring_on ? dev->busy() : 0; }
void audio_stop(void) { if (dev && !ring_on) dev->stop(); }

void audio_play_pcm_ch(int mix_ch, const int16_t *interleaved, uint32_t frames) {
    if (!dev || !interleaved || !frames || ring_on) return;
    if (preempt) preempt();
    uint32_t cap = dev->capacity();
    if (frames > cap) frames = cap;
    audio_play_async_ch(mix_ch, interleaved, frames);

    uint64_t deadline = pit_ticks() + frames / (AUDIO_RATE / 1000u) + 500u;
    while (dev->busy() && pit_ticks() < deadline) __asm__ volatile("pause");
    dev->stop();
}

void audio_play_pcm(const int16_t *interleaved, uint32_t frames) {
    audio_play_pcm_ch(MIX_SYSTEM, interleaved, frames);
}

void audio_tone_ch(int mix_ch, uint32_t freq, uint32_t ms) {
    if (!dev || freq == 0) {
        pcspk_tone(freq);
        uint64_t end = pit_ticks() + ms;
        while (pit_ticks() < end) __asm__ volatile("hlt");
        pcspk_off();
        return;
    }
    uint32_t frames = (AUDIO_RATE * ms) / 1000u;
    uint32_t cap = dev->capacity();
    if (frames > cap) frames = cap;
    if (!frames) return;

    int16_t *buf = (int16_t *)kmalloc((uint64_t)frames * 4);
    if (!buf) return;

    uint32_t half = AUDIO_RATE / (freq * 2);
    if (half == 0) half = 1;
    int16_t lvl = 8000;
    uint32_t cnt = 0;
    for (uint32_t i = 0; i < frames; i++) {
        if (++cnt >= half) { cnt = 0; lvl = (int16_t)-lvl; }
        buf[i * 2] = lvl;
        buf[i * 2 + 1] = lvl;
    }
    audio_play_pcm_ch(mix_ch, buf, frames);
    kfree(buf);
}

void audio_tone(uint32_t freq, uint32_t ms) { audio_tone_ch(MIX_APP, freq, ms); }

static uint8_t *ring_mem;
static uint32_t ring_bytes, ring_wr, ring_rd, ring_q;
static uint64_t ring_heard;
#define RING_LEAD  (48u * 4 * 20)
#define RING_GUARD (4096u)

static void ring_zero(uint32_t a, uint32_t b) {
    if (a == b) return;
    if (a < b) { for (uint32_t i = a; i < b; i++) ring_mem[i] = 0; return; }
    for (uint32_t i = a; i < ring_bytes; i++) ring_mem[i] = 0;
    for (uint32_t i = 0; i < b; i++) ring_mem[i] = 0;
}

static void ring_catch_up(void) {
    uint32_t rd = dev->ring_pos() % ring_bytes & ~3u;
    uint32_t moved = (rd + ring_bytes - ring_rd) % ring_bytes;
    ring_zero(ring_rd, rd);
    ring_rd = rd;
    ring_heard += moved / 4;
    if (moved >= ring_q) {
        ring_q = 0;
        ring_wr = (rd + RING_LEAD) % ring_bytes;
    } else ring_q -= moved;
}

int audio_ring_open(void) {
    if (ring_on) return 0;
    if (!dev || !dev->ring_open) return -1;
    if (preempt) preempt();
    ring_mem = dev->ring_open(&ring_bytes);
    if (!ring_mem || ring_bytes < 16384) { ring_mem = 0; return -1; }
    apply_gain(MIX_MEDIA);
    ring_rd = dev->ring_pos() % ring_bytes & ~3u;
    ring_wr = (ring_rd + RING_LEAD) % ring_bytes;
    ring_q = 0; ring_heard = 0;
    ring_on = 1;
    return 0;
}

int audio_ring_active(void) { return ring_on; }

uint32_t audio_ring_space(void) {
    if (!ring_on) return 0;
    ring_catch_up();
    uint32_t room = ring_bytes - RING_GUARD - RING_LEAD;
    return ring_q >= room ? 0 : (room - ring_q) / 4;
}

uint32_t audio_ring_write(const int16_t *pcm, uint32_t frames) {
    uint32_t room = audio_ring_space();
    if (frames > room) frames = room;
    if (!frames) return 0;
    uint32_t n = frames * 4, first = ring_bytes - ring_wr;
    if (first > n) first = n;
    const uint8_t *src = (const uint8_t *)pcm;
    for (uint32_t i = 0; i < first; i++) ring_mem[ring_wr + i] = src[i];
    for (uint32_t i = first; i < n; i++) ring_mem[i - first] = src[i];
    ring_wr = (ring_wr + n) % ring_bytes;
    ring_q += n;
    mixer_note_peak(MIX_MEDIA, pcm, frames);
    return frames;
}

uint32_t audio_ring_queued(void) {
    if (!ring_on) return 0;
    ring_catch_up();
    return ring_q / 4;
}

uint64_t audio_ring_played(void) {
    if (!ring_on) return 0;
    ring_catch_up();
    return ring_heard;
}

void audio_ring_close(void) {
    if (!ring_on) return;
    dev->ring_close();
    ring_on = 0; ring_mem = 0; ring_q = 0;
}

static int cap_open;

int audio_capture_ok(void)     { return dev && dev->cap_open != 0; }
int audio_capture_active(void) { return cap_open; }

const char *audio_capture_name(void) {
    return audio_capture_ok() ? dev->cap_name() : "";
}

int audio_capture_open(void) {
    if (!audio_capture_ok()) return -1;
    if (cap_open) return 0;
    if (dev->cap_open() != 0) return -1;
    dev->cap_gain(mixer_effective(MIX_CAPTURE));
    cap_open = 1;
    return 0;
}

void audio_capture_close(void) {
    if (!cap_open) return;
    dev->cap_close();
    cap_open = 0;
}

uint32_t audio_capture_read(int16_t *out, uint32_t frames) {
    if (!cap_open || !out || !frames) return 0;
    uint32_t got = dev->cap_read(out, frames);
    if (got) mixer_note_peak(MIX_CAPTURE, out, got);
    return got;
}

void audio_capture_pump(void) {
    static int16_t scratch[2048 * 2];
    if (!cap_open) return;
    for (int i = 0; i < 16; i++)
        if (audio_capture_read(scratch, 2048) == 0) break;
}

void audio_init(void) {
    mixer_init();
    dev = hda_probe();
    if (!dev) dev = ac97_probe();
    if (!dev) { kprintf("[audio] no PCI codec; PC speaker only\n"); return; }
    apply_gain(MIX_APP);
}
