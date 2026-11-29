#pragma once

/* Brightness. Real backlights need GPU registers or ACPI AML, and QEMU has neither, so for
 * now it's a software dimmer. A real driver plugs in with backlight_provide(). */

/* A real backlight driver takes over by calling this. Passing a NULL setter
 * hands control back to the software dimmer. */
void backlight_provide(const char *name, int (*set)(int pct));

const char *backlight_name(void);   /* what is doing the dimming            */
int  backlight_get(void);           /* 10..100                              */

/* Clamped to 10..100. Nought is a screen nobody can get back from without
 * knowing the shortcut, which is a brick as far as the person holding it is
 * concerned. Returns 0, or -1 if the provider refused. */
int  backlight_set(int pct);
