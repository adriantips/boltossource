#pragma once
#include <stdint.h>

/* Screen recording: sample the panel from the compositor loop, keep the changed
 * rectangle, write an APNG. Stops itself at REC_MAX_BYTES. */

#define REC_MAX_BYTES  (8u * 1024 * 1024)   /* stop before the heap notices */
#define REC_MAX_FRAMES 1800

/* Start recording to `path`, or to the next free ~/Videos/screencast-N.png
 * when it is NULL. `fps` is the sampling rate (1..30; 0 picks 5).
 * 0 on success, or:
 *   -1 already recording   -2 no panel   -3 out of memory
 *   -5 could not start the encoder */
int rec_start(const char *path, int fps);

/* Stop and write the file. Fills `saved` with the path used. 0, or:
 *   -7 not recording   -4 could not write the file   -6 nothing was captured */
int rec_stop(char *saved, uint32_t cap);

void rec_cancel(void);              /* throw it away without writing anything */
const char *rec_strerror(int rc);

int      rec_active(void);
int      rec_frames(void);
uint32_t rec_bytes(void);
uint32_t rec_elapsed_ms(void);
int      rec_fps(void);
const char *rec_path(void);         /* where it will be written */

/* Called from the compositor loop. Samples the panel when the interval has
 * elapsed and does nothing at all when no recording is running. */
void rec_pump(void);
