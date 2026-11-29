#pragma once
#include <stdint.h>

/* BoltCPP, the C preprocessor: #include, #define (with arguments and #), #if/#ifdef and
 * friends, #pragma once, #error. No token pasting or variadic macros. */

/* Preprocess `src`, which came from `path` (used to resolve relative includes
 * and to report errors; may be 0 for a buffer with no file behind it).
 *
 * Returns a heap buffer the caller must kfree(), or 0 on failure: in which
 * case `err` holds a one-line diagnostic. */
char *cpp_run(const char *src, const char *path, char *err, uint32_t errcap);

/* Add a directory to the <> search path. /usr/include is registered by default,
 * which is where `cc` installs the bundled headers. */
void  cpp_add_include_dir(const char *dir);
void  cpp_reset_include_dirs(void);

/* Define a macro from the command line, as `cc -DNAME=value` does. */
void  cpp_define_cli(const char *namevalue);
void  cpp_reset_defines(void);
