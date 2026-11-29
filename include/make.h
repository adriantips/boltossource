#pragma once
#include <stdint.h>

int make_run(const char *path, const char *const *goals, int ngoal,
             int dry, int silent, char *err, uint32_t errcap);
