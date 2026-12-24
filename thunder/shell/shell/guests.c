// Programs that keep running with their window closed. Each has an icon next to the network, or people think it's gone.
// They look for org.kde.StatusNotifierWatcher, and whoever answers to that gets to show them.
#include "desk.h"

struct guest { char *bus, *path, *menu, *tip; GtkWidget *b, *i; guint gone, sig, soon; int ismenu, dead, calls; };
static GDBusConnection *c; static GtkWidget *row; static GList *all; static GdkEvent *ev; static GtkWidget *up; static struct guest *ups;
#define ITEM "org.kde.StatusNotifierItem"
#define MENU_ "com.canonical.dbusmenu"

static void bye_(struct guest *g) { if (--g->calls || !g->dead) return; g_free(g->bus); g_free(g->path); g_free(g->menu); g_free(g->tip); g_free(g); }      // answers may still be on their way
static void ask(struct guest *g, const char *path, const char *iface, const char *what, GVariant *v, GAsyncReadyCallback f) { g->calls++; g_dbus_connection_call(c, g->bus, path, iface, what, v, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, f, g); }
static GVariant *answer(GObject *o, GAsyncResult *r) { return g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, NULL); }

// ---- the icon: a name, a file, or raw pixels in a few sizes
static GdkPixbuf *pixels(GVariant *v, int want) {
    GVariantIter it; int w, h, best = 0; GVariant *d, *pick = NULL; int pw = 0, ph = 0; if (!v) return NULL; g_variant_iter_init(&it, v);
    while (g_variant_iter_loop(&it, "(ii@ay)", &w, &h, &d)) { if (w < 1 || h < 1 || w > 512 || h > 512 || g_variant_get_size(d) != (gsize)w * (gsize)h * 4) continue; if (best && (best >= want ? w >= best || w < want : w <= best)) continue; best = pw = w; ph = h; g_clear_pointer(&pick, g_variant_unref); pick = g_variant_ref(d); }
    if (!pick) return NULL; gsize n; const guint8 *s = g_variant_get_fixed_array(pick, &n, 1); GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, pw, ph); guint8 *t = gdk_pixbuf_get_pixels(p); int st = gdk_pixbuf_get_rowstride(p);
    for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++, s += 4) { guint8 *q = t + y * st + x * 4; q[0] = s[1]; q[1] = s[2]; q[2] = s[3]; q[3] = s[0]; } g_variant_unref(pick); return p;
}
static void picture(struct guest *g, const char *name, const char *dir, GVariant *raw) {
    int k = gtk_widget_get_scale_factor(g->i), px = 16 * k; GdkPixbuf *p = NULL; GtkIconTheme *t = gtk_icon_theme_get_default(); char *f = name && *name == '/' ? g_strdup(name) : NULL;
    if (!f && name && *name && dir && *dir) for (int i = 0; i < 2 && !f; i++) { f = g_strdup_printf("%s/%s.%s", dir, name, i ? "svg" : "png"); if (access(f, R_OK)) g_clear_pointer(&f, g_free); }
    if (f) p = gdk_pixbuf_new_from_file_at_size(f, px, px, NULL); g_free(f); if (!p && name && *name) p = gtk_icon_theme_load_icon_for_scale(t, name, 16, k, GTK_ICON_LOOKUP_FORCE_SIZE, NULL); if (!p) p = pixels(raw, px); if (!p) p = gtk_icon_theme_load_icon_for_scale(t, "application-x-executable", 16, k, GTK_ICON_LOOKUP_FORCE_SIZE, NULL); if (!p) return;
    int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p); if (MAX(w, h) != px) { double z = (double)px / MAX(w, h); GdkPixbuf *q = gdk_pixbuf_scale_simple(p, MAX((int)(w * z), 1), MAX((int)(h * z), 1), GDK_INTERP_HYPER); g_object_unref(p); p = q; }
    cairo_surface_t *s = gdk_cairo_surface_create_from_pixbuf(p, k, NULL); gtk_image_set_from_surface(GTK_IMAGE(g->i), s); cairo_surface_destroy(s); g_object_unref(p);
}
static void known(GObject *o, GAsyncResult *r, gpointer d) {
    struct guest *g = d; GVariant *v = answer(o, r); if (v && !g->dead && g_variant_is_of_type(v, G_VARIANT_TYPE("(a{sv})"))) {
        GVariant *a = g_variant_get_child_value(v, 0), *raw = NULL, *tt; const char *st = "", *name = "", *dir = "", *title = "", *id = "", *m = NULL, *x = NULL; gboolean im = FALSE;
        g_variant_lookup(a, "Status", "&s", &st); int look = !strcmp(st, "NeedsAttention"); g_variant_lookup(a, "IconThemePath", "&s", &dir); g_variant_lookup(a, "Title", "&s", &title); g_variant_lookup(a, "Id", "&s", &id); g_variant_lookup(a, "ItemIsMenu", "b", &im);
        if (look) { g_variant_lookup(a, "AttentionIconName", "&s", &name); raw = g_variant_lookup_value(a, "AttentionIconPixmap", G_VARIANT_TYPE("a(iiay)")); } if (!*name && (!raw || !g_variant_n_children(raw))) { g_clear_pointer(&raw, g_variant_unref); g_variant_lookup(a, "IconName", "&s", &name); raw = g_variant_lookup_value(a, "IconPixmap", G_VARIANT_TYPE("a(iiay)")); }
        if (!g_variant_lookup(a, "Menu", "&o", &m)) g_variant_lookup(a, "Menu", "&s", &m); g_free(g->menu); g->menu = m && *m == '/' && strcmp(m, "/NO_DBUSMENU") ? g_strdup(m) : NULL; g->ismenu = im;
        if ((tt = g_variant_lookup_value(a, "ToolTip", G_VARIANT_TYPE("(sa(iiay)ss)")))) { g_variant_get_child(tt, 2, "&s", &x); } picture(g, name, dir, raw);
        g_free(g->tip); g->tip = g_strdup(x && *x ? x : *title ? title : id); gtk_widget_set_tooltip_text(g->b, g->tip); gtk_widget_set_visible(g->b, strcmp(st, "Passive") != 0); if (tt) g_variant_unref(tt); if (raw) g_variant_unref(raw); g_variant_unref(a);
    }
    if (v) g_variant_unref(v); bye_(g);
}
static gboolean pull(gpointer d) { struct guest *g = d; g->soon = 0; ask(g, g->path, "org.freedesktop.DBus.Properties", "GetAll", g_variant_new("(s)", ITEM), known); return FALSE; }
static void news(GDBusConnection *o, const char *s, const char *p, const char *i, const char *n, GVariant *v, gpointer d) { (void)o; (void)s; (void)p; (void)i; (void)n; (void)v; struct guest *g = d; if (!g->soon) g->soon = g_timeout_add(80, pull, g); }

