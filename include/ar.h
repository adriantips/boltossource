#pragma once
#include <stdint.h>

#define AR_NAME_MAX 64
#define AR_MAX_ERR  128

enum { AR_FILE = 0, AR_INDEX = 1, AR_LONGNAMES = 2 };

typedef struct {
    const uint8_t *data;
    uint32_t       len;
    char           name[AR_NAME_MAX];
    int            kind;
} ar_member_t;

int ar_is_archive(const uint8_t *d, uint32_t len);

int ar_next(const uint8_t *ar, uint32_t arlen, uint32_t *pos,
            const char **longnames, uint32_t *longlen, ar_member_t *m);

typedef struct {
    const char    *name;
    const uint8_t *data;
    uint32_t       len;
} ar_input_t;

uint8_t *ar_create(const ar_input_t *in, int n, uint32_t *len,
                   char *err, uint32_t errcap);
