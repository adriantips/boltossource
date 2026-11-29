#include <stdint.h>
#include "firmware.h"
#include "string.h"

/* In-RAM firmware registry. Empty for now, so firmware_request() returns -1 and a driver
 * that needs firmware fails its probe. */
#define FW_MAX 8

static struct fw_entry { const char *name; struct firmware fw; } table[FW_MAX];
static int fw_count;

void firmware_provide(const char *name, const uint8_t *data, uint32_t size) {
    if (fw_count >= FW_MAX) return;
    table[fw_count].name    = name;
    table[fw_count].fw.data = data;
    table[fw_count].fw.size = size;
    fw_count++;
}

int firmware_request(const char *name, struct firmware *fw) {
    for (int i = 0; i < fw_count; i++)
        if (strcmp(table[i].name, name) == 0) { *fw = table[i].fw; return 0; }
    return -1;
}
