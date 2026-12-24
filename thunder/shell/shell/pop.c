// Windows that stick to the screen's edges, and popups: a clear sheet over everything, so clicking anywhere else closes them.
#include "desk.h"

static GdkMonitor *at;
void onmain(void) {
    GdkMonitor *m = mainscreen(); if (!m || m == at) return; unpop(); g_set_object(&at, m); GList *l = gtk_window_list_toplevels();
    for (GList *i = l; i; i = i->next) if (gtk_layer_is_layer_window(i->data) && !g_object_get_data(i->data, "own")) gtk_layer_set_monitor(i->data, m);
    g_list_free(l);
}
static gboolean stay(GtkWidget *w, GdkEvent *e, gpointer d) { (void)w; (void)e; (void)d; screens(); return TRUE; }       // its screen was unplugged. It moves to another one
GtkWidget *layer(int lay, int excl, int l, int r, int t, int b) {
    GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL); GtkWindow *g = GTK_WINDOW(w); gtk_layer_init_for_window(g); gtk_layer_set_layer(g, lay); gtk_layer_set_namespace(g, "thunder");
    gtk_layer_set_anchor(g, GTK_LAYER_SHELL_EDGE_LEFT, l); gtk_layer_set_anchor(g, GTK_LAYER_SHELL_EDGE_RIGHT, r); gtk_layer_set_anchor(g, GTK_LAYER_SHELL_EDGE_TOP, t); gtk_layer_set_anchor(g, GTK_LAYER_SHELL_EDGE_BOTTOM, b);
    gtk_layer_set_exclusive_zone(g, excl); if (at) gtk_layer_set_monitor(g, at); g_signal_connect(w, "delete-event", G_CALLBACK(stay), NULL); th_class(w, "th", 1); return w;
}
void seethrough(GtkWidget *w) { th_class(w, "clear", 1); gtk_widget_set_app_paintable(w, TRUE); GdkVisual *v = gdk_screen_get_rgba_visual(gdk_screen_get_default()); if (v) gtk_widget_set_visual(w, v); }

static GtkWidget *pop; static int popid;
void unpop(void) { GtkWidget *p = pop; pop = NULL; popid = 0; if (p) gtk_widget_destroy(p); }
int popped(int id) { return popid == id; }
static gboolean hush(GtkWidget *w, int x, int y, gboolean k, GtkTooltip *t, gpointer d) { (void)x; (void)y; (void)k; (void)t; (void)d; if (!popped(0)) g_signal_stop_emission_by_name(w, "query-tooltip"); return FALSE; }
void hint(GtkWidget *w, const char *s) { if (s) gtk_widget_set_tooltip_text(w, s); g_signal_connect(w, "query-tooltip", G_CALLBACK(hush), NULL); }
void popshow(void) { if (pop) gtk_widget_show_all(pop); }
static gboolean key(GtkWidget *w, GdkEventKey *e, gpointer d) { (void)w; (void)d; if (e->keyval != GDK_KEY_Escape) return FALSE; unpop(); return TRUE; }
static gboolean click(GtkWidget *w, GdkEventButton *e, gpointer in) { (void)w; GtkAllocation a; gtk_widget_get_allocation(in, &a); if (e->x_root >= a.x && e->y_root >= a.y && e->x_root <= a.x + a.width && e->y_root <= a.y + a.height) return FALSE; unpop(); return TRUE; }
GtkWidget *mkpop(int id, int right) {
    int was = popid; unpop(); if (was == id) return NULL;
    pop = layer(GTK_LAYER_SHELL_LAYER_TOP, 0, 1, 1, 1, 1); seethrough(pop); popid = id; gtk_layer_set_keyboard_mode(GTK_WINDOW(pop), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE); GtkWidget *b = th_box(1, 0, 6); th_class(b, "pop", 1); gtk_widget_set_halign(b, right ? GTK_ALIGN_END : GTK_ALIGN_START); gtk_widget_set_valign(b, GTK_ALIGN_END);
    gtk_container_add(GTK_CONTAINER(pop), b); gtk_widget_add_events(pop, GDK_BUTTON_PRESS_MASK); g_signal_connect(pop, "button-press-event", G_CALLBACK(click), b); g_signal_connect(pop, "key-press-event", G_CALLBACK(key), NULL); return b;
}
void run1(GtkWidget *w, gpointer c) { (void)w; char *k = g_strdup(c); unpop(); th_run(k); g_free(k); }
GtkWidget *line(const char *icon, const char *text, const char *more, void (*fn)(GtkWidget *, gpointer), gpointer d) {
    GtkWidget *b = gtk_button_new(), *h = th_box(0, 11, 0), *l = th_label(text, NULL); th_class(b, "flat", 1); th_class(b, "line", 1); if (icon) th_add(h, th_icon(icon, 18), 0); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END); th_add(h, l, 1); if (more) th_end(h, th_label(more, "dim")); gtk_container_add(GTK_CONTAINER(b), h); if (fn) g_signal_connect(b, "clicked", G_CALLBACK(fn), d); return b;
}
