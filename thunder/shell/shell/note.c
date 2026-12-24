// Notifications: a card in the corner for now, a line behind the clock for later.
#include "desk.h"

struct note { guint id; char *app, *sum, *body, *icon, *run, *to; char **acts; GdkPixbuf *pic; gint64 at; int seen; GtkWidget *card; guint t; int ms; };
static GQueue all = G_QUEUE_INIT; static guint nid; static GtkWidget *win, *box, *lst; static GDBusConnection *bus; static int fresh;
static void nfree(struct note *n) { if (n->t) g_source_remove(n->t); g_free(n->app); g_free(n->sum); g_free(n->body); g_free(n->icon); g_free(n->run); g_free(n->to); g_strfreev(n->acts); g_clear_object(&n->pic); g_free(n); }
static struct note *find(guint id) { for (GList *l = all.head; l; l = l->next) if (((struct note *)l->data)->id == id) return l->data; return NULL; }
static void tell(struct note *n, const char *sig, GVariant *v) { if (bus && n->to) g_dbus_connection_emit_signal(bus, n->to, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", sig, v, NULL); else g_variant_unref(g_variant_ref_sink(v)); }
static void uncard(struct note *n) { if (n->t) g_source_remove(n->t); n->t = 0; GtkWidget *c = n->card; n->card = NULL; if (c) gtk_widget_destroy(c); GList *l = box ? gtk_container_get_children(GTK_CONTAINER(box)) : NULL; if (!l && win) gtk_widget_hide(win); g_list_free(l); }
static void drop(struct note *n, int why) { uncard(n); if (!n->seen) fresh--; tell(n, "NotificationClosed", g_variant_new("(uu)", n->id, why)); g_queue_remove(&all, n); nfree(n); marked(); }
static gboolean late(gpointer d) { struct note *n = d; n->t = 0; uncard(n); return FALSE; }
// A click: the program gets told, or what came along with it gets run
static void open_(struct note *n) { int has = 0; for (int i = 0; n->acts && n->acts[i] && n->acts[i + 1]; i += 2) has |= !strcmp(n->acts[i], "default"); if (has) tell(n, "ActionInvoked", g_variant_new("(us)", n->id, "default")); if (n->run) th_run(n->run); drop(n, 2); }
static gboolean click(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)w; if (e->button == 1) open_(d); else drop(d, 2); return TRUE; }
static void act(GtkWidget *w, gpointer d) { struct note *n = d; tell(n, "ActionInvoked", g_variant_new("(us)", n->id, g_object_get_data(G_OBJECT(w), "act"))); drop(n, 2); }
static gboolean over(GtkWidget *w, GdkEventCrossing *e, gpointer d) { (void)w; struct note *n = d; if (e->detail == GDK_NOTIFY_INFERIOR) return FALSE; if (n->t) g_source_remove(n->t); n->t = e->type == GDK_LEAVE_NOTIFY && n->ms ? g_timeout_add(n->ms, late, n) : 0; return FALSE; }

// Links and pictures are allowed in there, and Pango knows neither
static GtkWidget *words(const char *s, const char *cls, int chars, int lines) {
    static GRegex *r; if (!r) r = g_regex_new("</?(a|img)\\b[^>]*>", G_REGEX_CASELESS, 0, NULL); char *t = g_regex_replace_literal(r, s, -1, 0, "", 0, NULL); GtkWidget *l = th_wrap("", cls, chars); if (t && pango_parse_markup(t, -1, 0, NULL, NULL, NULL, NULL)) gtk_label_set_markup(GTK_LABEL(l), t); else gtk_label_set_text(GTK_LABEL(l), t ? t : s); g_free(t);
    if (lines) { gtk_label_set_lines(GTK_LABEL(l), lines); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END); } return l;
}
static GtkWidget *face(struct note *n, int px) {
    if (n->pic) { int w = gdk_pixbuf_get_width(n->pic), h = gdk_pixbuf_get_height(n->pic); double k = (double)px / MAX(MAX(w, h), 1); GdkPixbuf *p = gdk_pixbuf_scale_simple(n->pic, MAX((int)(w * k), 1), MAX((int)(h * k), 1), GDK_INTERP_BILINEAR); GtkWidget *i = gtk_image_new_from_pixbuf(p); g_object_unref(p); return i; }
    if (!n->icon || !*n->icon) return NULL; char *f = g_str_has_prefix(n->icon, "file://") ? g_filename_from_uri(n->icon, NULL, NULL) : *n->icon == '/' ? g_strdup(n->icon) : NULL; if (!f) return th_icon(n->icon, px);
    int z = n->run && g_str_has_prefix(n->run, "xdg-open") && *n->icon == '/' ? px * 9 / 4 : px; GdkPixbuf *p = gdk_pixbuf_new_from_file_at_size(f, z, z, NULL); GtkWidget *i = p ? gtk_image_new_from_pixbuf(p) : NULL; g_clear_object(&p); g_free(f); return i;
}
static void card(struct note *n) {
    if (!win) { win = layer(GTK_LAYER_SHELL_LAYER_OVERLAY, 0, 0, 1, 1, 0); seethrough(win); box = th_box(1, 8, 12); gtk_container_add(GTK_CONTAINER(win), box); gtk_widget_show(box); }
    GtkWidget *e = n->card = gtk_event_box_new(), *h = th_box(0, 12, 0), *v = th_box(1, 3, 0), *i = face(n, 32), *a = NULL; th_class(h, "note", 1); gtk_widget_set_size_request(h, 330, -1); if (i) { gtk_widget_set_valign(i, GTK_ALIGN_START); th_add(h, i, 0); } th_add(h, v, 1); th_add(v, words(n->sum, "b", 36, 2), 0); if (*n->body) th_add(v, words(n->body, NULL, 42, 6), 0);
    for (int k = 0; n->acts && n->acts[k] && n->acts[k + 1]; k += 2) if (strcmp(n->acts[k], "default") && *n->acts[k + 1]) { if (!a) { a = th_add(v, th_box(0, 6, 0), 0); gtk_widget_set_margin_top(a, 6); } GtkWidget *b = th_add(a, th_button(n->acts[k + 1], NULL, act, n), 0); g_object_set_data_full(G_OBJECT(b), "act", g_strdup(n->acts[k]), g_free); }
    gtk_container_add(GTK_CONTAINER(e), h); gtk_widget_add_events(e, GDK_BUTTON_PRESS_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK); g_signal_connect(e, "button-press-event", G_CALLBACK(click), n); g_signal_connect(e, "enter-notify-event", G_CALLBACK(over), n); g_signal_connect(e, "leave-notify-event", G_CALLBACK(over), n); th_add(box, e, 0); gtk_widget_show_all(e); gtk_widget_show(win); if (n->ms) n->t = g_timeout_add(n->ms, late, n);
    int k = 0; for (GList *l = all.head; l; l = l->next) if (((struct note *)l->data)->card && ++k > 4) uncard(l->data);      // four at a time is plenty
}
static int inlist(const char *key, const char *app) { char *m = th_get(key, ""), *a = g_strdup_printf(";%s", m), *b = g_strdup_printf(";%s;", app); int r = strstr(a, b) != NULL; g_free(m); g_free(a); g_free(b); return r; }
// Settings wants to know who there is to silence
static void meet(const char *app) { char *f = th_data("notifiers"), *t = th_file(f), *a = g_strdup_printf("\n%s", t), *b = g_strdup_printf("\n%s\n", app); if (!strstr(a, b)) { char *n = g_strdup_printf("%s%s\n", t, app); g_file_set_contents(f, n, -1, NULL); g_free(n); } g_free(f); g_free(t); g_free(a); g_free(b); }
static void add(struct note *n, int loud, int ms) {
    if (inlist("mutes", n->app)) { nfree(n); return; } meet(n->app); int stay = th_num("stay", 5); n->ms = ms > 0 ? MAX(ms, 2000) : ms == 0 || loud ? 0 : stay * 1000; n->at = g_get_real_time(); g_queue_push_head(&all, n); fresh++; if (popped(CLOCK)) unpop();
    while (all.length > 50) { struct note *o = all.tail->data; if (!o->seen) fresh--; uncard(o); g_queue_remove(&all, o); nfree(o); } if (!th_num("quiet", 0) || loud) card(n); marked();
}
static void put(const char *title, const char *text, const char *icon, const char *run, int ms) { struct note *n = g_new0(struct note, 1); n->id = ++nid; n->app = g_strdup("ThunderOS"); n->sum = g_markup_escape_text(title, -1); n->body = g_markup_escape_text(text ? text : "", -1); n->icon = g_strdup(icon); n->run = g_strdup(run); add(n, 0, ms); }
void notify(const char *title, const char *text, const char *icon, const char *run) { put(title, text, icon, run, -1); }
int unread(void) { return fresh; }
void setquiet(int on) { th_set("quiet", on ? "1" : "0"); marked(); }
void notesagain(void) { marked(); }

