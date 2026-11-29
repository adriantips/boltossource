#pragma once

/* Power source. Reading a PC battery means running ACPI AML, which we can't, so this
 * only knows whether the FADT says it's a laptop. power_provide() is where a real driver goes. */

typedef struct {
    int present;      /* a battery was actually reported                    */
    int percent;      /* 0..100, meaningless unless present                 */
    int charging;     /* 1 charging, 0 discharging                          */
} battery_t;

/* 1 if `b` was filled in, 0 if nothing can report a battery. */
int power_battery(battery_t *b);

/* A line to show a person: "On AC power", "Battery 62% charging", or
 * "Battery state unavailable" on a machine that has one we cannot read. */
const char *power_summary(void);

/* Whether the firmware describes this machine as portable (FADT preferred
 * power management profile 2 or 3: Mobile, or a Tablet/Appliance profile). */
int power_is_mobile(void);

/* Where a real battery driver arrives. NULL restores "nothing reports one". */
void power_provide(int (*read)(battery_t *b));
