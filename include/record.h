#pragma once
#include <stdint.h>

#define REC_MAX_BYTES  (8u * 1024 * 1024)
#define REC_MAX_FRAMES 1800

int rec_start(const char *path, int fps);

int rec_stop(char *saved, uint32_t cap);

void rec_cancel(void);
const char *rec_strerror(int rc);

int      rec_active(void);
int      rec_frames(void);
uint32_t rec_bytes(void);
uint32_t rec_elapsed_ms(void);
int      rec_fps(void);
const char *rec_path(void);

void rec_pump(void);