// ---- the list behind the clock
static void wipe(GtkWidget *w, gpointer d) { (void)w; (void)d; while (all.head) drop(all.head->data, 2); unpop(); }
static void pick(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; struct note *n = find(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(r), "id"))); unpop(); if (n) open_(n); }
static void cross(GtkWidget *w, gpointer d) { struct note *n = find(GPOINTER_TO_UINT(d)); GtkWidget *r = gtk_widget_get_ancestor(w, GTK_TYPE_LIST_BOX_ROW); if (n) drop(n, 2); if (r) gtk_widget_destroy(r); }
static void quiet(int on, gpointer d) { (void)d; setquiet(on); }
static char *ago(gint64 at) { int m = (int)((g_get_real_time() - at) / 60000000); if (m < 1) return g_strdup(_("now")); if (m < 60) return g_strdup_printf(_("%d min"), m); if (m < 1440) return g_strdup_printf(_("%d h"), m / 60); return g_strdup_printf(_("%d d"), m / 1440); }
void notelist(GtkWidget *b) {
    for (GList *l = all.head; l; l = l->next) uncard(l->data);      // they're all in here now
    GtkWidget *h = th_add(b, th_box(0, 10, 12), 0), *s; th_add(h, th_label(_("Do not disturb"), NULL), 1); th_end(h, th_switch(th_num("quiet", 0), quiet, NULL)); th_add(b, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0);
    if (!all.head) { GtkWidget *l = th_add(b, th_label(_("Nothing new"), "dim"), 0); g_object_set(l, "margin", 14, NULL); return; }
    lst = gtk_list_box_new(); g_object_set(lst, "margin", 6, NULL); gtk_list_box_set_selection_mode(GTK_LIST_BOX(lst), GTK_SELECTION_NONE); g_signal_connect(lst, "row-activated", G_CALLBACK(pick), NULL); s = th_add(b, th_scroll(lst), 0); gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(s), TRUE); gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(s), 260);
    for (GList *l = all.head; l; l = l->next) {
        struct note *n = l->data; GtkWidget *r = gtk_list_box_row_new(), *g = th_box(0, 10, 0), *v = th_box(1, 1, 0), *i = face(n, 20), *x, *t; char *a = ago(n->at); th_class(g, "app", 1); if (i) { gtk_widget_set_valign(i, GTK_ALIGN_START); th_add(g, i, 0); } th_add(g, v, 1); th_add(v, words(n->sum, NULL, 30, 1), 0); if (*n->body) th_add(v, words(n->body, "tiny", 38, 2), 0);
        x = th_tool("window-close-symbolic", _("Remove"), cross, GUINT_TO_POINTER(n->id)); gtk_widget_set_valign(x, GTK_ALIGN_START); th_end(g, x); t = th_end(g, th_label(a, "tiny")); gtk_widget_set_valign(t, GTK_ALIGN_START); gtk_widget_set_margin_top(t, 3); g_free(a); g_object_set_data(G_OBJECT(r), "id", GUINT_TO_POINTER(n->id)); gtk_container_add(GTK_CONTAINER(r), g); gtk_container_add(GTK_CONTAINER(lst), r); n->seen = 1;
    }
    fresh = 0; s = th_add(b, th_button(_("Clear all"), "flat", wipe, NULL), 0); th_class(s, "line", 1); gtk_widget_set_halign(s, GTK_ALIGN_START); g_object_set(s, "margin-start", 4, "margin-bottom", 8, NULL);
}

