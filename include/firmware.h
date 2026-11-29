#pragma once
#include <stdint.h>

/* Firmware blobs for Wi-Fi parts. There's no firmware store yet, so it's an in-RAM table. */
struct firmware { const uint8_t *data; uint32_t size; };

/* Register a named blob. data must stay live for the kernel's lifetime. */
void firmware_provide(const char *name, const uint8_t *data, uint32_t size);

/* Look up a blob by name. Returns 0 and fills *fw on hit, -1 if absent. */
int  firmware_request(const char *name, struct firmware *fw);
