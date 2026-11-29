#pragma once

/* BoltCC: a small C / C++ / C# compiler to bytecode, plus the VM that runs it.
 * Integers and strings only. */

enum { BCC_C = 0, BCC_CPP = 1, BCC_CSHARP = 2 };

const char *boltcc_lang_name(int lang);
const char *boltcc_version(void);

/* Compile and run src for the given dialect. Returns 0 on success; nonzero on a
 * compile or runtime error (a diagnostic has already been printed). */
int  boltcc_run(int lang, const char *src);

/* Compile and run under the source-level debugger: the VM stops on the first
 * line and takes commands (breakpoints, stepping, backtrace, printing locals).
 * `src` is also what `list` displays, so it should be the preprocessed unit the
 * line numbers refer to. */
int  boltcc_debug(int lang, const char *src);

/* Compile src and return NASM-syntax x86-64 for it instead of running it: the
 * same front end and the same bytecode, handed to kernel/ccnative.c rather than
 * to the VM. Returns 0 with *asm_out set to a kmalloc'd string the caller
 * kfree()s, or nonzero having already printed why: usually because the
 * program uses something the native backend does not implement, which it names.
 */
int  boltcc_native(int lang, const char *src, char **asm_out);

/* The same, as one translation unit of a larger program rather than as a whole
 * one: functions and file-scope variables become names the linker can see, a
 * prototype with no definition here becomes a call into another object, and
 * the entry point is emitted only by the unit that defines main(). `cc -c`
 * assembles the result into a relocatable; `ld` makes a program of several.
 *
 * A unit with no main() may not give a file-scope variable an initialiser,
 * because the code that would run it lives in the preamble only that unit has.
 * It says so rather than leaving the variable quietly zero. */
int  boltcc_module(int lang, const char *src, char **asm_out);
