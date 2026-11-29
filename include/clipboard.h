#pragma once
#include <stdint.h>
#define CLIP_CAP       16384
#define CLIP_IMG_MAX   (4096 * 4096)

enum { CLIP_EMPTY = 0, CLIP_TEXT, CLIP_IMAGE, CLIP_FILES };

int         clip_kind(void);
const char *clip_kind_name(void);
void        clip_clear(void);

void        clip_set(const char *s, int len);
const char *clip_get(void);
int         clip_len(void);

int             clip_set_image(const uint32_t *px, int w, int h);
const uint32_t *clip_image(int *w, int *h);

int         clip_set_files(const char *paths, int len);
int         clip_file_count(void);
int         clip_file_at(int i, char *out, uint32_t cap);

#define CLIP_HIST      16
#define CLIP_HIST_IMG  (24u * 1024 * 1024)

int             clip_hist_count(void);
int             clip_hist_kind(int i);
const char     *clip_hist_text(int i);
int             clip_hist_len(int i);
const uint32_t *clip_hist_image(int i, int *w, int *h);
int             clip_hist_pinned(int i);
void            clip_hist_pin(int i, int on);
int             clip_hist_restore(int i);
void            clip_hist_remove(int i);
void            clip_hist_clear(void);
