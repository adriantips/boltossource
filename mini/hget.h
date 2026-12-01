#pragma once
#include <stdint.h>

// HTTPS GET that keeps its connection: one request at a time, polled in small slices.
typedef struct hget hget_t;
enum { HG_IDLE = 0, HG_RUNNING, HG_DONE, HG_FAILED };

hget_t     *hget_new(uint32_t max_body);
int         hget_start(hget_t *h, const char *url);
int         hget_poll(hget_t *h, int ms);
int         hget_state(const hget_t *h);
int         hget_status(const hget_t *h);
uint8_t    *hget_body(hget_t *h, uint32_t *len);
uint8_t    *hget_take(hget_t *h, uint32_t *len);
uint32_t    hget_got(const hget_t *h);
const char *hget_error(const hget_t *h);
void        hget_cancel(hget_t *h);
void        hget_free(hget_t *h);