// ---- the bus everybody sends them over
static const char xml[] = "<node><interface name='org.freedesktop.Notifications'><method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/><arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='out'/></method><method name='CloseNotification'><arg type='u' direction='in'/></method><method name='GetCapabilities'><arg type='as' direction='out'/></method><method name='GetServerInformation'><arg type='s' direction='out'/><arg type='s' direction='out'/><arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "<signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal><signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal></interface></node>";
static GdkPixbuf *picture(GVariant *h) {
    static const char *const k[] = { "image-data", "image_data", "icon_data" }; GVariant *v = NULL; for (int i = 0; i < 3 && !v; i++) v = g_variant_lookup_value(h, k[i], G_VARIANT_TYPE("(iiibiiay)")); if (!v) return NULL;
    int w, ht, st, al, bp, ch; gsize n; GVariant *b; g_variant_get(v, "(iiibii@ay)", &w, &ht, &st, &al, &bp, &ch, &b); const guchar *p = g_variant_get_fixed_array(b, &n, 1); GdkPixbuf *r = NULL;
    if (w > 0 && ht > 0 && w < 4096 && ht < 4096 && bp == 8 && ch == (al ? 4 : 3) && st >= w * ch && n >= (gsize)st * (gsize)(ht - 1) + (gsize)(w * ch)) { GdkPixbuf *t = gdk_pixbuf_new_from_data(p, GDK_COLORSPACE_RGB, al, 8, w, ht, st, NULL, NULL); r = gdk_pixbuf_copy(t); g_object_unref(t); } g_variant_unref(b); g_variant_unref(v); return r;
}
static void call(GDBusConnection *c, const char *s, const char *p, const char *i, const char *m, GVariant *a, GDBusMethodInvocation *v, gpointer d) {
    (void)c; (void)p; (void)i; (void)d;
    if (!strcmp(m, "Notify")) {
        const char *app, *ic, *su, *bo, *e, *im; int ms; guint old; char **ac; GVariant *h; guchar ur = 1; g_variant_get(a, "(&su&s&s&s^as@a{sv}i)", &app, &old, &ic, &su, &bo, &ac, &h, &ms); g_variant_lookup(h, "urgency", "y", &ur); struct note *n = g_new0(struct note, 1), *o = old ? find(old) : NULL; if (o) { uncard(o); if (!o->seen) fresh--; g_queue_remove(&all, o); nfree(o); }
        n->id = o ? old : ++nid; n->to = g_strdup(s); n->sum = g_markup_escape_text(su, -1); n->body = g_strdup(bo); n->acts = ac; n->pic = picture(h); if (!g_variant_lookup(h, "image-path", "&s", &im)) im = NULL;
        int shot = !strcmp(app, "screenshot") && *bo == '/' && g_str_has_suffix(bo, ".png") && !access(bo, R_OK); if (shot) { char *q = g_shell_quote(bo), *w = g_strconcat(g_get_home_dir(), "/", NULL); n->run = g_strdup_printf("xdg-open %s", q); im = bo; g_free(n->body); n->body = g_strdup(g_str_has_prefix(bo, w) ? bo + strlen(w) : bo); g_free(q); g_free(w); }          // a click opens the picture
        GDesktopAppInfo *x = NULL; if (g_variant_lookup(h, "desktop-entry", "&s", &e)) { char *f = g_strconcat(e, ".desktop", NULL); x = g_desktop_app_info_new(f); g_free(f); } n->app = g_strdup(x ? g_app_info_get_id(G_APP_INFO(x)) : !*app || shot || !strcmp(app, "notify-send") ? "ThunderOS" : app);
        GIcon *g = x ? g_app_info_get_icon(G_APP_INFO(x)) : NULL; n->icon = im && *im ? g_strdup(im) : *ic ? g_strdup(ic) : g ? g_icon_to_string(g) : NULL; g_clear_object(&x); g_variant_unref(h); guint id = n->id; add(n, ur > 1, ms); g_dbus_method_invocation_return_value(v, g_variant_new("(u)", id));
    } else if (!strcmp(m, "CloseNotification")) { guint id; g_variant_get(a, "(u)", &id); struct note *n = find(id); if (n) drop(n, 3); g_dbus_method_invocation_return_value(v, NULL); }
    else if (!strcmp(m, "GetCapabilities")) { const char *k[] = { "body", "body-markup", "actions", "icon-static", "persistence", NULL }; g_dbus_method_invocation_return_value(v, g_variant_new("(^as)", k)); }
    else g_dbus_method_invocation_return_value(v, g_variant_new("(ssss)", "ThunderOS", "ThunderOS", "1.1", "1.2"));
}
static void got(GDBusConnection *c, const char *n, gpointer d) { (void)n; (void)d; static const GDBusInterfaceVTable t = { call, NULL, NULL, { 0 } }; bus = c; GDBusNodeInfo *x = g_dbus_node_info_new_for_xml(xml, NULL); if (x) g_dbus_connection_register_object(c, "/org/freedesktop/Notifications", x->interfaces[0], &t, NULL, NULL, NULL); }

