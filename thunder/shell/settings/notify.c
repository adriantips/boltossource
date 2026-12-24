// Notifications: who may interrupt, and for how long. The shell keeps a list of everybody who ever tried.
#include "set.h"

static GtkWidget *quiet, *who;
static void hush(int on, gpointer d) { (void)d; th_set("quiet", on ? "1" : "0"); th_run("thunder-shell reload"); }
static void stay(const char *id, gpointer d) { (void)d; th_set("stay", id); th_run("thunder-shell reload"); }
static void mute(int on, gpointer name) {
    char *m = th_get("mutes", ""), **l = g_strsplit(m, ";", 0); GString *o = g_string_new(NULL); for (int i = 0; l[i]; i++) if (*l[i] && strcmp(l[i], name)) g_string_append_printf(o, "%s;", l[i]);
    if (!on) g_string_append_printf(o, "%s;", (char *)name); th_set("mutes", o->str); th_run("thunder-shell reload"); g_string_free(o, TRUE); g_strfreev(l); g_free(m);
}
// Kept by their menu entry, so the name is always in today's language
static char *called(const char *k) { if (!g_str_has_suffix(k, ".desktop")) return g_strdup(_(k)); GDesktopAppInfo *x = g_desktop_app_info_new(k); char *n = x ? g_strdup(g_app_info_get_display_name(G_APP_INFO(x))) : NULL; g_clear_object(&x); return n; }
static void fill(void) {
    char *f = th_data("notifiers"), *t = th_file(f), **l = g_strsplit(t, "\n", 0), *m = th_get("mutes", ""), *mm = g_strdup_printf(";%s", m); int n = 0; th_empty(who);
    for (int i = 0; l[i]; i++) { char *a = *l[i] ? called(l[i]) : NULL, *k = g_strdup_printf(";%s;", l[i]); if (a) { th_row(who, a, NULL, th_switch(!strstr(mm, k), mute, g_strdup(l[i]))); n++; } g_free(k); g_free(a); }
    if (!n) th_add(who, th_wrap(_("Programs show up here once they've had something to say."), "dim", 60), 0); gtk_widget_show_all(who); g_free(f); g_free(t); g_strfreev(l); g_free(m); g_free(mm);
}
static gboolean back(gpointer d) { (void)d; if (gtk_widget_get_mapped(quiet)) th_flip(quiet, th_num("quiet", 0)); return TRUE; }      // the panel has the same switch
void p_notify(GtkWidget *p) {
    static const char *const st[] = { "5", N_("5 seconds"), "10", N_("10 seconds"), "30", N_("30 seconds"), "0", N_("Until I close them"), NULL }; char *s = th_get("stay", "5");
    GtkWidget *c = th_card(p, NULL); th_row(c, _("Do not disturb"), _("Nothing pops up. It all waits in the list behind the clock"), quiet = th_switch(th_num("quiet", 0), hush, NULL)); th_row(c, _("They stay for"), NULL, th_combo(st, s, stay, NULL)); g_free(s);
    who = th_card(p, _("Programs")); fill(); g_timeout_add_seconds(1, back, NULL);
}
