#pragma once
#include <stdint.h>

int  uni_to_cp1252(uint32_t cp);
int  utf8_to_cp1252(const char *in, int len, char *out, int cap);
void entities_decode(char *s);

void url_resolve(const char *base, const char *href, char *out, int cap);
void url_host(const char *url, char *out, int cap);
void url_encode(const char *in, char *out, int cap);
void url_decode(const char *in, int len, char *out, int cap);
int  url_param(const char *url, const char *name, char *out, int cap);

enum { J_NULL, J_FALSE, J_TRUE, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct jv {
    uint8_t     t;
    int         n;
    const char *key;
    const char *s;
    struct jv  *kid, *next;
} jv;
typedef struct jarena jarena;

jv         *json_parse(const char *s, int len, jarena **arena);
void        json_free(jarena *a);
jv         *json_get(const jv *o, const char *key);
jv         *json_at(const jv *a, int i);
jv         *json_path(const jv *v, const char *path);
const char *json_s(const jv *v);
long long   json_i(const jv *v);
void        json_each(const jv *root, const char *key, int (*fn)(const jv *val, void *ud), void *ud);
int         json_text(const jv *v, char *out, int cap);

int web_request(const char *method, const char *url, const char *headers, const void *body, int body_len,
                char *out, int cap, int *status, char *final, int final_cap);
