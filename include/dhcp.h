#pragma once
#include <stdint.h>

int  dhcp_configure(uint32_t timeout_ms);

uint32_t dhcp_leased_ip(void);
uint32_t dhcp_server_id(void);
uint32_t dhcp_lease_secs(void);
