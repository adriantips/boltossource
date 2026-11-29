#pragma once
#include <stdint.h>
#include "rt.h"

enum {
    TY_VOID, TY_BOOL, TY_CHAR, TY_UCHAR, TY_SHORT, TY_USHORT, TY_INT, TY_UINT, TY_LONG, TY_ULONG,
    TY_FLOAT, TY_DOUBLE, TY_ENUM, TY_PTR, TY_ARRAY, TY_FUNC, TY_STRUCT, TY_REF, TY_NULLPTR,
    TY_STRING, TY_VECTOR, TY_MAP, TY_SET, TY_PAIR, TY_OSTREAM, TY_ISTREAM, TY_LAMBDA,
};

typedef struct CType CType;
typedef struct CFunc CFunc;
typedef struct CNode CNode;

typedef struct { char *name; CType *ty; int offset; } CMember;

struct CType {
    int kind, size, align, is_union, is_const;
    CType *base;
    CType *base2;
    int len;
    char *name;
    CMember *mem; int nmem, complete;
    CFunc **meth; int nmeth;
    CType *super;
    int polymorphic, class_id;
    int owns;
    CType *ret; CType **params; int nparams, variadic;
    CType *origin;
    CNode **minit; int nminit;
    CFunc *dtor;
    int has_ctor;
    CFunc *op_lt;
};

enum {
    C_NUM, C_FNUM, C_STR, C_VAR, C_ADDR, C_DEREF, C_MEMBER, C_ASSIGN, C_CAST, C_COND, C_COMMA, C_CALL,
    C_ADD, C_SUB, C_MUL, C_DIV, C_MOD, C_SHL, C_SHR, C_BAND, C_BOR, C_BXOR, C_EQ, C_NE, C_LT, C_LE,
    C_GT, C_GE, C_LOGAND, C_LOGOR, C_NOT, C_BITNOT, C_NEG, C_PREINC, C_POSTINC, C_PTRADD, C_PTRDIFF,
    C_BUILTIN, C_METHOD, C_NEW, C_DELETE, C_THIS, C_LAMBDA, C_COPY, C_FUNCADDR, C_INIT, C_VLA,
    C_BLOCK, C_EXPR, C_IF, C_WHILE, C_DO, C_FOR, C_RANGEFOR, C_SWITCH, C_CASE, C_BREAK, C_CONTINUE,
    C_RETURN, C_DECL, C_GOTO, C_LABEL, C_TRY, C_THROW, C_NOP,
};

struct CNode {
    int k, line;
    CType *ty;
    CNode *a, *b, *c, *d;
    CNode **kids; int nk;
    int64_t ival; double fval;
    int64_t off;
    int global, op, flag;
    CFunc *fn;
    CNode *init;
    int *dtors; CType **dtor_ty; int ndtors;
    char *name;
    int case_lo, case_hi;
    CNode **cases; int ncases;
};

struct CFunc {
    char *name;
    CType *ty;
    CType *owner;
    int is_virtual, is_ctor, is_dtor, is_static, is_pure, is_const;
    char **pnames;
    CNode *body;
    int frame;
    int *poff;
    CNode **pdefault;
    int native;
    CNode *inits; int ninits;
    int line;
    int ret_off;
    CFunc *next_overload;
};

typedef union { int64_t i; uint64_t u; double d; } CV;

extern uint8_t *cc_mem;
extern uint64_t cc_memsz;
void  cc_fault(uint64_t addr, uint64_t n, int write) __attribute__((noreturn));
static inline uint8_t *cc_at(uint64_t a, uint64_t n, int w) {
    if (a < 4096 || a + n > cc_memsz || a + n < a) cc_fault(a, n, w);
    return cc_mem + a;
}
uint64_t cc_malloc(uint64_t n);
void     cc_free(uint64_t a);
uint64_t cc_realloc(uint64_t a, uint64_t n);
uint64_t cc_heap_in_use(void);

CV   cc_load(CType *t, uint64_t a);
void cc_store(CType *t, uint64_t a, CV v);

void cc_copy_value(CType *t, uint64_t dst, uint64_t src);
void cc_assign_value(CType *t, uint64_t dst, uint64_t src);
void cc_destroy(CType *t, uint64_t a);
uint64_t cc_temp(CType *t);
void cc_str_set(uint64_t s, const char *p, uint64_t n);
const char *cc_str_ptr(uint64_t s, uint64_t *n);

extern int cc_line;
void cc_error(const char *fmt, ...) __attribute__((noreturn));

enum { NB_NONE };
int    cc_lib_find(const char *name);
CV     cc_lib_call(int id, CNode *call, CV *args, int n);
const char *cc_lib_name(int id);
CType *cc_lib_type(int id);
void   cc_lib_init(void);
void   cc_out(const char *s, uint64_t n);
void   cc_flush(void);
int    cc_format(char *out, int cap, const char *fmt, CV *args, int nargs, CType **types);
int    cc_scanf(const char *fmt, CV *args, int nargs, int (*getc_)(void *), void *ctx);
int    cc_stdin_getc(void *ctx);
void   cc_stdin_unget(int c);

CV   cc_eval(CNode *n);
uint64_t cc_addr(CNode *n);
CV   cc_call(CFunc *f, CV *args, int n, uint64_t self, uint64_t ret_to);
int  cc_run_program(CFunc *mainf, CNode **ginit, int nginit);
void cc_init_at(uint64_t a, CType *t, CNode *init);
void cc_construct_default(CType *t, uint64_t a);
CV   cc_call_value(CV callee, CType *ct, CV *args, int n, uint64_t ret_to);
int  cc_compare(CType *t, uint64_t a, uint64_t b);
CFunc *cc_func_by_index(int i);
int  cc_func_index(CFunc *f);
extern CType *ty_manip;
void cc_lib_fix_type(CNode *n);

extern CType *ty_void, *ty_bool, *ty_char, *ty_uchar, *ty_short, *ty_ushort, *ty_int, *ty_uint, *ty_long,
             *ty_ulong, *ty_float, *ty_double, *ty_string, *ty_ostream, *ty_istream, *ty_nullptr;
CType *ty_ptr(CType *base);
CType *ty_ref(CType *base);
CType *ty_array(CType *base, int len);
CType *ty_vector(CType *elem);
CType *ty_set(CType *elem);
CType *ty_map(CType *k, CType *v);
CType *ty_pair(CType *a, CType *b);
int  ty_is_int(CType *t);
int  ty_is_flt(CType *t);
int  ty_is_num(CType *t);
int  ty_is_ptr(CType *t);
int  ty_owns(CType *t);
const char *ty_str(CType *t, char *buf, int cap);
CFunc *cc_find_method(CType *cls, const char *name, int virt_from_id);
CType *cc_class_by_id(int id);
