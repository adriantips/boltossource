// Updates: ThunderOS itself, and everything that came from Apps.
#include "set.h"

static GtkWidget *head, *say, *notes, *bar, *look_, *get, *apps, *abar, *asay, *aget, *prev; static int state, stick;     // 0 nothing known, 1 there's one, 2 waiting for a restart. stick: a new one gets written on it, like the first
static void see(void); static void checked(int ok, char *t, gpointer d);
static void check(GtkWidget *w, gpointer d) { (void)w; (void)d; gtk_widget_set_sensitive(look_, FALSE); if (!state) gtk_label_set_text(GTK_LABEL(say), _("Looking")); gtk_widget_show(say); if (!gtk_widget_get_visible(aget)) gtk_label_set_text(GTK_LABEL(asay), _("Looking")); th_do(NULL, checked, NULL, "thunder", "update", "--look", NULL); }
static void checked(int ok, char *t, gpointer d) {
    static int once; int soon = d && !once && th_num("lookout", 1); gtk_widget_set_sensitive(look_, TRUE); char *now = th_val(t, "now"), *new = th_val(t, "new"), *size = th_val(t, "size"), *n = th_val(t, "programs"), *why = th_val(t, "why"), *ready = th_val(t, "ready"), *bad = th_val(t, "bad"), *s, *f = strstr(t, "\nnotes=\n"); if (ready && g_strcmp0(ready, new)) f = NULL; state = ready ? 2 : new ? 1 : 0;
    if (ready) s = g_strdup_printf(_("ThunderOS %s is ready. It takes over at the next start."), ready); else if (!ok || why) s = g_strdup(why ? _(why) : _("The update server didn't answer.")); else if (new && bad) s = g_strdup_printf(_("ThunderOS %s didn't start on this computer last time, so it went back to this one. You can try it again."), new); else if (new) { char *z = g_format_size(size ? g_ascii_strtoull(size, NULL, 10) : 0); s = stick ? g_strdup_printf(_("ThunderOS %s is out. On another computer, write it to this stick the way you did the first time. Your files, settings and most programs stay."), new) : g_strdup_printf(_("ThunderOS %s is out. It's a download of %s."), new, z); g_free(z); } else s = g_strdup(soon ? _("Looking") : d ? "" : _("This is the newest version."));
    gtk_label_set_text(GTK_LABEL(say), s); gtk_widget_set_visible(say, *s); g_free(s); gtk_label_set_text(GTK_LABEL(notes), f && new ? f + 8 : ""); gtk_widget_set_visible(notes, f && new); gtk_button_set_label(GTK_BUTTON(get), ready ? _("Restart") : stick ? _("Open the website") : _("Update")); gtk_widget_set_visible(get, state > 0); gtk_widget_set_visible(look_, state != 2); if (prev) gtk_widget_set_visible(prev, state != 2);
    int k = n ? atoi(n) : -1; s = k > 0 ? g_strdup_printf(ngettext("%d program has a newer version.", "%d programs have a newer version.", k), k) : g_strdup(k ? soon ? _("Looking") : _("Look now to find out.") : _("All of them are up to date.")); gtk_label_set_text(GTK_LABEL(asay), s); g_free(s); gtk_widget_set_visible(aget, k > 0);
    g_free(now); g_free(new); g_free(size); g_free(n); g_free(why); g_free(ready); g_free(bad);
    if (soon) { once = 1; check(NULL, NULL); }
}
static void done(int ok, const char *last, gpointer d) { (void)d; gtk_widget_hide(bar); gtk_widget_set_sensitive(get, TRUE); if (ok) see(); else { gtk_label_set_text(GTK_LABEL(say), *last ? _(last) : _("That didn't work.")); } }
static void go(GtkWidget *w, gpointer d) { (void)w; (void)d; if (state == 2) { th_run("thunder-shell restart"); return; } if (stick) { th_run("xdg-open https://boltos.dev/thunder/"); return; } static const char *const v[] = { "thunder", "update", "--system", "--raw", NULL }; gtk_widget_set_sensitive(get, FALSE); gtk_widget_show(bar); th_job(v, bar, say, done, NULL); }
static void adone(int ok, const char *last, gpointer d) { (void)d; gtk_widget_hide(abar); gtk_widget_set_sensitive(aget, TRUE); gtk_label_set_text(GTK_LABEL(asay), ok ? _("All of them are up to date.") : *last ? _(last) : _("That didn't work.")); gtk_widget_set_visible(aget, !ok); }
static void ago(GtkWidget *w, gpointer d) { (void)w; (void)d; static const char *const v[] = { "thunder", "update", "--programs", "--raw", NULL }; gtk_widget_set_sensitive(aget, FALSE); gtk_widget_show(abar); th_job(v, abar, asay, adone, NULL); }
static void self(int on, gpointer d) { (void)d; th_set("lookout", on ? "1" : "0"); }
static void undone(int ok, char *o, gpointer d) { (void)d; if (ok) see(); else th_say(win, *o ? _(o) : _("That didn't work.")); }
static void undo(GtkWidget *w, gpointer d) { (void)w; (void)d; if (th_ask(win, _("Go back to the version before?"), _("Your files and programs stay as they are. It happens at the next start."), _("Go back"))) th_do(NULL, undone, NULL, "thunder", "update", "--undo", NULL); }
static void see(void) { th_do(NULL, checked, (gpointer)1, "thunder", "update", "--look", "--quick", NULL); }
// The stick got a new system, and some programs were on the old one
static GtkWidget *lost, *lsay, *lbar, *lask;
static GtkWidget *part(GtkWidget *p, const char *t, GtkWidget **c) { GtkWidget *b = th_add(p, th_box(1, gtk_box_get_spacing(GTK_BOX(p)), 0), 0); *c = th_card(b, t); return b; }      // a card that comes and goes together with its title
static void llist(int ok, char *o, gpointer d) { (void)ok; (void)d; g_strstrip(o); gtk_widget_set_visible(lost, *o != 0); if (*o) gtk_label_set_text(GTK_LABEL(lsay), o); }
static void lnow(void) { th_do(NULL, llist, NULL, "thunder", "missing", NULL); }
static void lno(int ok, char *o, gpointer d) { (void)ok; (void)o; (void)d; lnow(); }
static void ldone(int ok, const char *last, gpointer d) { (void)d; gtk_widget_hide(lbar); gtk_label_set_text(GTK_LABEL(lsay), ok ? _("All of it is back.") : *last ? _(last) : _("That didn't work.")); gtk_widget_set_visible(lask, !ok); gtk_widget_set_sensitive(lask, TRUE); }
static void lget(GtkWidget *w, gpointer d) { (void)w; (void)d; static const char *const v[] = { "thunder", "missing", "get", "--raw", NULL }; gtk_widget_set_sensitive(lask, FALSE); gtk_widget_show(lbar); th_job(v, lbar, lsay, ldone, NULL); }
static void lnot(GtkWidget *w, gpointer d) { (void)w; (void)d; th_do(NULL, lno, NULL, "thunder", "missing", "no", NULL); }
static void missing(GtkWidget *p) {
    GtkWidget *c; lost = part(p, _("From before the new system"), &c); lsay = th_add(c, th_wrap("", "dim", 60), 0); lbar = th_add(c, gtk_progress_bar_new(), 0); lask = th_add(c, th_box(0, 8, 0), 0); th_add(lask, th_button(_("Install again"), "main", lget, NULL), 0); th_add(lask, th_button(_("Not needed"), NULL, lnot, NULL), 0);
    gtk_widget_show_all(lost); gtk_widget_hide(lbar); gtk_widget_hide(lost); gtk_widget_set_no_show_all(lost, TRUE); lnow();
}
void p_updates(GtkWidget *p) {
    stick = th_usb();
    GtkWidget *c = th_card(p, NULL), *h = th_box(0, 8, 0), *v = th_box(0, 14, 0); char *os = th_file("/etc/os-release"), *n = th_val(os, "VERSION_ID"), *s; if (n) g_strdelimit(n, "\"", ' '); s = g_strdup_printf("ThunderOS %s", n ? g_strstrip(n) : ""); head = th_label(s, "h2"); g_free(s); g_free(n); g_free(os);
    th_add(v, th_mark(34, "#f2b63c"), 0); th_add(v, head, 1); th_add(c, v, 0); say = th_add(c, th_wrap(_("Looking"), "dim", 60), 0); if (!th_boss()) { gtk_label_set_text(GTK_LABEL(say), _("People who may change the system take care of updates.")); return; } notes = th_add(c, th_wrap("", NULL, 60), 0); bar = th_add(c, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(bar, TRUE); gtk_widget_set_no_show_all(notes, TRUE);
    get = th_add(h, th_button(_("Update"), "main", go, NULL), 0); gtk_widget_set_no_show_all(get, TRUE); look_ = th_add(h, th_button(_("Look now"), NULL, check, NULL), 0); th_add(c, h, 0); th_row(c, _("Look once a day"), _("It only tells you. Nothing gets installed by itself"), th_switch(th_num("lookout", 1), self, NULL));
    if (stick) missing(p);
    c = th_card(p, _("Programs")); apps = th_add(c, th_box(0, 14, 0), 0); asay = th_add(apps, th_wrap(_("Looking"), "dim", 48), 1); aget = th_end(apps, th_button(_("Update everything"), NULL, ago, NULL)); gtk_widget_set_no_show_all(aget, TRUE); abar = th_add(c, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(abar, TRUE);
    if (!access("/var/lib/thunder/previous/version", R_OK)) { char *o = th_file("/var/lib/thunder/previous/version"), *t = g_strdup_printf("ThunderOS %s", g_strstrip(o)); prev = part(p, _("The version before"), &c); th_row(c, t, _("Still here, in case this one gives you trouble"), th_button(_("Go back"), NULL, undo, NULL)); g_free(t); g_free(o); }
    see();
}
