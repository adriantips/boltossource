#pragma once
#include <stdint.h>

int         sleep_s3_ok(void);
const char *sleep_why(void);

int sleep_suspend(void);

uint32_t sleep_count(void);
