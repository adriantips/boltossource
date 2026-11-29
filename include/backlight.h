#pragma once

void backlight_provide(const char *name, int (*set)(int pct));

const char *backlight_name(void);
int  backlight_get(void);

int  backlight_set(int pct);
