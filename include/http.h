#pragma once
#include <stdint.h>

int http_get(const char *url, char *out, uint32_t cap,
             int *status, char *location, uint32_t loc_cap);

extern volatile uint32_t http_rx_bytes;

int http_request(const char *method, const char *url, const char *headers,
                 const void *body, uint32_t body_len, char *out, uint32_t cap,
                 int *status, char *location, uint32_t loc_cap);

struct http_conn;
struct http_conn *http_open(const char *url, int *status);
int  http_conn_can_reuse(struct http_conn *c, const char *url);
int  http_fetch(struct http_conn *c, const char *url, char *out, uint32_t cap,
                int *status, char *location, uint32_t loc_cap);
void http_close_conn(struct http_conn *c);

int  http_cookie_get(const char *host, char *out, uint32_t cap);
void http_cookie_set(const char *host, const char *kv);
