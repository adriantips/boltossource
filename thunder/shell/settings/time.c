// Language and time.
#include "set.h"

static GtkWidget *say, *hand, *when, *lamp;
static void tongue(const char *id, gpointer d) { (void)d; if (strcmp(id, th_lang())) { th_setlang(id); gtk_widget_show(say); th_run("thunder-shell reload"); } }
static void ampm(int on, gpointer d) { (void)d; th_set("clock24", on ? "1" : "0"); th_run("thunder-shell reload"); }

static void there(int ok, char *o, gpointer d) { (void)o; (void)d; if (ok) th_run("thunder-shell reload"); }      // the panel has a clock too
static void moved(const char *z, gpointer d) { (void)d; th_admin(NULL, there, NULL, "timezone", z, NULL); }
static int isauto(int *local) { char *t = th_file("/etc/thunder/clock"); int r = !g_str_has_prefix(t, "manual"); if (local) *local = strstr(t, "rtc=local") != NULL; g_free(t); return r; }
static void clockw(void) { int a = gtk_switch_get_active(GTK_SWITCH(lamp)); th_admin(NULL, NULL, NULL, "clock", a ? "auto" : "manual", gtk_switch_get_active(GTK_SWITCH(g_object_get_data(G_OBJECT(lamp), "rtc"))) ? "local" : "utc", NULL); gtk_widget_set_sensitive(hand, !a); }
static void flip(int on, gpointer d) { (void)on; (void)d; clockw(); }
static void told(int ok, char *o, gpointer d) { (void)o; (void)d; th_class(when, "err", !ok); if (ok) th_run("thunder-shell reload"); }
static void setdate(GtkWidget *w, gpointer d) { (void)w; (void)d; th_admin(NULL, told, NULL, "clock", "set", gtk_entry_get_text(GTK_ENTRY(when)), NULL); }
static gboolean tick(gpointer d) { (void)d; if (!gtk_widget_get_mapped(when) || gtk_widget_has_focus(when)) return TRUE; GDateTime *t = g_date_time_new_now_local(); char *s = g_date_time_format(t, "%Y-%m-%d %H:%M"); if (strcmp(gtk_entry_get_text(GTK_ENTRY(when)), s)) gtk_entry_set_text(GTK_ENTRY(when), s); g_free(s); g_date_time_unref(t); return TRUE; }
void p_time(GtkWidget *p) {
    GtkWidget *c = th_card(p, NULL), *h; th_row(c, _("Language"), _("For ThunderOS and the programs that speak it"), th_combo(th_langs, th_lang(), tongue, NULL)); say = th_add(c, th_wrap(_("Programs that are open keep the old one until you start them again."), "dim", 60), 0); gtk_widget_set_no_show_all(say, TRUE);
    c = th_card(p, _("Clock")); char *z = th_out("readlink /etc/localtime | sed 's|.*/zoneinfo/||'"); th_row(c, _("Time zone"), _("Type a big city near you"), only(p, th_zone(*z ? z : "UTC", moved, NULL))); g_free(z);
    th_row(c, _("24-hour clock"), NULL, th_switch(th_24(), ampm, NULL)); int local, a = isauto(&local); GtkWidget *r = th_switch(local, flip, NULL); lamp = th_switch(a, flip, NULL); g_object_set_data(G_OBJECT(lamp), "rtc", r); th_row(c, _("Set the clock by itself"), _("From the internet"), only(p, lamp));
    h = hand = th_box(0, 8, 0); when = th_add(h, gtk_entry_new(), 0); gtk_entry_set_width_chars(GTK_ENTRY(when), 17); g_signal_connect(when, "activate", G_CALLBACK(setdate), NULL); th_add(h, th_button(_("Set"), NULL, setdate, NULL), 0); th_row(c, _("Date and time"), NULL, h); gtk_widget_set_sensitive(h, !a); only(p, h); th_row(c, _("Windows is on this computer too"), _("Keeps both from moving each other's clock"), only(p, r)); tick(NULL); g_timeout_add_seconds(1, tick, NULL);
}
