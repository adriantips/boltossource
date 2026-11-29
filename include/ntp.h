#pragma once
#include <stdint.h>

struct rtc_time;

#define NTP_DEFAULT_SERVER 0xD8EF2300u

int      ntp_sync(uint32_t server_ip, uint32_t timeout_ms);

int      ntp_synced(void);
int64_t  ntp_offset(void);
uint32_t ntp_last_sync(void);

uint32_t ntp_now_unix(void);
void     ntp_now(struct rtc_time *out);

uint32_t ntp_unix_from_rtc(const struct rtc_time *t);
void     ntp_rtc_from_unix(uint32_t unix_secs, struct rtc_time *out);
