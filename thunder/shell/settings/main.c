// Settings. Every page just reads and writes the same small files and commands you could use by hand.
#include "set.h"
#include "../find.h"

GtkWidget *win; static GtkWidget *stack, *side, *hits, *srch, *pane;
static const struct { const char *id, *name, *icon; void (*fn)(GtkWidget *); } pg[] = {
    { "net", N_("Network"), "preferences-system-network", p_net }, { "look", N_("Appearance"), "preferences-desktop-theme", p_look }, { "display", N_("Display"), "thunder-display", p_display }, { "sound", N_("Sound"), "preferences-desktop-sound", p_sound },
    { "notify", N_("Notifications"), "preferences-desktop-notification", p_notify }, { "input", N_("Keyboard and mouse"), "preferences-desktop-keyboard", p_input }, { "power", N_("Power"), "preferences-system-power", p_power }, { "storage", N_("Storage"), "gnome-disks", p_storage },
    { "updates", N_("Updates"), "system-software-update", p_updates }, { "apps", N_("Default apps"), "preferences-desktop-default-applications", p_apps }, { "time", N_("Language and time"), "preferences-system-time", p_time }, { "user", N_("Users"), "system-users", p_user },
    { "print", N_("Printers"), "preferences-devices-printer", p_print }, { "access", N_("Accessibility"), "preferences-desktop-accessibility", p_access }, { "opsec", N_("Opsec"), "preferences-system-privacy", p_opsec }, { "about", N_("About"), "hwinfo", p_about } };

static void said(int ok, char *t, gpointer l) { (void)ok; t[strcspn(t, "\n")] = 0; gtk_label_set_text(l, *t ? t : _("none")); g_object_unref(l); }
void askagain(GtkWidget *l) { th_do(NULL, said, g_object_ref(l), "/bin/sh", "-c", g_object_get_data(G_OBJECT(l), "cmd"), NULL); }
GtkWidget *info(GtkWidget *c, const char *k, const char *cmd) { GtkWidget *l = th_label("", "mono"); gtk_label_set_selectable(GTK_LABEL(l), TRUE); gtk_widget_set_can_focus(l, FALSE); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE); gtk_label_set_max_width_chars(GTK_LABEL(l), 46); gtk_label_set_xalign(GTK_LABEL(l), 1); th_row(c, k, NULL, l); g_object_set_data_full(G_OBJECT(l), "cmd", g_strdup(cmd), g_free); askagain(l); return l; }
GtkWidget *only(GtkWidget *p, GtkWidget *w) {
    if (th_boss()) return w; gtk_widget_set_sensitive(w, FALSE); if (g_object_get_data(G_OBJECT(p), "why")) return w;
    GtkWidget *l = th_add(p, th_wrap(_("The grey parts are for people who may change the system."), "dim", 60), 0); gtk_box_reorder_child(GTK_BOX(p), l, 1); g_object_set_data(G_OBJECT(p), "why", l); return w;
}
void refresh(void) { th_apply(); th_run("thunder-shell reload"); }

// A page gets built when it's first looked at, so the window itself is there at once
static void show(int i) {
    if (!gtk_stack_get_child_by_name(GTK_STACK(stack), pg[i].id)) { GtkWidget *b = th_box(1, 14, 0), *s = th_scroll(b); g_object_set(b, "margin-start", 28, "margin-end", 28, "margin-top", 24, "margin-bottom", 28, NULL); th_add(b, th_label(_(pg[i].name), "h1"), 0); pg[i].fn(b); gtk_widget_show_all(s); gtk_stack_add_named(GTK_STACK(stack), s, pg[i].id); }
    gtk_stack_set_visible_child_name(GTK_STACK(stack), pg[i].id);
}
static void go(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; if (r) show(gtk_list_box_row_get_index(r)); }
void turn(const char *id) { char *k = g_strndup(id, strcspn(id, "/")); for (unsigned i = 0; i < G_N_ELEMENTS(pg); i++) if (!strcmp(pg[i].id, k)) gtk_list_box_select_row(GTK_LIST_BOX(side), gtk_list_box_get_row_at_index(GTK_LIST_BOX(side), i)); g_free(k); }

