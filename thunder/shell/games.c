// Games: what's here, what's missing, and one button to fix that.
#include "th.h"

// ready says if it can start. Before that it may need a part from Apps, then the folder with your own copy of the files
struct app { const char *id, *name, *icon, *what, *part, *have, *lack, *ready, *run, *go; GtkWidget *sub, *b, *bar; struct th_job *j; char *why; int st; };
static struct app ap[] = {
    { .id = "hl", .name = "Half-Life", .icon = "thunder-half-life", .what = N_("Uses the files from your own copy"), .part = "half-life", .have = "/usr/lib/thunder/games/xash/xash3d", .lack = N_("Get the engine"), .ready = "/usr/lib/thunder/game where valve", .run = "/usr/lib/thunder/game hl", .go = N_("Play") },
    { .id = "cs", .name = "Counter-Strike 1.6", .icon = "thunder-counter-strike", .what = N_("Uses the files from your own copy. Online, or against bots"), .part = "half-life", .have = "/usr/lib/thunder/games/xash/xash3d", .lack = N_("Get the engine"), .ready = "/usr/lib/thunder/game where cstrike", .run = "/usr/lib/thunder/game cs", .go = N_("Play") },
    { .id = "minecraft", .name = "Minecraft", .icon = "thunder-minecraft", .what = N_("Java Edition. Sign in with the account that owns it"), .part = "minecraft", .have = "~/.local/share/thunder/minecraft/run", .lack = N_("Install"), .run = "~/.local/share/thunder/minecraft/run", .go = N_("Play") },
    { .id = "wine", .name = N_("Windows programs"), .icon = "thunder-wine", .what = N_("Double-click an .exe or .msi file and it opens with Wine"), .part = "wine", .have = "/opt/wine-stable/bin/wine", .lack = N_("Install"), .run = "/usr/lib/thunder/win", .go = N_("Settings") } };
enum { LACK, FOLDER, READY };
static GtkWidget *win;
static int state(struct app *a) { char *f = a->have[0] == '~' ? g_build_filename(g_get_home_dir(), a->have + 2, NULL) : g_strdup(a->have); int here = !access(f, X_OK); g_free(f); if (!here) return LACK; if (!a->ready) return READY; char *s = th_out(a->ready); int r = *s ? READY : FOLDER; g_free(s); return r; }
static void look(struct app *a) {
    a->st = state(a); gtk_button_set_label(GTK_BUTTON(a->b), a->j ? _("Stop") : a->st == READY ? _(a->go) : a->st == FOLDER ? _("Choose folder") : _(a->lack)); th_class(a->b, "main", a->st == READY && !a->j); gtk_widget_set_visible(a->bar, a->j != NULL);
    if (!a->j) { gtk_label_set_text(GTK_LABEL(a->sub), a->why ? _(a->why) : _(a->what)); th_class(a->sub, "err", a->why != NULL); }
}
static void all(void) { for (unsigned i = 0; i < G_N_ELEMENTS(ap); i++) look(&ap[i]); }
static void done(int ok, const char *last, gpointer d) { struct app *a = d; a->j = NULL; g_free(a->why); a->why = ok ? NULL : g_strdup(last); all(); }
static void pick(struct app *a) {
    GtkWidget *d = gtk_file_chooser_dialog_new(_("Where is your Half-Life folder?"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, _("Cancel"), GTK_RESPONSE_CANCEL, _("Use this folder"), GTK_RESPONSE_ACCEPT, NULL);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d)), *v = g_build_filename(f, "valve", NULL), *o = g_build_filename(g_get_user_config_dir(), "thunder", NULL); g_clear_pointer(&a->why, g_free);
        if (!g_file_test(v, G_FILE_TEST_IS_DIR)) a->why = g_strdup(N_("That folder has no \"valve\" folder in it. Pick the one named Half-Life."));
        else { g_mkdir_with_parents(o, 0755); char *q = g_build_filename(o, "half-life", NULL); g_file_set_contents(q, f, -1, NULL); g_free(q); }
        g_free(f); g_free(v); g_free(o);
    }
    gtk_widget_destroy(d); all();
}
static void press(GtkWidget *w, gpointer d) {
    (void)w; struct app *a = d; if (a->j) { th_stop(a->j); return; } int s = state(a); if (s == READY) { th_run(a->run); return; } if (s == FOLDER) { pick(a); return; }
    const char *v[] = { "thunder", "install", "--raw", a->part, NULL }; g_clear_pointer(&a->why, g_free); th_class(a->sub, "err", 0); gtk_label_set_text(GTK_LABEL(a->sub), _("Starting")); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->bar), 0); a->j = th_job(v, a->bar, a->sub, done, a); look(a);
}
// Only while somebody is looking at it. A game shouldn't have to share the CPU with this.
static gboolean again(gpointer d) { (void)d; if (gtk_window_is_active(GTK_WINDOW(win))) for (unsigned i = 0; i < G_N_ELEMENTS(ap); i++) if (!ap[i].j && !ap[i].why) look(&ap[i]); return TRUE; }
static void store(GtkWidget *w, gpointer d) { (void)w; (void)d; th_run("thunder-store games"); }
int main(int argc, char **argv) {
    char *g = g_build_filename(g_get_home_dir(), "Games", NULL); if (access(g, F_OK)) { g_free(g); g = g_build_filename(g_get_home_dir(), _("Games"), NULL); g_mkdir(g, 0755); } g_free(g);
    gtk_init(&argc, &argv); win = th_window("thunder-games", _("Games"), "thunder-games", 660, 640); GtkWidget *p = th_box(1, 14, 24), *mo; gtk_container_add(GTK_CONTAINER(win), th_scroll(p)); th_add(p, th_label(_("Games"), "h1"), 0);
    for (unsigned i = 0; i < G_N_ELEMENTS(ap); i++) {
        struct app *a = &ap[i]; GtkWidget *c = th_add(p, th_box(0, 16, 0), 0), *v = th_box(1, 3, 0); th_class(c, "card", 1); th_add(c, th_icon(a->icon, 48), 0); th_add(c, v, 1); gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
        th_add(v, th_label(_(a->name), "h2"), 0); a->sub = th_add(v, th_wrap(_(a->what), "dim", 46), 0); a->bar = th_add(v, gtk_progress_bar_new(), 0); gtk_widget_set_no_show_all(a->bar, TRUE); a->b = th_end(c, th_button("", NULL, press, a)); gtk_widget_set_size_request(a->b, 124, -1); gtk_widget_set_valign(a->b, GTK_ALIGN_CENTER);
    }
    mo = th_add(p, th_button(_("More games"), NULL, store, NULL), 0); gtk_widget_set_halign(mo, GTK_ALIGN_START); th_add(p, th_wrap(_("Half-Life and Counter-Strike look for a Half-Life folder in Games, Downloads and on USB sticks. On a PC with Steam it's in steamapps/common."), "dim", 70), 0);
    all(); gtk_widget_show_all(win); all(); g_timeout_add_seconds(3, again, NULL); gtk_main(); return 0;
}