// ---- its menu. The program says what's in it, we draw it
static void chose(GtkWidget *w, gpointer d) { struct guest *g = d; ask(g, g->menu, MENU_, "Event", g_variant_new("(isvu)", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "id")), "clicked", g_variant_new_int32(0), gtk_get_current_event_time()), (GAsyncReadyCallback)NULL); g->calls--; }
static int fill(struct guest *g, GtkWidget *m, GVariant *kids, int deep) {
    int n = 0, line = 0; gsize k = g_variant_n_children(kids); for (gsize i = 0; i < k && i < 100; i++) {
        GVariant *b = g_variant_get_child_value(kids, i), *e = g_variant_is_of_type(b, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant(b) : g_variant_ref(b); g_variant_unref(b); if (!g_variant_is_of_type(e, G_VARIANT_TYPE("(ia{sv}av)"))) { g_variant_unref(e); continue; }
        int id, on = 0; GVariant *a, *sub; g_variant_get(e, "(i@a{sv}@av)", &id, &a, &sub); const char *t = "", *l = "", *tg = ""; gboolean vis = TRUE, en = TRUE; g_variant_lookup(a, "type", "&s", &t); g_variant_lookup(a, "label", "&s", &l); g_variant_lookup(a, "toggle-type", "&s", &tg); g_variant_lookup(a, "visible", "b", &vis); g_variant_lookup(a, "enabled", "b", &en); g_variant_lookup(a, "toggle-state", "i", &on);
        if (vis && !strcmp(t, "separator")) line = n > 0; else if (vis && *l) {
            if (line) gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new()); line = 0; GtkWidget *w = *tg ? gtk_check_menu_item_new_with_mnemonic(l) : gtk_menu_item_new_with_mnemonic(l); if (*tg) { gtk_check_menu_item_set_draw_as_radio(GTK_CHECK_MENU_ITEM(w), !strcmp(tg, "radio")); gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(w), on == 1); }
            gtk_widget_set_sensitive(w, en); g_object_set_data(G_OBJECT(w), "id", GINT_TO_POINTER(id)); gtk_menu_shell_append(GTK_MENU_SHELL(m), w); n++;
            if (g_variant_n_children(sub) && deep < 4) { GtkWidget *s = gtk_menu_new(); fill(g, s, sub, deep + 1); gtk_menu_item_set_submenu(GTK_MENU_ITEM(w), s); } else g_signal_connect(w, "activate", G_CALLBACK(chose), g);
        }
        g_variant_unref(a); g_variant_unref(sub); g_variant_unref(e);
    }
    return n;
}
static void shut(GtkWidget *m, gpointer b) { (void)m; gtk_widget_set_has_tooltip(b, TRUE); }
static void laid(GObject *o, GAsyncResult *r, gpointer d) {
    struct guest *g = d; GVariant *v = answer(o, r); if (v && !g->dead && g_variant_is_of_type(v, G_VARIANT_TYPE("(u(ia{sv}av))"))) {
        GVariant *l = g_variant_get_child_value(v, 1), *k = g_variant_get_child_value(l, 2); GtkWidget *m = gtk_menu_new(); th_class(m, "th", 1); unpop(); if (up) gtk_menu_popdown(GTK_MENU(up));
        if (fill(g, m, k, 0)) { gtk_widget_set_has_tooltip(g->b, FALSE); g_signal_connect_object(m, "hide", G_CALLBACK(shut), g->b, 0); up = m; ups = g; g_object_add_weak_pointer(G_OBJECT(m), (gpointer *)&up); gtk_menu_attach_to_widget(GTK_MENU(m), g->b, NULL); g_signal_connect(m, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL); gtk_widget_show_all(m); gtk_menu_popup_at_widget(GTK_MENU(m), g->b, GDK_GRAVITY_NORTH_EAST, GDK_GRAVITY_SOUTH_EAST, ev); } else { g_object_ref_sink(m); g_object_unref(m); } g_variant_unref(k); g_variant_unref(l);
    }
    if (v) g_variant_unref(v); bye_(g);
}
static void ready(GObject *o, GAsyncResult *r, gpointer d) { struct guest *g = d; GVariant *v = answer(o, r); if (v) g_variant_unref(v); if (!g->dead && g->menu) ask(g, g->menu, MENU_, "GetLayout", g_variant_new("(ii@as)", 0, -1, g_variant_new_strv(NULL, 0)), laid); bye_(g); }
static void menu(struct guest *g) { if (g->menu) ask(g, g->menu, MENU_, "AboutToShow", g_variant_new("(i)", 0), ready); }
static void did(GObject *o, GAsyncResult *r, gpointer d) { struct guest *g = d; GVariant *v = answer(o, r); if (v) g_variant_unref(v); else if (!g->dead) menu(g); bye_(g); }      // some have nothing but a menu
static gboolean press(GtkWidget *w, GdkEventButton *e, gpointer d) {
    (void)w; struct guest *g = d; if (e->type != GDK_BUTTON_PRESS) return TRUE; if (ev) gdk_event_free(ev); ev = gdk_event_copy((GdkEvent *)e); int x = (int)e->x_root, y = (int)e->y_root;
    if (e->button == 1 && !(g->ismenu && g->menu)) ask(g, g->path, ITEM, "Activate", g_variant_new("(ii)", x, y), did); else if (e->button == 2) ask(g, g->path, ITEM, "SecondaryActivate", g_variant_new("(ii)", x, y), did); else if (g->menu) menu(g); else ask(g, g->path, ITEM, "ContextMenu", g_variant_new("(ii)", x, y), did); return TRUE;
}

