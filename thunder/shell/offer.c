// "That needs a part you don't have yet. Get it?" thunder-offer APP [COMMAND..] gets the app and carries on with the command.
#include "th.h"

static const struct { const char *id, *title, *text; } why[] = {
    { "wine", N_("This is a program for Windows"), N_("Wine can run many of those here. It isn't installed yet.") },
    { "half-life", N_("The game needs its engine"), N_("Half-Life and Counter-Strike run on a free engine here. It isn't installed yet.") },
    { "libreoffice", N_("This is a document from an office program"), N_("LibreOffice opens those, the ones from Word, Excel and PowerPoint too. It isn't installed yet.") },
    { "printing", N_("Printing isn't installed yet"), N_("Most people never print, so it's kept out until you ask.") },
    { "nvidia", N_("The card needs NVIDIA's own files"), N_("84 MB, from Debian: what the card starts with, and NVIDIA's 3D. They aren't open source, and getting them means you accept NVIDIA's terms.") },
    { NULL, N_("This needs something that isn't installed yet"), NULL } };
static GtkWidget *win, *bar, *say, *yes, *no; static struct th_job *job; static char **then; static const char *id;
static void done(int ok, const char *last, gpointer d) {
    (void)d; job = NULL; if (ok && then[0]) execvp(then[0], then);
    if (ok) { gtk_main_quit(); return; }
    gtk_widget_hide(bar); gtk_label_set_text(GTK_LABEL(say), last); th_class(say, "dim", 0); gtk_button_set_label(GTK_BUTTON(yes), _("Try again")); gtk_widget_set_sensitive(yes, TRUE); gtk_button_set_label(GTK_BUTTON(no), _("Close"));
}
static void get(GtkWidget *b, gpointer d) {
    (void)d; const char *v[] = { "thunder", "install", "--raw", id, NULL }; gtk_widget_set_sensitive(b, FALSE); th_class(say, "dim", 1); gtk_label_set_text(GTK_LABEL(say), _("Starting")); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0); gtk_widget_show(bar);
    gtk_button_set_label(GTK_BUTTON(no), _("Stop")); job = th_job(v, bar, say, done, NULL);
}
static void leave(GtkWidget *b, gpointer d) { (void)b; (void)d; if (job) th_stop(job); else gtk_main_quit(); }
static gboolean closing(GtkWidget *w, GdkEvent *e, gpointer d) { (void)w; (void)e; (void)d; if (job) th_stop(job); return FALSE; }
// thunder-offer unlock: an app wants a sign-in it saved, and they're locked. thunder-secrets starts this and waits
static GtkWidget *pw; static int in;
static void opened(int ok, char *o, gpointer d) { (void)o; (void)d; if (ok) { in = 1; gtk_main_quit(); return; } gtk_widget_set_sensitive(yes, TRUE); th_class(say, "dim", 0); gtk_label_set_text(GTK_LABEL(say), _("That's not the one. Try again.")); gtk_entry_set_text(GTK_ENTRY(pw), ""); gtk_widget_grab_focus(pw); }
static void try(GtkWidget *w, gpointer d) { (void)w; (void)d; const char *t = gtk_entry_get_text(GTK_ENTRY(pw)); if (!*t || !gtk_widget_get_sensitive(yes)) return; gtk_widget_set_sensitive(yes, FALSE); th_do(t, opened, NULL, "thunder-secrets", "unlock", NULL); }
static void anew(GtkWidget *w, gpointer d) { (void)w; (void)d; if (th_ask(win, _("Start with an empty list?"), _("Without that password nobody can open the old sign-ins. Your apps will ask you to sign in again."), _("Start over"))) th_do("", opened, NULL, "thunder-secrets", "fresh", NULL); }
static int unlock(void) {
    char *n = g_build_filename(g_get_user_runtime_dir(), "thunder-next", NULL); int moved = !access(n, F_OK); g_free(n); win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), _("Saved sign-ins")); gtk_window_set_icon_name(GTK_WINDOW(win), "dialog-password"); gtk_window_set_resizable(GTK_WINDOW(win), FALSE); gtk_window_set_keep_above(GTK_WINDOW(win), TRUE); th_class(win, "th", 1);
    GtkWidget *b = th_box(1, 18, 24), *h = th_add(b, th_box(0, 18, 0), 0), *v = th_box(1, 6, 0), *f = th_box(0, 8, 0); gtk_container_add(GTK_CONTAINER(win), b); gtk_widget_set_size_request(b, 440, -1); gtk_widget_set_valign(th_add(h, th_icon("thunder-unlock", 48), 0), GTK_ALIGN_START); th_add(h, v, 1); th_add(v, th_wrap(_("Open your saved sign-ins"), "h2", 40), 0);
    say = th_add(v, th_wrap(moved ? _("Your password changed, but the sign-ins your apps saved are still locked with the old one. Type the old one once.") : _("An app wants a sign-in it saved. They're locked with your password."), "dim", 46), 0); pw = th_add(v, gtk_entry_new(), 0); gtk_entry_set_visibility(GTK_ENTRY(pw), FALSE); gtk_entry_set_input_purpose(GTK_ENTRY(pw), GTK_INPUT_PURPOSE_PASSWORD); gtk_widget_set_margin_top(pw, 8); g_signal_connect(pw, "activate", G_CALLBACK(try), NULL);
    th_add(b, f, 0); th_add(f, th_button(_("I don't know it"), "flat", anew, NULL), 0); yes = th_end(f, th_button(_("Open"), "main", try, NULL)); th_end(f, th_button(_("Not now"), NULL, leave, NULL)); g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL); gtk_widget_show_all(win); gtk_widget_grab_focus(pw); gtk_main(); return !in;
}
// thunder-offer share: an app wants to show the screen in a call. The answer is the screen's name, or nothing
static char *shown;
static void show(GtkWidget *w, gpointer d) { (void)w; (void)d; puts(shown); in = 1; gtk_main_quit(); }
static void other(const char *id, gpointer d) { (void)d; g_free(shown); shown = g_strdup(id); }
static int share(void) {
    char *o = th_out("wlr-randr | awk '/^[^ ]/ { n = $1 } /Position:/ { print $2 + 0, n }' | sort -n | cut -d' ' -f2 | paste -sd' '"), **v = g_strsplit(g_strstrip(o), " ", 0); int n = (int)g_strv_length(v), mn = CLAMP(th_num("main", 0), 0, MAX(n - 1, 0)); shown = g_strdup(n ? v[mn] : "");
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), _("Screen sharing")); gtk_window_set_resizable(GTK_WINDOW(win), FALSE); gtk_window_set_keep_above(GTK_WINDOW(win), TRUE); th_class(win, "th", 1);
    GtkWidget *b = th_box(1, 18, 24), *h = th_add(b, th_box(0, 18, 0), 0), *v_ = th_box(1, 6, 0), *f = th_box(0, 8, 0); gtk_container_add(GTK_CONTAINER(win), b); gtk_widget_set_size_request(b, 440, -1); gtk_widget_set_valign(th_add(h, th_icon("thunder-display", 48), 0), GTK_ALIGN_START); th_add(h, v_, 1);
    th_add(v_, th_wrap(_("Show your screen?"), "h2", 40), 0); th_add(v_, th_wrap(_("An app wants to share it. The others see everything on it until you stop sharing there."), "dim", 46), 0);
    if (n > 1) { GtkWidget *c = th_add(v_, th_combo(NULL, NULL, other, NULL), 0); for (int i = 0; i < n; i++) { char k[8]; g_snprintf(k, 8, "%d", i + 1); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), v[i], n > 3 ? k : !i ? _("Left") : i == n - 1 ? _("Right") : _("Middle")); } th_pick(c, shown); gtk_widget_set_halign(c, GTK_ALIGN_START); }
    th_add(b, f, 0); yes = th_end(f, th_button(_("Show it"), "main", show, NULL)); th_end(f, th_button(_("Don't"), NULL, leave, NULL));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL); gtk_widget_show_all(win); gtk_widget_grab_focus(yes); gtk_main(); return !in;
}
// thunder-offer file X: a program from somebody's website. Say what it is, and that it isn't one of ours
static char *what, **fact; static int isdeb; static GtkWidget *pwl, *top;
static void start(GtkWidget *w, gpointer d) { (void)w; (void)d; execlp("thunder", "thunder", "open", fact[1], (char *)0); }
static void put(int ok, const char *last, gpointer d) {
    (void)d; job = NULL; gtk_widget_hide(bar); gtk_button_set_label(GTK_BUTTON(no), _("Close")); th_class(say, "dim", ok); gtk_label_set_text(GTK_LABEL(say), ok ? _("Done. You'll find it in the menu, and Apps can remove it again.") : last);
    if (!ok) { gtk_button_set_label(GTK_BUTTON(yes), _("Try again")); gtk_widget_set_sensitive(yes, TRUE); if (pw) { gtk_widget_set_sensitive(pw, TRUE); gtk_widget_show(pw); gtk_widget_show(pwl); } return; }
    char *h = g_strdup_printf(_("%s is installed"), fact[2]); gtk_label_set_text(GTK_LABEL(top), h); g_free(h);
    char *q = g_shell_quote(fact[1]), *c = g_strdup_printf("thunder open --raw %s", q), *o = th_out(c); gtk_widget_set_visible(yes, *o != 0); if (!*o) gtk_label_set_text(GTK_LABEL(say), _("Done. It has no window of its own, so there's nothing in the menu.")); gtk_button_set_label(GTK_BUTTON(yes), _("Open")); g_signal_handlers_disconnect_matched(yes, G_SIGNAL_MATCH_ID, g_signal_lookup("clicked", GTK_TYPE_BUTTON), 0, NULL, NULL, NULL);
    g_signal_connect(yes, "clicked", G_CALLBACK(start), NULL); gtk_widget_set_sensitive(yes, TRUE); gtk_widget_grab_focus(*o ? yes : no); g_free(q); g_free(c); g_free(o);
}
static void begin(void) {
    int apps = !strcmp(fact[0], "apps"); const char *a[] = { "thunder", "install", "--raw", apps ? fact[1] : what, NULL }, *s[] = { "sudo", "-k", "-S", "-p", "", "/usr/lib/thunder/deb", what, NULL };
    th_class(say, "err", 0); th_class(say, "dim", 1); gtk_label_set_text(GTK_LABEL(say), _("Starting")); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0); gtk_widget_show(bar); if (pw) { gtk_widget_hide(pw); gtk_widget_hide(pwl); } gtk_button_set_label(GTK_BUTTON(no), _("Stop"));
    job = th_job(isdeb ? s : a, bar, say, put, NULL); if (job && isdeb) { char *t = g_strconcat(pw ? gtk_entry_get_text(GTK_ENTRY(pw)) : "", "\n", NULL); th_send(job, t); memset(t, 0, strlen(t)); g_free(t); } if (pw) gtk_entry_set_text(GTK_ENTRY(pw), "");
}
static void known(int ok, char *o, gpointer d) { (void)o; (void)d; if (ok) { begin(); return; } gtk_widget_set_sensitive(yes, TRUE); gtk_widget_set_sensitive(pw, TRUE); th_class(say, "dim", 0); th_class(say, "err", 1); gtk_label_set_text(GTK_LABEL(say), _("That password isn't right")); gtk_entry_set_text(GTK_ENTRY(pw), ""); gtk_widget_grab_focus(pw); }
static void doit(GtkWidget *w, gpointer d) {
    (void)w; (void)d; if (!gtk_widget_get_sensitive(yes)) return; if (!pw) { gtk_widget_set_sensitive(yes, FALSE); begin(); return; } const char *t = gtk_entry_get_text(GTK_ENTRY(pw)); if (!*t) { gtk_widget_grab_focus(pw); return; }
    char *l = g_strconcat(t, "\n", NULL); gtk_widget_set_sensitive(yes, FALSE); gtk_widget_set_sensitive(pw, FALSE); th_do(l, known, NULL, "sudo", "-k", "-S", "-p", "", "-v", NULL); memset(l, 0, strlen(l)); g_free(l);
}
static int file(void) {
    char *q = g_shell_quote(what), *c = g_strdup_printf("thunder file %s", q), *o = th_out(c); fact = g_strsplit(o, "\t", 6); if (g_strv_length(fact) < 6) return 1; int bad = !strcmp(fact[0], "bad"), apps = !strcmp(fact[0], "apps"), has = apps && !strcmp(fact[5], "has"); isdeb = !strcmp(fact[0], "deb"); if (isdeb && !th_boss()) bad = 2; g_free(q); g_free(c); g_free(o);
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), fact[2]); gtk_window_set_icon_name(GTK_WINDOW(win), "package-x-generic"); gtk_window_set_resizable(GTK_WINDOW(win), FALSE); th_class(win, "th", 1);
    GtkWidget *b = th_box(1, 18, 24), *h = th_add(b, th_box(0, 18, 0), 0), *v = th_box(1, 6, 0), *f = th_box(0, 8, 0); gtk_container_add(GTK_CONTAINER(win), b); gtk_widget_set_size_request(b, 440, -1); const char *ic = *fact[3] && gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), fact[3]) ? fact[3] : "package-x-generic"; gtk_widget_set_valign(th_add(h, th_icon(ic, 48), 0), GTK_ALIGN_START); th_add(h, v, 1);
    char *t = bad ? g_strdup(fact[2]) : g_strdup_printf(has ? _("%s is installed") : _("Install %s?"), fact[2]); top = th_add(v, th_wrap(t, "h2", 40), 0); g_free(t); if (*fact[4] && bad != 1) th_add(v, th_wrap(fact[4], NULL, 46), 0); if (!apps && *fact[5]) th_add(v, th_wrap(fact[5], "dim", 46), 0);
    say = th_add(v, th_wrap(bad == 1 ? fact[4] : bad ? _("Only somebody who may change the system can do that.") : has ? _("You don't need this file for it.") : apps ? _("Apps has it too, and keeps it up to date from there. So that's where it will come from.") : isdeb ? _("This didn't come from Apps, and it may change anything on this PC while it installs. Only go on if you trust the site you got it from.") : _("This didn't come from Apps. It can do whatever you can do, with all your files. Only go on if you trust the site you got it from."), "dim", 46), 0); gtk_widget_set_margin_top(say, 4);
    if (isdeb && !bad && !th_live() && !th_bare()) { pwl = th_add(v, th_label(_("Your password"), NULL), 0); gtk_widget_set_margin_top(pwl, 10); pw = th_add(v, gtk_entry_new(), 0); gtk_entry_set_visibility(GTK_ENTRY(pw), FALSE); gtk_entry_set_input_purpose(GTK_ENTRY(pw), GTK_INPUT_PURPOSE_PASSWORD); g_signal_connect(pw, "activate", G_CALLBACK(doit), NULL); }
    bar = th_add(b, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(bar, TRUE); th_add(b, f, 0); if (!bad) yes = th_end(f, th_button(has ? _("Open") : _("Install"), "main", has ? start : doit, NULL)); no = th_end(f, th_button(bad || has ? _("Close") : _("Not now"), NULL, leave, NULL));
    g_signal_connect(win, "delete-event", G_CALLBACK(closing), NULL); g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL); gtk_widget_show_all(win); if (pw || yes) gtk_widget_grab_focus(pw ? pw : yes); gtk_main(); return 0;
}
// thunder-offer picture: the last start tried the driver on the graphics card. No answer means no: the loader goes back by itself
static void answered(int ok, char *o, gpointer d) { (void)o; if (ok && d) th_run("thunder-shell restart"); gtk_main_quit(); }
static int ask(GtkWidget *d) { gtk_window_set_title(GTK_WINDOW(d), _("Display")); gtk_window_set_icon_name(GTK_WINDOW(d), "thunder-display"); return th_wait(d); }
static int green(const char *k) {
    char *c = k ? th_val(k, "nvidia") : NULL, *n = k ? th_val(k, "now") : NULL; if (!c || !n || !th_boss() || !access("/run/thunder/nvidia", F_OK)) return 0;
    if (!strcmp(c, "failed")) { ask(th_dialog(NULL, _("The picture is like before"), _("NVIDIA's driver didn't work here. Settings, About, Check this PC writes down why."), NULL, NULL, _("Close"), NULL)); th_admin(NULL, answered, NULL, "nvidia", "seen", NULL); gtk_main(); return 1; }
    if (strcmp(c, "ok")) return 0; char *s = g_strdup_printf(_("NVIDIA's driver is on, at %s. If you go back, everything is like before."), n);
    int r = ask(th_dialog(NULL, _("Does this look right?"), s, _("Go back"), NULL, _("Keep it"), NULL)); g_free(s); if (!r) return 1; th_admin(NULL, answered, r == 1 ? NULL : (gpointer)1, "nvidia", r == 1 ? "keep" : "off", NULL); gtk_main(); return 1;
}
static void trying(int ok, char *o, gpointer d) { (void)o; (void)d; if (ok) th_run("thunder-shell restart"); else ask(th_dialog(NULL, _("That didn't work."), NULL, NULL, NULL, _("Close"), NULL)); gtk_main_quit(); }
static int trynv(void) {
    if (ask(th_dialog(NULL, _("Restart and try it?"), _("If the screen stays dark for a minute, hold the power button for five seconds. The start after that is like before."), NULL, _("Not now"), _("Restart"), NULL)) != 1) return 0;
    th_admin(NULL, trying, NULL, "nvidia", "try", NULL); gtk_main(); return 0;
}
static int picture(void) {
    char *k = th_kern("display"), *c = k ? th_val(k, "cardrom") : NULL, *n = k ? th_val(k, "now") : NULL; if (green(k)) return 0; if (!c || !n || !th_boss() || !access("/run/thunder/cardrom", F_OK)) return 0;
    if (!strcmp(c, "failed")) { ask(th_dialog(NULL, _("The picture is like before"), _("The driver on the graphics card didn't work here. Settings, Display knows what else there is."), NULL, NULL, _("Close"), NULL)); th_admin(NULL, answered, NULL, "cardrom", "seen", NULL); gtk_main(); return 0; }
    if (strcmp(c, "ok")) return 0; char *s = g_strdup_printf(_("It comes from the driver on the graphics card now, at %s."), n);
    int r = ask(th_dialog(NULL, _("Does this look right?"), s, _("Go back"), NULL, _("Keep it"), NULL)); g_free(s); if (!r) return 0; th_admin(NULL, answered, r == 1 ? NULL : (gpointer)1, "cardrom", r == 1 ? "keep" : "off", NULL); gtk_main(); return 0;
}
int main(int argc, char **argv) {
    gtk_init(&argc, &argv); if (argc < 2) return 2;
    if (!strcmp(argv[1], "file")) { if (argc < 3) return 2; what = g_canonicalize_filename(argv[2], NULL); g_set_prgname("thunder-offer"); th_style(); return file(); }
    if (!strcmp(argv[1], "unlock")) { g_set_prgname("thunder-unlock"); th_style(); return unlock(); }
    if (!strcmp(argv[1], "picture")) { g_set_prgname("thunder-offer"); th_style(); return picture(); }
    if (!strcmp(argv[1], "trynvidia")) { g_set_prgname("thunder-offer"); th_style(); return trynv(); }
    if (!strcmp(argv[1], "share")) { g_set_prgname("thunder-share"); th_style(); return share(); }
    id = argv[1]; then = argv + 2; g_set_prgname("thunder-offer"); th_style(); unsigned k = 0; while (why[k].id && strcmp(why[k].id, id)) k++;
    char *name = NULL, *icon = NULL, *about = NULL, *o = NULL, *av[] = { "/usr/bin/thunder", "apps", "--raw", NULL }; g_spawn_sync(NULL, av, NULL, 0, NULL, NULL, &o, NULL, NULL, NULL); char **l = g_strsplit(o ? o : "", "\n", -1);
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", -1); if (g_strv_length(f) > 5 && !strcmp(f[0], id)) { name = g_strdup(f[1]); icon = g_strdup(f[3]); about = g_strdup(f[4]); } g_strfreev(f); }
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), name ? name : id); gtk_window_set_icon_name(GTK_WINDOW(win), icon ? icon : "package-x-generic"); gtk_window_set_resizable(GTK_WINDOW(win), FALSE); th_class(win, "th", 1);
    GtkWidget *b = th_box(1, 18, 24), *h = th_add(b, th_box(0, 18, 0), 0), *v = th_box(1, 6, 0), *f = th_box(0, 8, 0); gtk_container_add(GTK_CONTAINER(win), b); gtk_widget_set_size_request(b, 420, -1);
    GtkWidget *ic = th_add(h, th_icon(icon ? icon : "package-x-generic", 48), 0); gtk_widget_set_valign(ic, GTK_ALIGN_START); th_add(h, v, 1); th_add(v, th_wrap(_(why[k].title), "h2", 40), 0); say = th_add(v, th_wrap(why[k].text ? _(why[k].text) : about ? about : "", "dim", 46), 0); int may = th_boss() || !strcmp(id, "minecraft"); if (!may) th_add(v, th_wrap(_("Only somebody who may change the system can do that."), "dim", 46), 0);
    bar = th_add(b, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(bar, TRUE); th_add(b, f, 0); if (may) yes = th_end(f, th_button(_("Get it"), "main", get, NULL)); no = th_end(f, th_button(may ? _("Not now") : _("Close"), NULL, leave, NULL));
    g_signal_connect(win, "delete-event", G_CALLBACK(closing), NULL); g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL); gtk_widget_show_all(win); gtk_widget_grab_focus(may ? yes : no); gtk_main(); return 0;
}
