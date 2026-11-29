#pragma once
#include <stdint.h>

/* BoltLD: a static linker for BoltAS objects and ar archives. Glues the .text and .data
 * together, resolves names, patches relocations, writes an ET_EXEC. */

#define LD_MAX_ERR    192
#define LD_MAX_INPUT  32

typedef struct {
    const char    *name;      /* for diagnostics: the path it was read from */
    const uint8_t *data;
    uint32_t       len;
} ld_input_t;

/* Link `n` inputs (ET_REL objects, `!<arch>` archives, or a mix) into a
 * freshly allocated executable image. `entry` names the entry point ("_start"
 * when null). Returns the image (caller kfree()s it) with *len set, or 0 with
 * a message in err.
 *
 * `stats` is optional; when given it is filled with what the link did, which
 * `ld -v` prints and the tests check.
 */
typedef struct {
    uint32_t objects;         /* units that actually made it into the link  */
    uint32_t from_archives;   /* how many of those were pulled from an .a   */
    uint32_t relocs;          /* holes filled                               */
    uint32_t text, data;      /* merged section sizes                       */
    uint32_t bss;             /* address space the file does not carry      */
    uint64_t entry;
} ld_stats_t;

uint8_t *ld_link(const ld_input_t *in, int n, const char *entry,
                 uint32_t *len, ld_stats_t *stats, char *err, uint32_t errcap);