// ---- news from init and the kernel: files in /run/thunder/news. Title, text, and maybe open= or run=
#define NEWS "/run/thunder/news"
static GHashTable *known; static GFileMonitor *mon;
static const char head[] = "Your files and settings are where they were. These have to be installed again: ";
static char *said(const char *s) {      // two of them have names in them: whoever ate all the memory, and what a new stick is missing
    static const char tail[] = " used the most, so it had to close."; if (g_str_has_prefix(s, head)) return g_strdup_printf(_("Your files and settings are where they were. These have to be installed again: %s"), s + strlen(head)); if (!g_str_has_suffix(s, tail)) return g_strdup(_(s));
    char *w = g_strndup(s, strlen(s) - strlen(tail)), *r = g_strdup_printf(_("%s used the most, so it had to close."), _(w)); g_free(w); return r;
}
static void news(void) {
    GDir *o = g_dir_open(NEWS, 0, NULL); const char *n; GPtrArray *a = g_ptr_array_new_with_free_func(g_free); while (o && (n = g_dir_read_name(o))) if (*n != '.' && !g_hash_table_contains(known, n)) g_ptr_array_add(a, g_strdup(n)); if (o) g_dir_close(o); g_ptr_array_sort_values(a, (GCompareFunc)strcmp);
    for (guint i = 0; i < a->len; i++) { char *p = g_build_filename(NEWS, a->pdata[i], NULL), *t = th_file(p), **l = g_strsplit(t, "\n", 4), *run = NULL; if (*t) { g_hash_table_add(known, g_strdup(a->pdata[i])); if (l[0] && l[1] && l[2]) { if (g_str_has_prefix(l[2], "run=")) run = g_strdup(l[2] + 4); else if (g_str_has_prefix(l[2], "open=")) { char *q = g_shell_quote(l[2] + 5); run = g_strdup_printf("xdg-open %s", q); g_free(q); } } if (!run && l[0] && l[1] && g_str_has_prefix(l[1], head)) run = g_strdup("thunder-settings updates"); char *s = l[0] && l[1] && *l[1] ? said(l[1]) : g_strdup(""); put(*l[0] ? _(l[0]) : "ThunderOS", s, "dialog-information", run, 15000); g_free(s); } g_free(run); g_strfreev(l); g_free(t); g_free(p); }
    g_ptr_array_unref(a);
}
static gboolean soon(gpointer d) { (void)d; news(); return FALSE; }
static void stir(GFileMonitor *m, GFile *f, GFile *o, GFileMonitorEvent e, gpointer d) { (void)m; (void)f; (void)o; (void)d; if (e == G_FILE_MONITOR_EVENT_CREATED || e == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT || e == G_FILE_MONITOR_EVENT_RENAMED || e == G_FILE_MONITOR_EVENT_MOVED_IN) g_timeout_add(120, soon, NULL); }
static gboolean watch(gpointer d) { (void)d; if (mon || access(NEWS, F_OK)) return !mon; GFile *f = g_file_new_for_path(NEWS); mon = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL); if (mon) g_signal_connect(mon, "changed", G_CALLBACK(stir), NULL); g_object_unref(f); news(); return FALSE; }
void mknotes(void) { known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.Notifications", G_BUS_NAME_OWNER_FLAGS_REPLACE, got, NULL, NULL, NULL, NULL); if (watch(NULL)) g_timeout_add_seconds(5, watch, NULL); }
