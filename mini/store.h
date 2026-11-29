#pragma once
#include <stdint.h>

#define STORE_MAX  64
enum { STORE_USED = 1, STORE_DONE = 2 };

typedef struct {
    char     name[48];
    uint64_t lba, sectors;
    uint64_t size;
    uint64_t written;
    uint32_t flags;
    uint8_t  sha256[32];
    char     meta[140];
} store_entry_t;

int  store_open(int create);
int  store_is_open(void);
const char *store_why(void);
int  store_count(void);
const store_entry_t *store_at(int i);
const store_entry_t *store_find(const char *name);
const store_entry_t *store_create(const char *name, uint64_t size);
int  store_write(const store_entry_t *e, uint64_t off, const void *buf, uint32_t len);
int  store_read(const store_entry_t *e, uint64_t off, void *buf, uint32_t len);
int  store_progress(const char *name, uint64_t written, int done, const uint8_t *sha256);
int  store_set_meta(const char *name, const char *meta);
int  store_remove(const char *name);
uint64_t store_free(void);
uint64_t store_total(void);
int  store_debug(char *out, int cap);
