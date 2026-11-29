#pragma once

typedef struct {
    int present;
    int percent;
    int charging;
} battery_t;

int power_battery(battery_t *b);

const char *power_summary(void);

int power_is_mobile(void);

void power_provide(int (*read)(battery_t *b));
