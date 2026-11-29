#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct { uint8_t *base; uint64_t size, used; } arena_t;
void *arena_alloc(arena_t *a, uint64_t n);

typedef void (*par_fn)(void *arg, int part, int nparts);
typedef void (*par_run)(par_fn fn, void *arg);

enum { GT_F32 = 0, GT_F16 = 1, GT_Q4_0 = 2, GT_Q4_1 = 3, GT_Q8_0 = 8, GT_Q6_K = 14 };
typedef struct {
    const char *name; int name_len;
    int      type, nd;
    uint64_t ne[4];
    const uint8_t *data;
    uint64_t bytes;
} gtensor_t;

enum { ARCH_LLAMA, ARCH_QWEN2, ARCH_QWEN3 };

typedef struct llm llm_t;

typedef struct {
    int   arch;
    char  name[64];
    int   n_layer, dim, n_head, n_kv, head_dim, ffn, vocab, ctx_train;
    int   ctx;
    float rope_base, eps;
    int   bos, eos, eot;
    int   im_start, im_end, think, think_end, tool_call, tool_call_end;
    uint64_t weight_bytes;
    uint64_t state_bytes;
} llm_info_t;

llm_t *llm_open(const uint8_t *file, uint64_t len, arena_t *a, int ctx, char *err, int cap);
extern int llm_keys_f16;
llm_t *llm_open_split(const uint8_t *lo, uint64_t lo_len, const uint8_t *hi, uint64_t x, uint64_t len,
                      arena_t *a, int ctx, char *err, int cap);
uint64_t llm_split_point(const uint8_t *head, uint64_t have, uint64_t total, uint64_t max_hi);
const llm_info_t *llm_info(const llm_t *m);
uint64_t llm_state_bytes(const uint8_t *file, uint64_t len, int ctx);
void llm_set_par(llm_t *m, par_run run, int nparts);
int  llm_prepare(llm_t *m, arena_t *a);

int  llm_encode(llm_t *m, const char *utf8, int len, int *out, int cap);
int  llm_piece(llm_t *m, int tok, char *out, int cap);
int  llm_special(llm_t *m, const char *text);
int  llm_is_control(llm_t *m, int tok);

void   llm_reset(llm_t *m);
int    llm_pos(const llm_t *m);
void   llm_rewind(llm_t *m, int pos);
int    llm_feed(llm_t *m, const int *toks, int n, volatile int *stop);
float *llm_logits(llm_t *m);

typedef struct {
    float temp, top_p, rep_pen;
    int   top_k, rep_last;
    uint64_t seed;
} sampler_t;
int  llm_sample(llm_t *m, sampler_t *s, const int *recent, int nrecent);

typedef struct { uint64_t matmul_ns, attn_ns, other_ns, tokens, quant_ns, calls, sample_ns, attn_par_ns; } llm_stats_t;
llm_stats_t *llm_stats(llm_t *m);
uint64_t llm_now_ns(void);
