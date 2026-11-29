#pragma once
#include <stdint.h>

/* MP3 decoding, straight to 48 kHz 16-bit stereo like everything else. The state is big
 * (overlap, synthesis FIFOs, the bit reservoir), so it lives on the heap. */

typedef struct mp3 mp3_t;

/* Parse enough of `file` to know it is an MP3 and to report its shape. The
 * buffer must outlive the decoder: frames are read from it in place. Returns
 * NULL and points *err (optional) at a static reason. */
mp3_t *mp3_open(const void *file, uint32_t len, const char **err);
void   mp3_close(mp3_t *m);

/* Convert up to `frames` output frames (interleaved L/R at AUDIO_RATE) into
 * `out`. Returns how many it produced; fewer than asked for, or zero, is the
 * end of the stream. */
uint32_t mp3_read(mp3_t *m, int16_t *out, uint32_t frames);

/* As mp3_read, but decodes at most one MPEG frame before returning, so the
 * worst case is bounded whatever `frames` says. Zero means the stream ended;
 * a caller filling a buffer loops until it has enough or gets zero. */
uint32_t mp3_step(mp3_t *m, int16_t *out, uint32_t frames);

uint32_t mp3_duration_ms(const mp3_t *m);
uint32_t mp3_position_ms(const mp3_t *m);
void     mp3_seek_ms(mp3_t *m, uint32_t ms);
int      mp3_done(const mp3_t *m);

/* What the stream turned out to be, for a player that wants to say so:
 * "MPEG-1 Layer III, 44.1 kHz joint stereo, 192 kbps". Valid until close. */
const char *mp3_describe(const mp3_t *m);
uint32_t    mp3_rate(const mp3_t *m);
uint32_t    mp3_channels(const mp3_t *m);
uint32_t    mp3_bitrate(const mp3_t *m);      /* kbps; the first frame's, or the
                                               * average over a VBR header     */

/* 1 if these bytes begin an MP3: an ID3 tag or a run of frame headers that
 * agree with each other. Cheap; does not decode. */
int mp3_sniff(const void *file, uint32_t len);
