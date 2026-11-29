#pragma once
#include <stdint.h>

int  shot_take(const char *path, char *saved, uint32_t cap);
const char *shot_strerror(int rc);

int  shot_ensure_parent(const char *path);

void shot_dir(char *out, uint32_t cap);
