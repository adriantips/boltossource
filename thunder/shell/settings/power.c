// Power: when the screen goes dark, when it locks, and how hard the processor tries.
#include "set.h"

static GtkWidget *now, *mode;
static void when(const char *id, gpointer k) { th_set(k, id); th_run("thunder-shell reload"); }
static void speed(const char *id, gpointer d) { (void)d; th_admin(NULL, NULL, NULL, "power", id, NULL); }
static gboolean see(gpointer d) {
    (void)d; if (now && !gtk_widget_get_mapped(now)) return TRUE; char *t = th_kern("power"); if (!t) return FALSE; char *a = th_val(t, "now"), *b = th_val(t, "temp"), *m = th_val(t, "mode"); GString *s = g_string_new(NULL);
    if (a && atoi(a)) g_string_append_printf(s, "%.1f GHz", atoi(a) / 1000.); if (b && atoi(b)) g_string_append_printf(s, "%s%d °C", s->len ? ", " : "", atoi(b)); gtk_label_set_text(GTK_LABEL(now), s->str); if (m && mode) th_pick(mode, m);
    g_string_free(s, TRUE); g_free(a); g_free(b); g_free(m); g_free(t); return TRUE;
}
// What the PC should start next, just this once. Its list has everything it knows
static void set(int ok, char *o, gpointer d) { (void)o; (void)d; if (ok) th_run("thunder-shell restart"); else th_say(win, _("That didn't work.")); }
static void into(GtkWidget *w, gpointer id) { char *q = !strcmp(id, "setup") ? g_strdup(_("Restart into the PC's own settings?")) : g_strdup_printf(_("Restart into %s?"), (char *)g_object_get_data(G_OBJECT(w), "name")); if (th_ask(win, q, _("Just this once. After that it starts the way it always does."), _("Restart"))) th_admin(NULL, set, NULL, "next", id, NULL); g_free(q); }
static void other(GtkWidget *c, const char *name, const char *sub, const char *id) { GtkWidget *b = th_button(_("Restart"), NULL, into, g_strdup(id)); g_object_set_data_full(G_OBJECT(b), "name", g_strdup(name), g_free); th_row(c, name, sub, b); }
static void starts(GtkWidget *p) {
    char *t = th_kern("bootlist"); if (!t) return; GtkWidget *c = th_card(p, _("Start something else")); char **l = g_strsplit(t, "\n", 0); int win_ = 0;
    for (int i = 0; l[i]; i++) if (strlen(l[i]) > 5 && l[i][4] == '=' && strstr(l[i] + 5, "Windows") && !win_++) { char *id = g_strndup(l[i], 4); other(c, _("Windows"), NULL, id); g_free(id); }
    other(c, _("The PC's own settings"), _("Also called BIOS or UEFI. For the order it starts from, fans and the like"), "setup"); g_strfreev(l); g_free(t);
}
void p_power(GtkWidget *p) {
    static const char *const t[] = { "0", N_("Never"), "1", N_("After a minute"), "5", N_("After 5 minutes"), "10", N_("After 10 minutes"), "15", N_("After 15 minutes"), "30", N_("After half an hour"), "60", N_("After an hour"), NULL }, *const md[] = { "quiet", N_("Quiet"), "balanced", N_("Balanced"), "fast", N_("Fast"), NULL };
    char *a = th_get("dark", "10"), *b = th_get("lock", access("/etc/thunder/autologin", F_OK) && !th_live() ? "15" : "0"), *k = th_kern("power"); GtkWidget *c = th_card(p, NULL);
    th_row(c, _("Turn the screen dark"), _("When nobody touches anything. A film or a call keeps it on"), th_combo(t, a, when, "dark")); th_row(c, _("Lock the screen"), _("It asks for your password when you're back"), th_combo(t, b, when, "lock"));
    if (k) { c = th_card(p, _("Processor")); if (strstr(k, "mode=")) th_row(c, _("Speed"), _("Quiet stays cool, fast never slows down"), mode = th_combo(md, NULL, speed, NULL)); th_row(c, _("Right now"), NULL, now = th_label("", "mono")); see(NULL); g_timeout_add_seconds(2, see, NULL); }
    starts(p); g_free(a); g_free(b); g_free(k);
}
