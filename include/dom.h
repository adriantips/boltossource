#pragma once
#include <stdint.h>

enum { DOM_ELEMENT = 0, DOM_TEXT };

typedef struct dom_attr {
    char *name;
    char *value;
    struct dom_attr *next;
} dom_attr;

typedef struct dom_node {
    int   type;
    char *tag;
    char *text;
    dom_attr *attrs;
    struct dom_node *parent, *first_child, *last_child, *prev, *next;
} dom_node;

typedef struct dom_document {
    dom_node *root;
    void     *arena;
} dom_document;

dom_document *dom_parse(const char *src, uint32_t len);
void          dom_free(dom_document *d);

dom_node *dom_get_by_id(dom_document *d, const char *id);
dom_node *dom_query(dom_node *root, const char *selector);
int       dom_query_all(dom_node *root, const char *selector, dom_node **out, int cap);
int       dom_by_tag(dom_node *root, const char *tag, dom_node **out, int cap);
int       dom_by_class(dom_node *root, const char *cls, dom_node **out, int cap);
int       dom_matches(dom_node *n, const char *selector);
int       dom_specificity(const char *selector);

const char *dom_attr_get(dom_node *n, const char *name);
void        dom_attr_set(dom_document *d, dom_node *n, const char *name, const char *value);
int         dom_has_class(dom_node *n, const char *cls);

dom_node *dom_create_element(dom_document *d, const char *tag);
dom_node *dom_create_text(dom_document *d, const char *text);
void      dom_append_child(dom_node *parent, dom_node *child);
void      dom_insert_before(dom_node *parent, dom_node *child, dom_node *ref);
void      dom_remove(dom_node *n);
void      dom_set_text(dom_document *d, dom_node *n, const char *text);

int dom_inner_text(dom_node *n, char *out, uint32_t cap);
int dom_inner_html(dom_node *n, char *out, uint32_t cap);
