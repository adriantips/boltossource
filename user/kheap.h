#pragma once
#include "ulibc.h"

static inline void *kmalloc(unsigned long n) { return malloc(n); }
static inline void  kfree(void *p)           { free(p); }
