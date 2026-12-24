// Leaving. Everything that's open gets asked to close first, and whoever has something to save gets the time to say so.
#include "desk.h"

static const char *what; static int left; static guint t; static GtkWidget *ask, *names;
static void stop(void) { if (t) g_source_remove(t); t = 0; what = NULL; names = NULL; if (ask) gtk_widget_destroy(ask); ask = NULL; }
static void go(void) { static const char *const c[][2] = { { "leave", "labwc -e || pkill -x labwc" }, { "restart", "/sbin/reboot" }, { "off", "/sbin/poweroff" } }; for (int i = 0; i < 3; i++) if (!strcmp(c[i][0], what)) th_run(c[i][1]); stop(); }
static void anyway(GtkWidget *w, gpointer d) { (void)w; (void)d; go(); }
static void no(GtkWidget *w, gpointer d) { (void)w; (void)d; stop(); }
// It sits at the bottom, out of the way of the question it's waiting for
static void say(void) {
    ask = layer(GTK_LAYER_SHELL_LAYER_TOP, 0, 0, 0, 0, 1); seethrough(ask); gtk_layer_set_margin(GTK_WINDOW(ask), GTK_LAYER_SHELL_EDGE_BOTTOM, 12); gtk_layer_set_keyboard_mode(GTK_WINDOW(ask), GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    GtkWidget *b = th_box(1, 10, 0), *h = th_box(0, 8, 0), *v = th_box(1, 10, 16); th_class(b, "pop", 1); gtk_widget_set_size_request(b, 420, -1); gtk_container_add(GTK_CONTAINER(ask), b); th_add(b, v, 0); th_add(v, th_label(_("Still open"), "h2"), 0); names = th_add(v, th_wrap("", NULL, 48), 0);
    th_add(v, th_wrap(_("There may be something to save. This carries on by itself once they're closed."), "dim", 48), 0); th_add(v, h, 0); th_end(h, th_button(!strcmp(what, "off") ? _("Shut down anyway") : !strcmp(what, "restart") ? _("Restart anyway") : _("Log out anyway"), "warn", anyway, NULL)); th_end(h, th_button(_("Stay"), NULL, no, NULL)); gtk_widget_show_all(ask);
}
static gboolean wait(gpointer d) { (void)d; char *n = stillopen(); if (!n) { t = 0; go(); return FALSE; } if (left > 0 && --left == 0) say(); if (names) gtk_label_set_text(GTK_LABEL(names), n); g_free(n); return TRUE; }
void bye(const char *w) { stop(); unpop(); what = !strcmp(w, "off") ? "off" : !strcmp(w, "restart") ? "restart" : "leave"; if (!closeall()) { go(); return; } left = 14; t = g_timeout_add(150, wait, NULL); }
