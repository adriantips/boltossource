#pragma once
#include <stdint.h>
#include "mini.h"
#include "ui.h"
#include "pkg.h"
#include "store.h"
#include "llm.h"

typedef struct {
    const char *id;
    const char *name, *maker, *about;
    const char *repo, *file;
    const char *quant;
    uint64_t    size;
    const char *sha256;
    int         ctx;
    float       tok_s;
    float       temp, top_p; int top_k; float rep_pen;
} model_t;
extern const model_t ai_models[];
extern const int ai_nmodels;

enum { MS_NONE, MS_PARTIAL, MS_DOWNLOADING, MS_CHECKING, MS_READY };
int  model_state(int i, uint64_t *got, uint64_t *total, uint32_t *rate);
int  model_download(int i);
void model_cancel(void);
int  model_delete(int i);
int  model_fits(int i, char *why, int cap);
const char *model_error(void);
int  models_poll(void);
void models_init(void);
void models_tidy(void);
void model_path(int i, char *out, int cap);

enum { EN_NONE, EN_LOADING, EN_READY, EN_BUSY, EN_FAILED };
void engine_init(void);
int  engine_state(void);
int  engine_model(void);
int  engine_load(int i);
void engine_unload(void);
int  engine_poll(void);
const char *engine_error(void);
int  engine_load_pct(void);
llm_t *engine_llm(void);
int  engine_cores(void);
int  engine_run(const int *toks, int n, int max_new, const sampler_t *s);
void engine_stop(void);
int  engine_done(void);
int  engine_out(const int **toks);
int  engine_fed(void);
int  engine_req_len(void);
float engine_rate(void);
float engine_prompt_rate(void);
uint64_t llm_now_ns(void);

typedef struct { char title[160], url[256], text[700]; } hit_t;
int  web_search(const char *query, hit_t *hits, int max, char *why, int cap);
