#pragma once
#include <stdint.h>

typedef void *js_dom_node;

typedef struct js_host {
    void *ud;
    js_dom_node (*get_by_id)(void *ud, const char *id);
    js_dom_node (*get_by_tag)(void *ud, const char *tag, int index);
    void        (*set_inner)(void *ud, js_dom_node n, const char *html);
    int         (*get_inner)(void *ud, js_dom_node n, char *out, uint32_t cap);
    void        (*set_text)(void *ud, js_dom_node n, const char *text);
    void        (*doc_write)(void *ud, const char *html);
    void        (*set_title)(void *ud, const char *title);
    void        (*log)(void *ud, const char *msg);
    js_dom_node (*query)(void *ud, const char *selector);
    js_dom_node (*create_el)(void *ud, const char *tag);
    void        (*append_child)(void *ud, js_dom_node parent, js_dom_node child);
    void        (*set_attr)(void *ud, js_dom_node n, const char *name, const char *value);
    int         (*get_attr)(void *ud, js_dom_node n, const char *name, char *out, uint32_t cap);
    int         (*ls_get)(void *ud, const char *key, char *out, uint32_t cap);
    void        (*ls_set)(void *ud, const char *key, const char *val);
    void        (*ls_remove)(void *ud, const char *key);
    int         (*cookie_get)(void *ud, char *out, uint32_t cap);
    void        (*cookie_set)(void *ud, const char *kv);
    int         (*fetch)(void *ud, const char *url, char *out, uint32_t cap, int *status);
} js_host;

int js_run(const char *src, uint32_t len, js_host *host, char *err, uint32_t errcap);

typedef struct js_vm js_vm;
js_vm *js_vm_create(js_host *host);
int    js_vm_eval(js_vm *vm, const char *src, uint32_t len, char *err, uint32_t errcap);
int    js_vm_pump(js_vm *vm, uint64_t now_ms);
int    js_vm_dispatch(js_vm *vm, js_dom_node target, const char *type);
int    js_vm_has_work(js_vm *vm);
void   js_vm_destroy(js_vm *vm);
