#pragma once
#include <stdint.h>
#include "llm.h"

typedef struct { int8_t q[32]; float d, s; int32_t sq, pad_; } aq_t;

enum { GT_X4 = 0x100 };
int   x4_able(int type, int rows);
void  repack_x4(int type, uint8_t *data, int rows, int n, uint8_t *tmp);
void  mm_x4(int type, const uint8_t *group, int n, const aq_t *const xs[4], int B, float out[4][4]);
void  dequant_any(int type, const uint8_t *data, int r, int n, float *y);

uint64_t row_bytes(int type, int n);
int   type_ok(int type, int n);
void  quantize_act(const float *x, int n, aq_t *out);
void  dequant_row(int type, const uint8_t *row, float *y, int n);
float dot_row(int type, const uint8_t *row, const aq_t *x, const float *xf, int n);
void  dot_row4(int type, const uint8_t *row, const aq_t *const xs[4], const float *const xfs[4], int n, float out[4]);
float dot_ref(int type, const uint8_t *row, const aq_t *x, const float *xf, int n);
