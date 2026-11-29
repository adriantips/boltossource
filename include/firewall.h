#pragma once
#include <stdint.h>

#define FW_IN   1
#define FW_OUT  2
#define FW_ANY  3

int  fw_check(int dir, uint8_t proto, uint32_t peer, uint16_t port);

int  fw_check6(int dir, uint8_t proto, uint16_t port);

int  fw_enabled(void);
void fw_set_enabled(int on);
void fw_set_default(int allow);
int  fw_get_default(void);

int  fw_add(int ntok, char **tok, const char *raw);
void fw_clear(void);
int  fw_count(void);
const char *fw_rule_text(int i);

void fw_stats(uint32_t *passed, uint32_t *blocked);
