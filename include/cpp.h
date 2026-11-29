#pragma once
#include <stdint.h>

char *cpp_run(const char *src, const char *path, char *err, uint32_t errcap);

void  cpp_add_include_dir(const char *dir);
void  cpp_reset_include_dirs(void);

void  cpp_define_cli(const char *namevalue);
void  cpp_reset_defines(void);
