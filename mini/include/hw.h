#pragma once
#include <stdint.h>

struct rtc_time { uint16_t year; uint8_t mon, day, hour, min, sec; };
void rtc_now(struct rtc_time *t);