// ---- search: the list on the left becomes what was found, and the row itself lights up for a moment
static GtkWidget *seek(GtkWidget *w, const char *name) {
    if (GTK_IS_LABEL(w)) return !strcmp(gtk_label_get_text(GTK_LABEL(w)), name) && !gtk_style_context_has_class(gtk_widget_get_style_context(w), "h1") ? w : NULL;
    if (!GTK_IS_CONTAINER(w)) return NULL;
    GList *l = gtk_container_get_children(GTK_CONTAINER(w)); GtkWidget *r = NULL; for (GList *i = l; i && !r; i = i->next) r = seek(i->data, name); g_list_free(l); return r;
}
static gboolean dim(gpointer w) { th_class(w, "found", 0); g_object_unref(w); return FALSE; }
static gboolean light(gpointer name) {
    GtkWidget *s = gtk_stack_get_visible_child(GTK_STACK(stack)), *in = gtk_bin_get_child(GTK_BIN(gtk_bin_get_child(GTK_BIN(s)))), *l = seek(in, name); int x, y; if (!l) return FALSE;
    if (gtk_widget_translate_coordinates(l, in, 0, 0, &x, &y)) gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(s)), MAX(y - 80, 0));
    th_class(l, "found", 1); g_timeout_add(1600, dim, g_object_ref(l)); return FALSE;
}
static void hit(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "n")); turn(finds[i].page); g_timeout_add(120, light, (gpointer)_(finds[i].name)); }
static void typed(GtkEntry *e, gpointer d) {
    (void)d; char *q = g_utf8_casefold(gtk_entry_get_text(e), -1); g_strstrip(q); gtk_stack_set_visible_child_name(GTK_STACK(pane), *q ? "hits" : "side"); th_empty(hits); char **w = g_strsplit(q, " ", 0);
    for (unsigned i = 0; *q && i < G_N_ELEMENTS(finds); i++) {
        if (!findable(i)) continue;
        const char *pn = ""; for (unsigned k = 0; k < G_N_ELEMENTS(pg); k++) if (!strcmp(pg[k].id, finds[i].page)) pn = _(pg[k].name);
        char *t = g_strdup_printf("%s %s %s %s", _(finds[i].name), finds[i].name, finds[i].more, pn), *c = g_utf8_casefold(t, -1); int y = 1; for (int k = 0; w[k]; k++) if (!strstr(c, w[k])) y = 0; g_free(t); g_free(c); if (!y) continue;
        GtkWidget *r = gtk_list_box_row_new(), *v = th_box(1, 0, 0); th_add(v, th_wrap(_(finds[i].name), NULL, 20), 0); if (strcmp(pn, _(finds[i].name))) th_add(v, th_label(pn, "tiny"), 0); gtk_container_add(GTK_CONTAINER(r), v); g_object_set_data(G_OBJECT(r), "n", GINT_TO_POINTER(i)); gtk_container_add(GTK_CONTAINER(hits), r);
    }
    GList *l = gtk_container_get_children(GTK_CONTAINER(hits)); if (*q && !l) { GtkWidget *r = gtk_list_box_row_new(); gtk_container_add(GTK_CONTAINER(r), th_label(_("Nothing by that name"), "dim")); gtk_widget_set_sensitive(r, FALSE); gtk_container_add(GTK_CONTAINER(hits), r); } g_list_free(l); gtk_widget_show_all(hits); g_strfreev(w); g_free(q);
}
static void enter(GtkEntry *e, gpointer d) { (void)e; (void)d; GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(hits), 0); if (r && gtk_widget_get_sensitive(GTK_WIDGET(r))) { gtk_list_box_select_row(GTK_LIST_BOX(hits), r); hit(NULL, r, NULL); } }
static gboolean key(GtkWidget *w, GdkEventKey *e, gpointer d) { (void)w; (void)d; GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(win)); if (e->keyval == GDK_KEY_f && e->state & GDK_CONTROL_MASK) { gtk_widget_grab_focus(srch); return TRUE; } if (e->keyval == GDK_KEY_Escape && *gtk_entry_get_text(GTK_ENTRY(srch))) { gtk_entry_set_text(GTK_ENTRY(srch), ""); return TRUE; }
    if (GTK_IS_EDITABLE(f) || GTK_IS_TEXT_VIEW(f) || !gtk_search_entry_handle_event(GTK_SEARCH_ENTRY(srch), (GdkEvent *)e)) return FALSE; gtk_entry_grab_focus_without_selecting(GTK_ENTRY(srch)); gtk_editable_set_position(GTK_EDITABLE(srch), -1); return TRUE; }        // whoever just starts typing is looking for something
// "power", or "power/Lock the screen" from the menu's search
static void called(const char *id) { const char *n = strchr(id, '/'); gtk_entry_set_text(GTK_ENTRY(srch), ""); turn(id); if (n) g_timeout_add(200, light, (gpointer)_(g_strdup(n + 1))); }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); g_set_prgname("thunder-settings"); th_only("thunder-settings", argv[1], called); th_style(); win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), _("Settings")); gtk_window_set_default_size(GTK_WINDOW(win), 900, 640); gtk_window_set_icon_name(GTK_WINDOW(win), "preferences-system"); th_class(win, "th", 1); g_signal_connect(win, "destroy", gtk_main_quit, NULL); g_signal_connect(win, "key-press-event", G_CALLBACK(key), NULL);
    GtkWidget *h = th_box(0, 0, 0), *v = th_box(1, 8, 0); gtk_container_add(GTK_CONTAINER(win), h); th_class(v, "side", 1); gtk_widget_set_size_request(v, 212, -1); th_add(h, v, 0); stack = th_add(h, gtk_stack_new(), 1); gtk_stack_set_homogeneous(GTK_STACK(stack), FALSE);
    srch = th_add(v, gtk_search_entry_new(), 0); gtk_entry_set_placeholder_text(GTK_ENTRY(srch), _("Search")); g_signal_connect(srch, "changed", G_CALLBACK(typed), NULL); g_signal_connect(srch, "activate", G_CALLBACK(enter), NULL);
    pane = th_add(v, gtk_stack_new(), 1); side = gtk_list_box_new(); hits = gtk_list_box_new(); gtk_stack_add_named(GTK_STACK(pane), th_scroll(side), "side"); gtk_stack_add_named(GTK_STACK(pane), th_scroll(hits), "hits"); g_signal_connect(hits, "row-activated", G_CALLBACK(hit), NULL);
    for (unsigned i = 0; i < G_N_ELEMENTS(pg); i++) { GtkWidget *b = th_box(0, 10, 0), *r = gtk_list_box_row_new(); th_add(b, th_icon(pg[i].icon, 18), 0); th_add(b, th_label(_(pg[i].name), NULL), 1); gtk_container_add(GTK_CONTAINER(r), b); gtk_container_add(GTK_CONTAINER(side), r); }
    g_signal_connect(side, "row-selected", G_CALLBACK(go), NULL); gtk_widget_show_all(win); if (argc > 1) called(argv[1]); if (!gtk_list_box_get_selected_row(GTK_LIST_BOX(side))) turn("net"); gtk_widget_grab_focus(GTK_WIDGET(gtk_list_box_get_selected_row(GTK_LIST_BOX(side)))); gtk_main(); return 0;
}
