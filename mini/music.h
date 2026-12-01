#pragma once
#include <stdint.h>

// Streams HLS fMP4 AAC (SoundCloud's format) to sound.c, in the background.
enum { MU_IDLE = 0, MU_LOADING, MU_PLAYING, MU_PAUSED, MU_ENDED, MU_ERROR };

int  music_open(const char *url, int len_ms, int start_ms, int paused);
void music_poll(void);
void music_toggle(void);
void music_pause(void);
void music_resume(void);
void music_seek_ms(int ms);
void music_close(void);
int  music_state(void);
int  music_buffering(void);
int  music_pos_ms(void);
int  music_len_ms(void);
int  music_ahead_ms(void);
int  music_http_error(void);
int  music_take_ended(void);
const char *music_msg(void);
int  music_debug(char *out, int cap);
