// Printers. The programs for it aren't part of ThunderOS, they come when somebody wants to print.
#include "set.h"

static GtkWidget *page, *mine, *near, *say, *bar, *btn; static int looking; static guint tick; static char *was;
static void full(void), ask(void), list(void);
static void got(int ok, const char *last, gpointer d) { (void)d; gtk_widget_hide(bar); gtk_widget_set_sensitive(btn, TRUE); if (ok) { th_empty(page); th_add(page, th_label(_("Printers"), "h1"), 0); full(); gtk_widget_show_all(page); } else gtk_label_set_text(GTK_LABEL(say), *last ? _(last) : _("That didn't work.")); }
static void get(GtkWidget *w, gpointer d) { (void)w; (void)d; static const char *const v[] = { "thunder", "install", "printing", "--raw", NULL }; gtk_widget_set_sensitive(btn, FALSE); gtk_widget_show(bar); gtk_widget_show(say); th_job(v, bar, say, got, NULL); }
static void did(int ok, char *o, gpointer d) { (void)d; if (!ok) th_say(win, *o ? _(o) : _("That didn't work.")); ask(); }
static void drop(GtkWidget *w, gpointer n) { (void)w; if (th_ask(win, _("Remove this printer?"), NULL, _("Remove"))) th_admin(NULL, did, NULL, "print", "drop", n, NULL); }
static void sent(int ok, char *o, gpointer d) { (void)d; if (!ok) th_say(win, *o ? _(o) : _("That didn't work.")); list(); }
static void test(GtkWidget *w, gpointer n) { gtk_widget_set_sensitive(w, FALSE); g_clear_pointer(&was, g_free); th_do(NULL, sent, NULL, "lp", "-d", (char *)n, "/usr/share/thunder/testpage.pdf", NULL); }
static void stop(GtkWidget *w, gpointer n) { gtk_widget_set_sensitive(w, FALSE); g_clear_pointer(&was, g_free); if (th_boss()) th_admin(NULL, sent, NULL, "print", "cancel", n, NULL); else th_do(NULL, sent, NULL, "/bin/sh", "-c", "cancel $(lpstat -u \"$(id -un)\" | sed -n \"s/^\\($0-[0-9]*\\) .*/\\1/p\")", (char *)n, NULL); }
static void first(GtkWidget *w, gpointer n) { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w))) th_admin(NULL, NULL, NULL, "print", "first", n, NULL); }
static void add(GtkWidget *w, gpointer u) { gtk_widget_set_sensitive(w, FALSE); gtk_button_set_label(GTK_BUTTON(w), _("Adding")); th_admin(NULL, did, NULL, "print", "add", u, g_object_get_data(G_OBJECT(w), "name"), NULL); }
// mine: name, 1 if it's the first choice, what it's doing, how many you can cancel. near: address, name
static gboolean tock(gpointer d) { (void)d; if (!gtk_widget_get_mapped(page)) return TRUE; tick = 0; list(); return FALSE; }
static void listed(int ok, char *t, gpointer d) {
    (void)d; (void)ok; char **l = g_strsplit(t, "\n", 0), **f; GtkWidget *g = NULL; int n = 0, busy = 0;
    for (int i = 0; l[i]; i++) { f = g_strsplit(l[i], "\t", 4); if (g_strv_length(f) == 4) { n++; busy += atoi(f[3]) || !strcmp(f[2], "Printing"); } g_strfreev(f); }
    if (busy && !tick) tick = g_timeout_add_seconds(3, tock, NULL);
    if (was && !strcmp(was, t)) { g_strfreev(l); return; }
    g_free(was); was = g_strdup(t); th_empty(mine);
    for (int i = 0; l[i]; i++) {
        f = g_strsplit(l[i], "\t", 4); if (g_strv_length(f) != 4) { g_strfreev(f); continue; } GtkWidget *h = th_box(0, 8, 0);
        if (n > 1 && th_boss()) { g = gtk_radio_button_new_from_widget(g ? GTK_RADIO_BUTTON(g) : NULL); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g), f[1][0] == '1'); g_signal_connect(g, "toggled", G_CALLBACK(first), g_strdup(f[0])); gtk_widget_set_tooltip_text(g, _("Use this one unless I say otherwise")); th_add(h, g, 0); }
        th_add(h, atoi(f[3]) ? th_button(_("Cancel"), NULL, stop, g_strdup(f[0])) : th_button(_("Test page"), NULL, test, g_strdup(f[0])), 0); if (th_boss()) th_add(h, th_tool("user-trash-symbolic", _("Remove"), drop, g_strdup(f[0])), 0);
        char *nm = g_strdup(f[0]); g_strdelimit(nm, "_", ' '); th_row(mine, nm, _(f[2]), h); g_free(nm); g_strfreev(f);
    }
    g_strfreev(l); if (!n) th_add(mine, th_label(_("None yet"), "dim"), 0); gtk_widget_show_all(mine);
}
static void found(int ok, char *t, gpointer d) {
    (void)d; (void)ok; looking = 0; char **l = g_strsplit(t, "\n", 0); int n = 0; th_empty(near);
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", 2); if (g_strv_length(f) == 2) { GtkWidget *b = th_button(_("Add"), NULL, add, g_strdup(f[0])); g_object_set_data_full(G_OBJECT(b), "name", g_strdup(f[1]), g_free); th_row(near, f[1], NULL, b); n++; } g_strfreev(f); }
    g_strfreev(l); if (!n) th_add(near, th_wrap(_("Nothing found. The printer has to be on, and on the same network as this computer."), "dim", 60), 0); gtk_widget_show_all(near);
}
static void look(GtkWidget *w, gpointer d) { (void)w; (void)d; if (looking) return; looking = 1; th_empty(near); th_add(near, th_label(_("Looking for printers"), "dim"), 0); gtk_widget_show_all(near); th_admin(NULL, found, NULL, "print", "find", NULL); }
static void list(void) { th_admin(NULL, listed, NULL, "print", "list", NULL); }
static void ask(void) { list(); if (near) look(NULL, NULL); }
static void again(GtkWidget *w, gpointer d) { (void)w; (void)d; ask(); }
static void full(void) { g_clear_pointer(&was, g_free); mine = th_card(page, NULL); if (!th_boss()) { ask(); return; } near = th_card(page, _("Nearby")); GtkWidget *b = th_add(page, th_button(_("Look again"), NULL, again, NULL), 0); gtk_widget_set_halign(b, GTK_ALIGN_START); ask(); }
void p_print(GtkWidget *p) {
    page = p; if (!access("/usr/sbin/cupsd", X_OK)) { full(); return; } GtkWidget *c = th_card(p, NULL), *h = th_box(0, 14, 0); th_row(c, _("Printing isn't installed yet"), _("Most printers from the last ten years work, as long as they're on your network. Ones on a USB cable don't yet"), NULL);
    say = th_add(c, th_wrap("", "dim", 60), 0); bar = th_add(c, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(bar, TRUE); gtk_widget_set_no_show_all(say, TRUE); btn = th_add(h, th_button(_("Get it"), "main", get, NULL), 0); if (th_boss()) th_add(c, h, 0); else th_add(c, th_wrap(_("Only somebody who may change the system can do that."), "dim", 60), 0);
}