// ---- who's here
static GVariant *names(void) { GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("as")); for (GList *l = all; l; l = l->next) { struct guest *g = l->data; char *s = g_strconcat(g->bus, g->path, NULL); g_variant_builder_add(&b, "s", s); g_free(s); } return g_variant_builder_end(&b); }
static void say(const char *sig, struct guest *g) { char *s = g_strconcat(g->bus, g->path, NULL); g_dbus_connection_emit_signal(c, NULL, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", sig, g_variant_new("(s)", s), NULL); g_free(s); }
static void left(GDBusConnection *o, const char *n, gpointer d) { (void)o; (void)n; struct guest *g = d; if (g->dead) return; g->dead = 1; all = g_list_remove(all, g); if (up && ups == g) gtk_widget_destroy(up); g_dbus_connection_signal_unsubscribe(c, g->sig); if (g->soon) g_source_remove(g->soon); g_bus_unwatch_name(g->gone); gtk_widget_destroy(g->b); say("StatusNotifierItemUnregistered", g); bye_(g); }
static void come(const char *bus, const char *path) {
    for (GList *l = all; l; l = l->next) { struct guest *g = l->data; if (!strcmp(g->bus, bus) && !strcmp(g->path, path)) { pull(g); return; } } if (g_list_length(all) >= 24) return;
    struct guest *g = g_new0(struct guest, 1); g->calls = 1; g->bus = g_strdup(bus); g->path = g_strdup(path); g->b = gtk_button_new(); g->i = gtk_image_new(); gtk_container_add(GTK_CONTAINER(g->b), g->i); gtk_widget_show(g->i); th_add(row, g->b, 0); g_signal_connect(g->b, "button-press-event", G_CALLBACK(press), g);
    all = g_list_append(all, g); g->sig = g_dbus_connection_signal_subscribe(c, bus, ITEM, NULL, path, NULL, G_DBUS_SIGNAL_FLAGS_NONE, news, g, NULL); g->gone = g_bus_watch_name_on_connection(c, bus, G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, left, g, NULL); pull(g); say("StatusNotifierItemRegistered", g);
}
static void method(GDBusConnection *o, const char *who, const char *p, const char *i, const char *m, GVariant *v, GDBusMethodInvocation *r, gpointer d) {
    (void)o; (void)p; (void)i; (void)d; const char *s; g_variant_get(v, "(&s)", &s); if (!strcmp(m, "RegisterStatusNotifierItem")) { if (*s == '/') { if (g_variant_is_object_path(s)) come(who, s); } else if (g_dbus_is_name(s)) come(s, "/StatusNotifierItem"); } g_dbus_method_invocation_return_value(r, NULL);
}
static GVariant *prop(GDBusConnection *o, const char *who, const char *p, const char *i, const char *n, GError **e, gpointer d) { (void)o; (void)who; (void)p; (void)i; (void)e; (void)d; return *n == 'R' ? names() : *n == 'I' ? g_variant_new_boolean(TRUE) : g_variant_new_int32(0); }
static const char xml[] = "<node><interface name='org.kde.StatusNotifierWatcher'><method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method><method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method><property name='RegisteredStatusNotifierItems' type='as' access='read'/><property name='IsStatusNotifierHostRegistered' type='b' access='read'/><property name='ProtocolVersion' type='i' access='read'/><signal name='StatusNotifierItemRegistered'><arg type='s'/></signal><signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal><signal name='StatusNotifierHostRegistered'/></interface></node>";
// Whoever was here before the panel was. Not everybody says hello twice
static void before(GObject *o, GAsyncResult *r, gpointer d) {
    (void)d; GVariant *v = answer(o, r); if (!v || !g_variant_is_of_type(v, G_VARIANT_TYPE("(as)"))) return; GVariantIter *i; const char *n; g_variant_get(v, "(as)", &i); while (g_variant_iter_next(i, "&s", &n)) if (g_str_has_prefix(n, "org.kde.StatusNotifierItem-") || g_str_has_prefix(n, "org.freedesktop.StatusNotifierItem-")) come(n, "/StatusNotifierItem"); g_variant_iter_free(i); g_variant_unref(v);
}
GtkWidget *mkguests(void) {
    static const GDBusInterfaceVTable t = { method, prop, NULL, { 0 } }; row = th_box(0, 0, 0); if (!(c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL))) return row;
    GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(xml, NULL); g_dbus_connection_register_object(c, "/StatusNotifierWatcher", n->interfaces[0], &t, NULL, NULL, NULL); g_dbus_node_info_unref(n); g_bus_own_name_on_connection(c, "org.kde.StatusNotifierWatcher", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
    g_dbus_connection_call(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, before, NULL); return row;
}
