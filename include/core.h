#pragma once
#include <stdint.h>
#include "interrupts.h"

/* Core dumps: the trap frame, the mapped part of the user stack, and the executable's
 * path, so core show can rebuild a named backtrace later. */

#define CORE_DIR        "/var/crash"
#define CORE_MAGIC      "BOLTCORE"
#define CORE_VERSION    1
#define CORE_STACK_MAX  (32 * 1024)     /* bytes of stack captured, at most  */
#define CORE_KEEP       8               /* dumps kept in /var/crash          */

typedef struct {
    char     magic[8];              /* "BOLTCORE", no NUL                    */
    uint32_t version;
    uint32_t pid;
    char     exe[64];               /* the program's path, for its symbols   */
    char     when[24];              /* "YYYY-MM-DD HH:MM:SS"                 */
    uint64_t cr2;                   /* faulting address (page faults)        */
    uint64_t stack_base;            /* lowest captured stack address         */
    uint32_t stack_len;             /* bytes of stack that follow the header */
    uint32_t flags;
    struct registers regs;
} core_hdr_t;

/* Every field above is naturally aligned, so the on-disk form is exactly the
 * in-memory one without packing it, which matters because a packed struct
 * would make `&hdr->regs` an unaligned pointer for the reader. The assertion
 * is what keeps that true if a field is ever added. */
_Static_assert(sizeof(core_hdr_t) == 128 + sizeof(struct registers),
               "core_hdr_t has gained padding: the dump format would change");

/* Write a core file for the ring-3 process that just faulted. Called from the
 * fault path with the process's address space still loaded, which is the only
 * moment its stack can be read. Best effort: a crash report that fails to save
 * must never stop the kill from happening. */
void core_write(int pid, const char *exe, struct registers *r);
