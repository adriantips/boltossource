#pragma once
extern int g_smap; void guard_init(void), guard_core(void), guard_lock(void), guard_tell(void (*say)(const char *, ...)); int guard_umip(struct registers *r); const char *guard_test(const char *what);
