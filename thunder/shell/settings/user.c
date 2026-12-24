// Users: you, your password, and everybody else.
#include "set.h"
#include <pwd.h>

static GtkWidget *secret(void) { GtkWidget *e = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(e), FALSE); gtk_entry_set_width_chars(GTK_ENTRY(e), 22); return e; }
static const char *text(GtkWidget *e) { return e ? gtk_entry_get_text(GTK_ENTRY(e)) : ""; }
static GtkWidget *np[3], *pb, *pc, *self; static void pwcard(void);
static void changed(int ok, char *o, gpointer d) {
    int old = !!strstr(o, "uthentication"); gtk_widget_set_sensitive(pb, TRUE); if (ok && d) { pwcard(); if (self) th_flip(self, !access("/etc/thunder/autologin", F_OK)); }        // the first one ever
    th_say(win, ok ? d && !th_live() ? _("From now on this computer asks for it.") : _("Password changed.") : old ? _("The current password isn't right.") : strstr(o, "short") || strstr(o, "longer") ? _("That password is too short.") : strstr(o, "simple") || strstr(o, "similar") || strstr(o, "palindrome") ? _("That password is too simple.") : _("The password wasn't changed."));
    for (int i = 0; i < 3; i++) if (np[i] && (ok || (i == 2) == old)) gtk_entry_set_text(GTK_ENTRY(np[i]), "");      // what was right may stay
    if (!ok) gtk_widget_grab_focus(np[old ? 2 : 0]);
}
static void setpw(GtkWidget *w, gpointer d) {
    (void)w; (void)d; const char *a = text(np[0]), *b = text(np[1]), *o = text(np[2]); if (!gtk_widget_get_sensitive(pb)) return; if (!*a) { th_say(win, _("Type a password first.")); return; } if (strcmp(a, b)) { th_say(win, _("The two passwords don't match.")); return; }
    char *in = g_strdup_printf("%s\n%s\n%s\n", o, a, a); th_do(in, changed, GINT_TO_POINTER(!np[2]), "/usr/lib/thunder/password", NULL);      // the saved sign-ins are locked with the old one, so they move along
    memset(in, 0, strlen(in)); g_free(in); gtk_widget_set_sensitive(pb, FALSE);
}
// Without a password there's no old one to ask for
static void pwcard(void) {
    int none = th_bare(); th_empty(pc); np[2] = NULL; if (none) th_add(pc, th_wrap(_("There's none yet, so whoever starts this computer is in."), "dim", 60), 0); else th_row(pc, _("Current password"), NULL, np[2] = secret());
    th_row(pc, _("New password"), NULL, np[0] = secret()); th_row(pc, _("Again"), NULL, np[1] = secret()); pb = th_add(pc, th_button(none ? _("Set password") : _("Change"), "main", setpw, NULL), 0); gtk_widget_set_halign(pb, GTK_ALIGN_END); g_signal_connect(np[1], "activate", G_CALLBACK(setpw), NULL); gtk_widget_show_all(pc);
}
static void setauto(int on, gpointer d) { (void)d; th_admin(NULL, NULL, NULL, "autologin", on ? "on" : "off", NULL); if (on) th_run("thunder-secrets open"); }
static void named(GtkWidget *e, gpointer d) { (void)d; th_admin(NULL, NULL, NULL, "people", "name", text(e), NULL); }
static gboolean namedf(GtkWidget *e, GdkEvent *v, gpointer d) { (void)v; named(e, d); return FALSE; }

