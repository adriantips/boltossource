// To-do: one list, a box to tick. It's a text file in Documents, so any editor can read it: "[ ] buy milk".
#include "th.h"
static GtkWidget *win, *list, *in, *left, *clr; static char *path; static int quiet;

static void save(void) {
    if (quiet) return; GString *s = g_string_new(NULL); GList *l = gtk_container_get_children(GTK_CONTAINER(list)); int open = 0, done = 0;
    for (GList *i = l; i; i = i->next) { int y = gtk_toggle_button_get_active(g_object_get_data(i->data, "tick")); const char *t = gtk_entry_get_text(g_object_get_data(i->data, "text")); if (*t) g_string_append_printf(s, "[%c] %s\n", y ? 'x' : ' ', t); if (y) done++; else open++; }
    g_list_free(l); GError *e = NULL; char *m = NULL; if (!g_file_set_contents(path, s->str, -1, &e)) { m = g_strdup(e->message); g_clear_error(&e); } else m = !open && !done ? g_strdup(_("Nothing to do. Enjoy it.")) : !open ? g_strdup(_("All done")) : g_strdup_printf(ngettext("%d to do", "%d to do", open), open); gtk_label_set_text(GTK_LABEL(left), m); g_free(m); gtk_widget_set_sensitive(clr, done > 0); g_string_free(s, TRUE);
}
static void tick(GtkToggleButton *b, gpointer r) { int y = gtk_toggle_button_get_active(b); th_class(g_object_get_data(r, "text"), "strike", y); if (!quiet) { gtk_list_box_invalidate_sort(GTK_LIST_BOX(list)); save(); } }
static void gone(GtkWidget *w, gpointer r) { (void)w; gtk_widget_destroy(r); save(); }
static void add(const char *t, int y, int top) {
    GtkWidget *r = gtk_list_box_row_new(), *h = th_box(0, 10, 3), *c = gtk_check_button_new(), *e = gtk_entry_new(); static long n; g_object_set_data(G_OBJECT(r), "n", (gpointer)(top ? -++n : ++n)); g_object_set_data(G_OBJECT(r), "tick", c); g_object_set_data(G_OBJECT(r), "text", e);
    gtk_entry_set_text(GTK_ENTRY(e), t); gtk_entry_set_has_frame(GTK_ENTRY(e), FALSE); th_class(e, "plain", 1); g_object_set(h, "margin-start", 10, NULL); th_add(h, c, 0); th_add(h, e, 1); th_add(h, th_tool("window-close-symbolic", _("Delete"), gone, r), 0); gtk_container_add(GTK_CONTAINER(r), h); gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), FALSE); gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(r), FALSE);
    g_signal_connect(c, "toggled", G_CALLBACK(tick), r); g_signal_connect(e, "changed", G_CALLBACK(save), NULL); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c), y); gtk_widget_show_all(r); gtk_container_add(GTK_CONTAINER(list), r);
}
static void enter(void) { char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(in)))); if (*t) { add(t, 0, 1); gtk_entry_set_text(GTK_ENTRY(in), ""); save(); } g_free(t); }
static void sweep(GtkWidget *w, gpointer d) { (void)w; (void)d; quiet = 1; GList *l = gtk_container_get_children(GTK_CONTAINER(list)); for (GList *i = l; i; i = i->next) if (gtk_toggle_button_get_active(g_object_get_data(i->data, "tick"))) gtk_widget_destroy(i->data); g_list_free(l); quiet = 0; save(); }
static int order(GtkListBoxRow *a, GtkListBoxRow *b, gpointer d) { (void)d; int x = gtk_toggle_button_get_active(g_object_get_data(G_OBJECT(a), "tick")), y = gtk_toggle_button_get_active(g_object_get_data(G_OBJECT(b), "tick")); if (x != y) return x - y; long m = (long)g_object_get_data(G_OBJECT(a), "n"), n = (long)g_object_get_data(G_OBJECT(b), "n"); return m < n ? -1 : m > n; }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-todo", _("To-do"), "org.gnome.Todo", 460, 560); path = th_docs("To-do.txt"); GtkWidget *v = th_box(1, 12, 18), *h = th_box(0, 8, 0), *f = th_box(0, 8, 0); gtk_container_add(GTK_CONTAINER(win), v);
    in = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(in), _("What needs doing?")); th_add(h, in, 1); th_add(h, th_button(_("Add"), "main", (void (*)(GtkWidget *, gpointer))enter, NULL), 0); th_add(v, h, 0); list = gtk_list_box_new(); gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE); gtk_list_box_set_sort_func(GTK_LIST_BOX(list), order, NULL, NULL); th_add(v, th_scroll(list), 1);
    left = th_add(f, th_label("", "dim"), 1); clr = th_button(_("Clear the finished ones"), "flat", sweep, NULL); th_add(f, clr, 0); th_add(v, f, 0); g_signal_connect(in, "activate", G_CALLBACK(enter), NULL);
    char *t = NULL; quiet = 1; if (g_file_get_contents(path, &t, NULL, NULL)) { char **l = g_strsplit(t, "\n", -1); for (int i = 0; l[i]; i++) { char *s = l[i]; int y = g_str_has_prefix(s, "[x] ") || g_str_has_prefix(s, "[X] "); if (y || g_str_has_prefix(s, "[ ] ")) s += 4; if (*s) { char *u = g_utf8_make_valid(s, -1); add(u, y, 0); g_free(u); } } g_strfreev(l); g_free(t); } quiet = 0;
    gtk_widget_show_all(win); save(); gtk_widget_grab_focus(in); gtk_main(); return 0;
}
