#pragma once
#include "llm.h"
#include "kern.h"

enum { PRE_QWEN2, PRE_SMOLLM, PRE_GPT2 };

typedef struct {
    const gtensor_t *attn_norm, *q, *k, *v, *o, *q_bias, *k_bias, *v_bias, *q_norm, *k_norm;
    const gtensor_t *ffn_norm, *gate, *up, *down;
} layer_t;

typedef struct {
    int n;
    const uint8_t **str; uint16_t *len;
    uint8_t *type;
    uint32_t *vh; uint32_t vmask;
    uint64_t *mk; uint32_t *mv; uint32_t mmask;
    uint32_t *mres;
    int byte_tok[256];
    uint8_t cp2byte[324];
    int pre;
} vocab_t;

struct llm {
    llm_info_t info;
    gtensor_t *t; int nt;
    const gtensor_t *tok_embd, *out_norm, *output;
    layer_t *L;
    vocab_t voc;
    int rope_neox;
    int8_t *kc, *vc;
    __fp16 *kh;
    int k16;
    float  *ks;
    float  *vs;
    int16_t *w16;
    int pos;
    float *x, *xb, *xb2, *q, *k, *v, *att, *hb, *hb2, *logits;
    aq_t *aq;
    float *rope_cos, *rope_sin;
    int B;
    par_run par; int nparts;
    llm_stats_t st;
};

int  vocab_load(llm_t *m, const uint8_t *file, uint64_t len, arena_t *a, char *err, int cap);
const gtensor_t *find_tensor(const llm_t *m, const char *name);
