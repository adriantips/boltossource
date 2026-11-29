#pragma once
#include <stdint.h>
#include "interrupts.h"

#define CORE_DIR        "/var/crash"
#define CORE_MAGIC      "BOLTCORE"
#define CORE_VERSION    1
#define CORE_STACK_MAX  (32 * 1024)
#define CORE_KEEP       8

typedef struct {
    char     magic[8];
    uint32_t version;
    uint32_t pid;
    char     exe[64];
    char     when[24];
    uint64_t cr2;
    uint64_t stack_base;
    uint32_t stack_len;
    uint32_t flags;
    struct registers regs;
} core_hdr_t;

_Static_assert(sizeof(core_hdr_t) == 128 + sizeof(struct registers),
               "core_hdr_t has gained padding: the dump format would change");

void core_write(int pid, const char *exe, struct registers *r);
