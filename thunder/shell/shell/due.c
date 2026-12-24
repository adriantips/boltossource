// Once a minute: is an alarm due, or something on the calendar? thunder-clock and thunder-calendar write these files.
#include "desk.h"

static void alarms(GDateTime *t, const char *now) {
    char *f = th_data("alarms"), *s = th_file(f), **l = g_strsplit(s, "\n", -1); int wrote = 0;
    for (int i = 0; l[i]; i++) {
        char **c = g_strsplit(l[i], "\t", 4); int days = 0;
        if (g_strv_length(c) == 4 && !strcmp(c[0], now) && *c[2] == '1' && (!(days = atoi(c[1])) || days >> (g_date_time_get_day_of_week(t) - 1) & 1)) {
            char *q = g_shell_quote(c[3]), *x = g_strdup_printf("exec thunder-clock --ring %s", q); th_run(x); g_free(q); g_free(x);
            if (!days) { char *n = g_strdup_printf("%s\t0\t0\t%s", c[0], c[3]); g_free(l[i]); l[i] = n; wrote = 1; }      // just once was just now
        }
        g_strfreev(c);
    }
    if (wrote) { char *n = g_strjoinv("\n", l); g_file_set_contents(f, n, -1, NULL); g_free(n); } g_strfreev(l); g_free(s); g_free(f);
}
// Once a day it looks for a new ThunderOS, once a week for programs too, and tells you once. Getting them is up to you
static gint64 again;
static void looked(int ok, char *t, gpointer week) {
    char *n = th_val(t, "new"), *p = th_val(t, "programs"), *why = th_val(t, "why"), *told = th_get("told", ""), *ready = th_val(t, "ready"), *bad = th_val(t, "bad"), now[24]; if (!ok || why) again = g_get_monotonic_time() + G_TIME_SPAN_HOUR; else { g_snprintf(now, 24, "%" G_GINT64_FORMAT, g_get_real_time() / G_USEC_PER_SEC); th_set("looked", now); }
    if (n && strcmp(n, told) && !ready && !bad) { char *s = g_strdup_printf(_("ThunderOS %s is out"), n); notify(s, _("Click to see what's new and get it."), "system-software-update", "thunder-settings updates"); g_free(s); th_set("told", n); }
    else if (week && p) { int k = atoi(p); g_snprintf(now, 24, "%" G_GINT64_FORMAT, g_get_real_time() / G_USEC_PER_SEC); th_set("toldapps", now); if (k > 0) { char *s = g_strdup_printf(ngettext("%d program has a newer version.", "%d programs have a newer version.", k), k); notify(s, _("Click to update."), "system-software-update", "thunder-settings updates"); g_free(s); } }
    g_free(n); g_free(p); g_free(why); g_free(told); g_free(ready); g_free(bad);
}
static void lookout(void) {
    static int up; gint64 now = g_get_real_time() / G_USEC_PER_SEC; if (++up < 3 || !th_boss() || !th_num("lookout", 1) || !access("/etc/thunder/live", F_OK) || g_get_monotonic_time() < again || (now - th_num("looked", 0) < 86400 && now > th_num("looked", 0))) return;
    again = g_get_monotonic_time() + G_TIME_SPAN_HOUR; int week = now - th_num("toldapps", 0) > 7 * 86400; th_do(NULL, looked, GINT_TO_POINTER(week), "thunder", "update", "--look", week ? NULL : "--system", NULL);
}
void due(GDateTime *t) {
    lookout();
    char now[6]; g_snprintf(now, 6, "%02d:%02d", g_date_time_get_hour(t), g_date_time_get_minute(t)); alarms(t, now);
    char *f = th_data("calendar"), *s = th_file(f), **l = g_strsplit(s, "\n", -1); GDate d; g_date_set_dmy(&d, g_date_time_get_day_of_month(t), g_date_time_get_month(t), g_date_time_get_year(t));
    char *day = g_date_time_format(t, "%F"), *had = th_get("toldday", ""); int whole = strcmp(now, "09:00") >= 0 && strcmp(day, had); if (whole) th_set("toldday", day); g_free(day); g_free(had);      // whole days: at nine, or whenever you get up
    for (int i = 0; l[i]; i++) {
        char **c = g_strsplit(l[i], "\t", 4); int y, m, dd; if (g_strv_length(c) != 4 || (*c[1] == '-' ? !whole : strcmp(c[1], now)) || sscanf(c[0], "%d-%d-%d", &y, &m, &dd) != 3 || !g_date_valid_dmy(dd, m, y)) { g_strfreev(c); continue; }
        GDate e; g_date_set_dmy(&e, dd, m, y); int n = g_date_days_between(&e, &d), last = MIN(dd, g_date_get_days_in_month(g_date_get_month(&d), g_date_get_year(&d)));
        if (!n || (n > 0 && ((*c[2] == 'w' && n % 7 == 0) || (*c[2] == 'm' && g_date_get_day(&d) == last) || (*c[2] == 'y' && (int)g_date_get_month(&d) == m && g_date_get_day(&d) == last)))) notify(c[3], *c[1] == '-' ? _("Today") : c[1], "office-calendar", "thunder-calendar");
        g_strfreev(c);
    }
    g_strfreev(l); g_free(s); g_free(f);
}
