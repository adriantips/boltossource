// The VPN. The tunnel is the kernel's, the files are the user's.
#include "set.h"

static GtkWidget *box, *say, *sw[32]; static int n; static char *name[32];
static void list(void);
static void done(int ok, char *out, gpointer d) { (void)d; list(); if (!ok) th_say(win, *out ? _(out) : _("That didn't work.")); }
static void see(void) {
    char *t = th_kern("vpn"); if (!t) return; char *st = th_val(t, "state"), *srv = th_val(t, "server"), *r = th_val(t, "rx"), *s = th_val(t, "tx"), *b;
    if (st && !strcmp(st, "on")) { char *in = g_format_size(g_ascii_strtoull(r ? r : "0", NULL, 10)), *out = g_format_size(g_ascii_strtoull(s ? s : "0", NULL, 10)); b = g_strdup_printf(_("Connected to %s. %s in, %s out"), srv ? srv : "", in, out); g_free(in); g_free(out); }
    else b = g_strdup(st && !strcmp(st, "waiting") ? _("Waiting for the server to answer") : n ? _("Not connected") : _("Add the WireGuard file your VPN gives you")); gtk_label_set_text(GTK_LABEL(say), b); g_free(b); g_free(st); g_free(srv); g_free(r); g_free(s); g_free(t);
}
static gboolean tick(gpointer d) { (void)d; if (gtk_widget_get_mapped(say)) see(); return TRUE; }
static void toggle(int on, gpointer d) { int i = GPOINTER_TO_INT(d); for (int k = 0; k < n; k++) if (k != i) th_flip(sw[k], 0); gtk_label_set_text(GTK_LABEL(say), on ? _("Connecting") : _("Disconnecting")); th_admin(NULL, done, NULL, "vpn", on ? "on" : "off", on ? name[i] : NULL, NULL); }
static void drop(GtkWidget *w, gpointer d) { (void)w; if (th_ask(win, _("Remove this VPN?"), _("You can add its file again later."), _("Remove"))) th_admin(NULL, done, NULL, "vpn", "remove", name[GPOINTER_TO_INT(d)], NULL); }
static void keep(int on, gpointer d) { (void)d; th_admin(NULL, done, NULL, "vpn", "lock", on ? "on" : "off", NULL); }
static void got(int ok, char *o, gpointer d) {
    (void)d; (void)ok; th_empty(box); for (int i = 0; i < n; i++) g_free(name[i]); n = 0; char **l = g_strsplit(o, "\n", 0); int kill = 0;
    for (int i = 0; l[i] && n < 32; i++) {
        if (!strcmp(l[i], "keep=1")) kill = 1; int on = g_str_has_prefix(l[i], "on "), has = g_str_has_prefix(l[i], "has "); if (!on && !has) continue; name[n] = g_strdup(l[i] + (on ? 3 : 4));
        GtkWidget *h = th_box(0, 10, 0); th_add(h, th_tool("user-trash-symbolic", _("Remove"), drop, GINT_TO_POINTER(n)), 0); th_add(h, sw[n] = th_switch(on, toggle, GINT_TO_POINTER(n)), 0); th_row(box, name[n], NULL, h); n++;
    }
    if (n) th_row(box, _("Kill switch"), _("If the VPN drops, nothing goes out until it's back"), th_switch(kill, keep, NULL));
    g_strfreev(l); gtk_widget_set_no_show_all(box, !n); if (n) gtk_widget_show_all(box); else gtk_widget_hide(box); see();
}
static void list(void) { th_admin(NULL, got, NULL, "vpn", "list", NULL); }
static void add(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *f = gtk_file_chooser_dialog_new(_("Choose a WireGuard file"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN, _("Cancel"), GTK_RESPONSE_CANCEL, _("Add"), GTK_RESPONSE_ACCEPT, NULL); GtkFileFilter *x = gtk_file_filter_new(); gtk_file_filter_add_pattern(x, "*.conf"); gtk_file_filter_set_name(x, _("WireGuard files")); gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(f), x);
    const char *dl = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); if (dl) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(f), dl);
    if (gtk_dialog_run(GTK_DIALOG(f)) == GTK_RESPONSE_ACCEPT) {
        char *p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(f)), *t = NULL, *b = g_path_get_basename(p), *e = strrchr(b, '.'); gsize l; if (e) *e = 0; for (char *q = b; *q; q++) if (!g_ascii_isalnum(*q) && !strchr(" ._+#-", *q)) *q = '-';
        if (strlen(b) > 40) b[40] = 0;
        if (g_file_get_contents(p, &t, &l, NULL) && l < 20000) th_admin(t, done, NULL, "vpn", "import", b, NULL); else th_say(win, _("That file can't be read.")); g_free(t); g_free(b); g_free(p);
    }
    gtk_widget_destroy(f);
}
static void proton(GtkWidget *w, gpointer d) { (void)w; (void)d; th_run("xdg-open https://account.proton.me/u/0/vpn/WireGuard"); }
void vpncard(GtkWidget *p) {
    if (!th_boss()) return;
    GtkWidget *c = th_card(p, _("VPN")), *h = th_box(0, 8, 0); box = th_add(c, th_box(1, 14, 0), 0); say = th_add(c, th_wrap("", "dim", 60), 0);
    th_add(h, th_button(_("Add a WireGuard file"), NULL, add, NULL), 0); th_add(h, th_button(_("Get one from Proton"), "flat", proton, NULL), 0); th_add(c, h, 0); list(); g_timeout_add_seconds(2, tick, NULL);
}
