// Storage: what fills the disk, what can go, and the sticks.
#include "set.h"

static GtkWidget *bar, *left, *rows, *sticks; static char *had; static int kept;
static void show(GtkWidget *w, gpointer d) { (void)w; char *q = g_shell_quote(d), *c = g_strdup_printf("xdg-open %s", q); th_run(c); g_free(c); g_free(q); }
static void see(void);
static void counted(int ok, char *t, gpointer l) { char *s = g_format_size(g_ascii_strtoull(ok ? t : "0", NULL, 10) * 1024); gtk_label_set_text(l, s); g_free(s); g_object_unref(l); }
static GtkWidget *count(const char *cmd) { GtkWidget *l = th_label("", "mono"); th_do(NULL, counted, g_object_ref(l), "nice", "/bin/sh", "-c", cmd, NULL); return l; }
static void done(int ok, char *o, gpointer b) { (void)ok; (void)o; if (b) { gtk_widget_set_sensitive(b, TRUE); g_object_unref(b); } see(); }
// gvfs goes by names from its last look, and a second "a.txt" slips through. So sweep after it, then let it look again
#define EMPTY "gio trash --empty; cd ~/.local/share/Trash && find files info expunged -mindepth 1 -delete; gio list trash:///"
static void trash(GtkWidget *w, gpointer d) { (void)d; if (!th_ask(win, _("Empty the trash?"), _("What's in it is gone for good."), _("Empty"))) return; gtk_widget_set_sensitive(w, FALSE); th_do(NULL, done, g_object_ref(w), "sh", "-c", "{ " EMPTY "; } > /dev/null 2>&1; true", NULL); }
static void clean(GtkWidget *w, gpointer d) { (void)d; gtk_widget_set_sensitive(w, FALSE); th_do(NULL, done, g_object_ref(w), "/bin/sh", "-c", "find ~/.cache -mindepth 1 -maxdepth 1 -exec rm -rf {} +; exec sudo -n /usr/lib/thunder/admin clean", NULL); }
static void line(const char *name, const char *sub, const char *cmd, const char *act, void (*f)(GtkWidget *, gpointer), gpointer d) { GtkWidget *h = th_box(0, 14, 0); th_add(h, count(cmd), 0); if (act) th_add(h, th_button(act, NULL, f, d), 0); th_row(rows, name, sub, h); }
// The USB edition keeps everything in one place, and only the kernel knows how full that is
static int kept_(guint64 *all, guint64 *fr) { char *k = th_kern("keep"), *s = k ? th_val(k, "state") : NULL, *u = k ? th_val(k, "used") : NULL, *r = k ? th_val(k, "room") : NULL; int ok = s && !strcmp(s, "on") && u && r; if (ok) { guint64 b = g_ascii_strtoull(u, NULL, 10); *all = g_ascii_strtoull(r, NULL, 10); *fr = *all > b ? *all - b : 0; } g_free(k); g_free(s); g_free(u); g_free(r); return ok; }
static void see(void) {
    GFile *f = g_file_new_for_path(g_get_home_dir()); GFileInfo *i = g_file_query_filesystem_info(f, "filesystem::size,filesystem::free", NULL, NULL); g_object_unref(f);
    if (i) { guint64 all = g_file_info_get_attribute_uint64(i, "filesystem::size"), fr = g_file_info_get_attribute_uint64(i, "filesystem::free"); kept_(&all, &fr); char *a = g_format_size(all), *b = g_format_size(fr), *s = g_strdup_printf(_("%s free of %s"), b, a); gtk_label_set_text(GTK_LABEL(left), s); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), all ? 1 - (double)fr / (double)all : 0); g_free(a); g_free(b); g_free(s); g_object_unref(i); }
    th_empty(rows); line(_("Your files"), NULL, "du -skx --exclude=.local/share/Trash --exclude=.cache ~ 2>/dev/null | cut -f1", _("Open"), show, (gpointer)g_get_home_dir());
    line(_("Programs"), _("With ThunderOS itself"), th_usb() ? "du -skxc /usr /boot /home/.thunder 2>/dev/null | tail -1 | cut -f1" : "du -skxc /usr /opt /var/lib/flatpak /boot 2>/dev/null | tail -1 | cut -f1", NULL, NULL, NULL);
    line(_("Trash"), NULL, "cd ~/.local/share/Trash/files 2>/dev/null && ls -A | tr '\\n' '\\0' | du -skxc --files0-from=- 2>/dev/null | tail -1 | cut -f1", _("Empty"), trash, NULL);
    line(_("Leftovers"), _("Downloads and pictures that programs keep around to be quicker"), "du -skxc ~/.cache /var/cache/apt/archives /var/cache/thunder 2>/dev/null | tail -1 | cut -f1", _("Clean up"), clean, NULL); gtk_widget_show_all(rows);
}
static void outed(int ok, char *o, gpointer name) { if (!ok) th_say(win, !strcmp(o, "busy") ? _("Something still has files open on it. Close them and try again.") : _("That didn't work.")); else { char *s = g_strdup_printf(_("%s can be pulled out now."), (char *)name); th_say(win, s); g_free(s); } g_free(name); g_clear_pointer(&had, g_free); }
static void out(GtkWidget *w, gpointer d) { gtk_widget_set_sensitive(w, FALSE); th_admin(NULL, outed, g_strdup(g_object_get_data(G_OBJECT(w), "name")), "eject", d, NULL); }
static gboolean plugs(gpointer d) {
    (void)d; if (kept && !gtk_widget_get_mapped(sticks)) return TRUE; char *t = th_kern("eject"); if (!t) t = g_strdup(""); if (had && !strcmp(had, t)) { g_free(t); return TRUE; } kept = 1; g_free(had); had = t; th_empty(sticks); char **l = g_strsplit(t, "\n", 0); int n = 0;
    for (int i = 0; l[i]; i++) {
        char *e = strchr(l[i], '='), **f = e ? g_strsplit(e + 1, "|", 3) : NULL; if (!e) continue; *e = 0; if (g_strv_length(f) < 2) { g_strfreev(f); continue; } char *s, *k = th_stick(f, &s); GtkWidget *h = th_box(0, 8, 0), *b;
        if (f[2] && *f[2]) th_add(h, th_button(_("Open"), NULL, show, g_strdup(f[2])), 0); b = th_add(h, th_button(_("Eject"), NULL, out, g_strdup(l[i])), 0); g_object_set_data_full(G_OBJECT(b), "name", k, g_free); th_row(sticks, k, s, h); n++; g_free(s); g_strfreev(f);
    }
    g_strfreev(l); if (!n) th_add(sticks, th_label(_("None right now"), "dim"), 0); gtk_widget_show_all(sticks); return TRUE;
}
void p_storage(GtkWidget *p) {
    GtkWidget *c = th_card(p, NULL); left = th_add(c, th_label("", NULL), 0); bar = th_add(c, gtk_progress_bar_new(), 0); rows = th_card(p, th_usb() ? _("What's on this stick") : _("What's on the disk")); see(); char *k = th_kern("eject"); if (k) { sticks = th_card(p, _("USB sticks")); plugs(NULL); g_timeout_add_seconds(1, plugs, NULL); } g_free(k);
}
