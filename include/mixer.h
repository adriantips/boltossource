#pragma once
#include <stdint.h>

/* The volume mixer: a level and a real mute per channel (master, media, system, app,
 * capture), kept in /etc/mixer.conf. Mute used to be "set volume to 0". Never again. */

enum {
    MIX_MASTER = 0,   /* scales everything below it                          */
    MIX_MEDIA,        /* Media player, Music: anything playing a file      */
    MIX_SYSTEM,       /* notification chimes, `play`, the startup sound      */
    MIX_APP,          /* Piano, DOOM, ring-3 programs, bare tones            */
    MIX_CAPTURE,      /* microphone input gain, not scaled by master       */
    MIX_COUNT
};

void mixer_init(void);            /* defaults, then /etc/mixer.conf          */
int  mixer_load(void);            /* re-read the file; 1 if it existed       */
int  mixer_save(void);            /* write it; 0 on success                  */
void mixer_reset(void);           /* back to the built-in defaults           */

int         mixer_count(void);
const char *mixer_name(int ch);        /* "media"  -- the on-disk spelling   */
const char *mixer_label(int ch);       /* "Media"  -- what the UI shows      */
const char *mixer_describe(int ch);    /* "Music, podcasts, video"           */
int         mixer_channel_by_name(const char *name);   /* -1 if unknown      */
int         mixer_is_input(int ch);    /* 1 for MIX_CAPTURE                  */

int  mixer_volume(int ch);             /* 0..100, the slider position        */
void mixer_set_volume(int ch, int pct);
int  mixer_muted(int ch);
void mixer_set_mute(int ch, int on);
void mixer_toggle_mute(int ch);

/* What the hardware is actually asked for: master * channel, and 0 if either
 * end is muted. For MIX_CAPTURE, the channel's own level with no master. */
int  mixer_effective(int ch);

/* The channel that currently owns the device, and the gain that goes with it.
 * audio.c sets this on every submit; the mixer app highlights it. */
int  mixer_active(void);
void mixer_set_active(int ch);

/* --- meters ---------------------------------------------------------------
 *  mixer_note_peak() is called by the audio dispatch layer with the buffer on
 *  its way to the codec. mixer_peak() decays towards zero with wall time, so a
 *  meter drawn at any frame rate falls smoothly and a stopped stream empties
 *  instead of freezing at whatever the last chunk happened to be.
 * ------------------------------------------------------------------------*/
void mixer_note_peak(int ch, const int16_t *pcm, uint32_t frames);
int  mixer_peak(int ch);               /* 0..100 */
