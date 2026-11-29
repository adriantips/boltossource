#pragma once

#include <stdint.h>

enum {
    OP_PUSHI, OP_PUSHS, OP_LOADL, OP_STOREL, OP_LOADG, OP_STOREG,
    OP_POP, OP_DUP,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_NEG,
    OP_BAND, OP_BOR, OP_BXOR, OP_SHL, OP_SHR,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_NOT,
    OP_JMP, OP_JZ, OP_JNZ,
    OP_CALL, OP_RET,
    OP_PRINT, OP_PRINTLN, OP_PRINTF, OP_CSPRINT, OP_PUTC,
    OP_BUILTIN, OP_INDEX, OP_HALT,
    OP_NEWARR, OP_ASTORE,
    OP_NEWSTRUCT, OP_NEWSTRUCTARR, OP_FIELD, OP_FIELDSET, OP_REF,
};

typedef struct { int op; long a, b; const char *s; int line; } Instr;

typedef struct {
    const char *name;
    int nparams;
    int nlocals;
    int entry;
    int external;
} CCFunc;

typedef struct {
    const Instr  *code;  int ncode;
    const CCFunc *funcs; int nfunc;
    int nglob;
    const char *const *gnames;
    int start;
    int module;
} CCProgram;

char *ccnative_emit(const CCProgram *p, char *err, uint32_t errcap);