// ---- the others
static GtkWidget *all, *form, *fn, *fu, *fp;
static void ask(void);
static void did(int ok, char *o, gpointer b) {
    if (b) gtk_widget_set_sensitive(form, TRUE); if (b && ok) { gtk_entry_set_text(GTK_ENTRY(fn), ""); gtk_entry_set_text(GTK_ENTRY(fp), ""); gtk_widget_hide(form); gtk_widget_show(b); }
    if (!ok) th_say(win, !strcmp(o, "taken") ? _("That name is taken, or has something in it that doesn't work. Small letters and numbers do.") : _("That didn't work.")); if (b && !ok) gtk_widget_grab_focus(fu); ask();
}
static void drop(GtkWidget *w, gpointer u) { (void)w; struct passwd *p = getpwnam(u); char *q = g_strdup_printf(_("Remove %s?"), p && *p->pw_gecos ? p->pw_gecos : (char *)u); if (th_ask(win, q, _("Everything in their folder is deleted too, and it doesn't come back."), _("Remove"))) th_admin(NULL, did, NULL, "people", "drop", u, NULL); g_free(q); }
static void boss(int on, gpointer u) { th_admin(NULL, did, NULL, "people", "boss", u, on ? "on" : "off", NULL); }
static void got(int ok, char *o, gpointer d) {
    (void)ok; (void)d; th_empty(all); char **l = g_strsplit(o, "\n", 0); int n = 0;
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", 3); if (g_strv_length(f) == 3 && strcmp(f[0], g_get_user_name())) { GtkWidget *h = th_box(0, 10, 0); th_add(h, th_label(_("May change the system"), "dim"), 0); th_add(h, th_switch(f[1][0] == '1', boss, g_strdup(f[0])), 0); th_add(h, th_tool("user-trash-symbolic", _("Remove"), drop, g_strdup(f[0])), 0); th_row(all, *f[2] ? f[2] : f[0], *f[2] ? f[0] : NULL, h); n++; } g_strfreev(f); }
    g_strfreev(l); if (!n) th_add(all, th_label(_("Nobody else uses this computer."), "dim"), 0); gtk_widget_show_all(all);
}
static void ask(void) { th_admin(NULL, got, NULL, "people", "list", NULL); }
static void login(GtkEntry *e, gpointer d) { (void)e; (void)d; char *n = th_login(text(fn)); gtk_entry_set_text(GTK_ENTRY(fu), n); g_free(n); }
// the form opens at the very bottom of the page, so go and look at it
static gboolean down(gpointer d) { (void)d; GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(form, GTK_TYPE_SCROLLED_WINDOW))); gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a)); return FALSE; }
static void open_(GtkWidget *w, gpointer d) { (void)d; gtk_widget_hide(w); gtk_widget_set_no_show_all(form, FALSE); gtk_widget_show_all(form); gtk_widget_grab_focus(fn); g_timeout_add(60, down, NULL); }
static void add(GtkWidget *w, gpointer b) { (void)w; if (!gtk_widget_get_sensitive(form)) return; if (!*text(fu) || !*text(fp)) { th_say(win, _("A name and a password, please.")); return; } char *in = g_strdup_printf("%s\n%s\n", text(fn), text(fp)); th_admin(in, did, b, "people", "add", text(fu), NULL); memset(in, 0, strlen(in)); g_free(in); gtk_widget_set_sensitive(form, FALSE); }
void p_user(GtkWidget *p) {
    GtkWidget *c = th_card(p, NULL), *e = gtk_entry_new(), *b; const char *rn = g_get_real_name(); gtk_entry_set_text(GTK_ENTRY(e), strcmp(rn, "Unknown") ? rn : ""); gtk_entry_set_width_chars(GTK_ENTRY(e), 22); g_signal_connect(e, "activate", G_CALLBACK(named), NULL); g_signal_connect(e, "focus-out-event", G_CALLBACK(namedf), NULL); th_row(c, _("Your name"), g_get_user_name(), e);
    if (!th_live() && th_boss()) th_row(c, _("Sign in automatically"), _("No password when the computer starts. Saved sign-ins are less safe that way"), self = th_switch(!access("/etc/thunder/autologin", F_OK), setauto, NULL));
    pc = th_add(th_card(p, _("Password")), th_box(1, 14, 0), 0); pwcard(); if (th_live() || !th_boss()) return;
    c = th_card(p, _("Other people")); all = th_add(c, th_box(1, 14, 0), 0); ask(); b = th_add(c, th_button(_("Add somebody"), NULL, open_, NULL), 0); gtk_widget_set_halign(b, GTK_ALIGN_START); form = th_add(c, th_box(1, 14, 0), 0); gtk_widget_set_no_show_all(form, TRUE);
    fn = gtk_entry_new(); fu = gtk_entry_new(); fp = secret(); gtk_entry_set_width_chars(GTK_ENTRY(fn), 22); gtk_entry_set_width_chars(GTK_ENTRY(fu), 22); g_signal_connect(fn, "changed", G_CALLBACK(login), NULL); th_row(form, _("Name"), NULL, fn); th_row(form, _("Name to sign in with"), NULL, fu); th_row(form, _("Password"), NULL, fp); GtkWidget *f[] = { fn, fu, fp }; for (int i = 0; i < 3; i++) g_signal_connect(f[i], "activate", G_CALLBACK(add), b); e = th_add(form, th_button(_("Add"), "main", add, b), 0); gtk_widget_set_halign(e, GTK_ALIGN_END);
}
