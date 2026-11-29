#pragma once
#include <stdint.h>

typedef struct dl dl_t;
typedef int (*dl_sink)(void *ctx, uint64_t off, const uint8_t *p, uint32_t n);
enum { DL_RUNNING = 0, DL_DONE = 1, DL_FAILED = -1 };

dl_t       *dl_start(const char *url, uint64_t from, dl_sink sink, void *ctx);
int         dl_poll(dl_t *d, int ms);
uint64_t    dl_total(const dl_t *d);
uint64_t    dl_got(const dl_t *d);
uint32_t    dl_rate(const dl_t *d);
const char *dl_error(const dl_t *d);
void        dl_free(dl_t *d);
