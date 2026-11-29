#pragma once
#include <stddef.h>

typedef long time_t;
typedef long clock_t;
#define CLOCKS_PER_SEC 1000

struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
};

struct timespec { time_t tv_sec; long tv_nsec; };
struct timeval  { time_t tv_sec; long tv_usec; };

time_t      time(time_t *t);
clock_t     clock(void);
double      difftime(time_t a, time_t b);
time_t      mktime(struct tm *tm);
time_t      timegm(struct tm *tm);
struct tm  *gmtime(const time_t *t);
struct tm  *gmtime_r(const time_t *t, struct tm *out);
struct tm  *localtime(const time_t *t);
struct tm  *localtime_r(const time_t *t, struct tm *out);
char       *asctime(const struct tm *tm);
char       *ctime(const time_t *t);
size_t      strftime(char *s, size_t max, const char *fmt, const struct tm *tm);
int         clock_gettime(int clk, struct timespec *ts);
#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1
