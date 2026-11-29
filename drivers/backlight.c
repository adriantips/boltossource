#include "backlight.h"
#include "framebuffer.h"

static const char *prov_name = "software dimmer";
static int (*prov_set)(int pct);
static int level = 100;

void backlight_provide(const char *name, int (*set)(int pct)) {
    prov_set  = set;
    prov_name = name && name[0] ? name : (set ? "backlight" : "software dimmer");
    fb_set_dim(100);
    backlight_set(level);
}

const char *backlight_name(void) { return prov_name; }
int         backlight_get(void)  { return level; }

int backlight_set(int pct) {
    if (pct < 10)  pct = 10;
    if (pct > 100) pct = 100;
    if (prov_set) {
        if (prov_set(pct) != 0) return -1;
    } else {
        fb_set_dim(pct);
    }
    level = pct;
    return 0;
}
