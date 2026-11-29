#pragma once
#include <stdint.h>

/* BoltMake: rules, variables (=, :=, +=), $@ $< $^, % pattern rules and .PHONY.
 * Rebuilds when a prerequisite's size or mtime differs from last time, not when it's newer. */

/* Run `path` as a makefile. `goals` are the targets asked for on the command
 * line, or none for the default. `dry` prints recipes without running them,
 * `silent` runs them without printing. Returns 0 if everything asked for is
 * current, -1 having printed why (or, for a failure before any recipe ran,
 * with a message in err). */
int make_run(const char *path, const char *const *goals, int ngoal,
             int dry, int silent, char *err, uint32_t errcap);
