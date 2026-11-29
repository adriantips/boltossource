#pragma once
#include <stdint.h>

struct firmware { const uint8_t *data; uint32_t size; };

void firmware_provide(const char *name, const uint8_t *data, uint32_t size);

int  firmware_request(const char *name, struct firmware *fw);
