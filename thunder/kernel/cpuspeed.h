#pragma once
void power_init(void), power_core(void), power_tick(void), power_tell(void (*say)(const char *, ...)); int power_nap(int *flag, u64 ns);
