#pragma once
#include <stdint.h>

#define CCB_MAX_SRC   32
#define CCB_MAX_INC    8
#define CCB_MAX_DEF   16
#define CCB_MAX_TGT   16
#define CCB_NAME_MAX  40
#define CCB_SRC_MAX   80
#define CCB_PATH_MAX 192

#define CCB_FILE "build.txt"

typedef struct {
    char name[CCB_NAME_MAX];
    char dir[CCB_PATH_MAX];
    char src[CCB_MAX_SRC][CCB_SRC_MAX];
    int  nsrc;
    char inc[CCB_MAX_INC][CCB_PATH_MAX];
    int  ninc;
    char def[CCB_MAX_DEF][64];
    int  ndef;
    int  implicit;
} ccb_target_t;

int ccb_list(const char *dir, char names[][CCB_NAME_MAX], int max);

int ccb_load(const char *dir, const char *want, ccb_target_t *t,
             char *err, uint32_t errcap);

void ccb_from_list(ccb_target_t *t, const char *const *files, int nfile);
void ccb_add_source(ccb_target_t *t, const char *name);
void ccb_add_include(ccb_target_t *t, const char *dir);
void ccb_add_define(ccb_target_t *t, const char *namevalue);

int ccb_lang(const ccb_target_t *t);

int ccb_is_source(const char *name);

char *ccb_unit(const ccb_target_t *t, char *err, uint32_t errcap);

void ccb_src_path(const ccb_target_t *t, int i, char *out, uint32_t cap);
