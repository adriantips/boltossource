#include <stdio.h>
#include "power.h"
#include "acpi.h"

static int (*prov_read)(battery_t *b);

void power_provide(int (*read)(battery_t *b)) { prov_read = read; }

int power_battery(battery_t *b) {
    if (!prov_read || !b) return 0;
    return prov_read(b) == 0;
}

int power_is_mobile(void) {
    int p = acpi_pm_profile();
    return p == 2 || p == 8;
}

const char *power_summary(void) {
    static char line[48];
    battery_t b;
    if (power_battery(&b) && b.present) {
        snprintf(line, sizeof line, "Battery %d%% %s",
                 b.percent, b.charging ? "charging" : "remaining");
        return line;
    }
    if (power_is_mobile()) return "Battery state unavailable";
    return "On AC power";
}
