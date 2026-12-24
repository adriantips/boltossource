// The left half of the panel: programs you keep there, and a button for every window.
#include "desk.h"
#include "toplevel.h"

struct win { struct zwlr_foreign_toplevel_handle_v1 *h; char *title, *app; int act, min, kid, off; GtkWidget *b, *l; };
static GtkWidget *kept, *tasks, *room; static GList *wins; static struct zwlr_foreign_toplevel_manager_v1 *mgr;
static GDesktopAppInfo *appof(const char *id) {
    if (!id || !*id) return NULL;
    char *f = g_strconcat(id, ".desktop", NULL); GDesktopAppInfo *a = g_desktop_app_info_new(f); g_free(f); if (a) return a;
    // Some windows go by a name of their own. The menu entry says which: StartupWMClass
    GList *all = g_app_info_get_all(); for (GList *i = all; i && !a; i = i->next) { const char *c = g_desktop_app_info_get_startup_wm_class(i->data); if (c && !g_ascii_strcasecmp(c, id)) a = g_object_ref(i->data); } g_list_free_full(all, g_object_unref); if (a) return a;
    // Still nothing: whatever sounds like it, but not an entry that hides
    char ***m = g_desktop_app_info_search(id); for (int i = 0; m[i]; i++) { for (int j = 0; m[i][j] && !a; j++) if ((a = g_desktop_app_info_new(m[i][j])) && g_desktop_app_info_get_nodisplay(a)) g_clear_object(&a); g_strfreev(m[i]); } g_free(m); return a;
}
static void click(GtkWidget *b, gpointer d) { (void)b; struct win *w = d; if (w->act && !w->min) zwlr_foreign_toplevel_handle_v1_set_minimized(w->h); else { zwlr_foreign_toplevel_handle_v1_unset_minimized(w->h); zwlr_foreign_toplevel_handle_v1_activate(w->h, seat); } }
static void shut(gpointer h) { for (GList *l = wins; l; l = l->next) if (((struct win *)l->data)->h == h) zwlr_foreign_toplevel_handle_v1_close(h); }
static gboolean press(GtkWidget *b, GdkEventButton *e, gpointer d) {
    struct win *w = d; if (e->button == 2) { shut(w->h); return TRUE; } if (e->button != 3) return FALSE;
    GDesktopAppInfo *a = appof(w->app); pinmenu(a ? g_app_info_get_id(G_APP_INFO(a)) : NULL, b, (GdkEvent *)e, shut, w->h); g_clear_object(&a); return TRUE;
}
// When it gets crowded the names go and the icons stay
static void fit(void) {
    int n = 0, W = gtk_widget_get_allocated_width(room), tight; for (GList *l = wins; l; l = l->next) if (((struct win *)l->data)->b) n++; tight = n && W > 1 && W / n < 96;
    for (GList *l = wins; l; l = l->next) { struct win *w = l->data; if (w->b) { gtk_widget_set_visible(w->l, !tight); gtk_label_set_max_width_chars(GTK_LABEL(w->l), n && W / n > 190 ? 20 : 11); } }
}
static gboolean fitlater(gpointer d) { (void)d; fit(); return FALSE; }
static void sized(GtkWidget *w, GdkRectangle *a, gpointer d) { (void)w; (void)d; static int was; if (a->width != was) { was = a->width; g_idle_add(fitlater, NULL); } }

static void h_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) { (void)h; struct win *w = d; g_free(w->title); w->title = g_strdup(t); }
static void h_app(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) { (void)h; struct win *w = d; g_free(w->app); w->app = g_strdup(t); }
static void h_out(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; }
static void h_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *a) { (void)h; struct win *w = d; w->act = w->min = 0; uint32_t *s; wl_array_for_each(s, a) { if (*s == 2) w->act = 1; if (*s == 1) w->min = 1; } }
static void h_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)h; struct win *w = d;
    if (w->kid) { if (w->b) gtk_widget_destroy(w->b); w->b = NULL; return; }
    if (!w->b) {
        GDesktopAppInfo *a = appof(w->app); GIcon *ic = a ? g_app_info_get_icon(G_APP_INFO(a)) : NULL; GtkWidget *i = ic ? gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_MENU) : th_icon("application-x-executable", 18), *x = th_box(0, 8, 0); gtk_image_set_pixel_size(GTK_IMAGE(i), 18);
        w->l = th_label("", NULL); gtk_label_set_ellipsize(GTK_LABEL(w->l), PANGO_ELLIPSIZE_END); gtk_label_set_width_chars(GTK_LABEL(w->l), 4); gtk_label_set_max_width_chars(GTK_LABEL(w->l), 20); th_add(x, i, 0); th_add(x, w->l, 1);
        w->b = gtk_button_new(); hint(w->b, NULL); gtk_container_add(GTK_CONTAINER(w->b), x); g_signal_connect(w->b, "clicked", G_CALLBACK(click), w); g_signal_connect(w->b, "button-press-event", G_CALLBACK(press), w); gtk_box_pack_start(GTK_BOX(tasks), w->b, 0, 1, 0); gtk_widget_show_all(w->b); g_clear_object(&a); fit();
    }
    gtk_label_set_text(GTK_LABEL(w->l), w->title && *w->title ? w->title : w->app ? w->app : ""); gtk_widget_set_tooltip_text(w->b, w->title); th_class(w->b, "open", 1); th_class(w->b, "on", w->act && !w->min); gtk_widget_set_opacity(w->b, w->min ? .6 : 1);
}
static void h_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) { struct win *w = d; if (w->b) gtk_widget_destroy(w->b); wins = g_list_remove(wins, w); zwlr_foreign_toplevel_handle_v1_destroy(h); g_free(w->title); g_free(w->app); g_free(w); fit(); }
static void h_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) { (void)h; ((struct win *)d)->kid = p != NULL; }      // a dialog: its window is on the panel already
static const struct zwlr_foreign_toplevel_handle_v1_listener hl = { h_title, h_app, h_out, h_out, h_state, h_done, h_closed, h_parent };
static void m_top(void *d, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)d; (void)m; struct win *w = g_new0(struct win, 1); w->h = h; wins = g_list_append(wins, w); zwlr_foreign_toplevel_handle_v1_add_listener(h, &hl, w); }
static void m_fin(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener ml = { m_top, m_fin };
void tops(struct wl_registry *r, uint32_t n, uint32_t v) { mgr = wl_registry_bind(r, n, &zwlr_foreign_toplevel_manager_v1_interface, MIN(v, 3)); zwlr_foreign_toplevel_manager_v1_add_listener(mgr, &ml, NULL); }
void focus(const char *app) { for (GList *l = wins; l; l = l->next) { struct win *w = l->data; if (!w->app || strcmp(w->app, app)) continue; if (w->min) zwlr_foreign_toplevel_handle_v1_unset_minimized(w->h); zwlr_foreign_toplevel_handle_v1_activate(w->h, seat); } }
int closeall(void) { int n = 0; for (GList *l = wins; l; l = l->next) { zwlr_foreign_toplevel_handle_v1_close(((struct win *)l->data)->h); n++; } return n; }
char *stillopen(void) { if (!wins) return NULL; GString *s = g_string_new(NULL); for (GList *l = wins; l; l = l->next) { struct win *w = l->data; if (w->kid) continue; g_string_append_printf(s, "%s%s", s->len ? "\n" : "", w->title && *w->title ? w->title : w->app ? w->app : "?"); } return g_string_free(s, FALSE); }

static void start(GtkWidget *w, gpointer d) { (void)w; GDesktopAppInfo *a = g_desktop_app_info_new(d); if (a) { launch(G_APP_INFO(a)); g_object_unref(a); } }
static gboolean pinpress(GtkWidget *b, GdkEventButton *e, gpointer id) { if (e->button != 3) return FALSE; GtkWidget *m = b; pinmenu(id, m, (GdkEvent *)e, NULL, NULL); return TRUE; }
static void lose(gpointer d, GClosure *c) { (void)c; g_free(d); }
void pins(void) {
    th_empty(kept); char *l = th_get("pins", "firefox-esr.desktop;thunar.desktop;thunder-store.desktop;foot.desktop"), **p = g_strsplit(l, ";", 0); g_free(l);
    for (int i = 0; p[i]; i++) {
        GDesktopAppInfo *a = *p[i] ? g_desktop_app_info_new(p[i]) : NULL; if (!a) continue; GIcon *ic = g_app_info_get_icon(G_APP_INFO(a)); GtkWidget *im = ic ? gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_MENU) : th_icon("application-x-executable", 20), *b = gtk_button_new(); gtk_image_set_pixel_size(GTK_IMAGE(im), 20); gtk_container_add(GTK_CONTAINER(b), im); hint(b, g_app_info_get_display_name(G_APP_INFO(a)));
        g_signal_connect_data(b, "clicked", G_CALLBACK(start), g_strdup(p[i]), lose, 0); g_signal_connect_data(b, "button-press-event", G_CALLBACK(pinpress), g_strdup(p[i]), lose, 0); th_add(kept, b, 0); g_object_unref(a);
    }
    g_strfreev(p); gtk_widget_show_all(kept);
}
GtkWidget *mktasks(void) {
    GtkWidget *h = th_box(0, 0, 0), *s = gtk_separator_new(GTK_ORIENTATION_VERTICAL); kept = th_add(h, th_box(0, 0, 0), 0); g_object_set(s, "margin-top", 9, "margin-bottom", 9, "margin-start", 6, "margin-end", 6, NULL); th_add(h, s, 0); tasks = th_box(0, 1, 0); room = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(room), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER); gtk_container_add(GTK_CONTAINER(room), tasks); g_signal_connect(room, "size-allocate", G_CALLBACK(sized), NULL); th_add(h, room, 1); pins(); return h;
}
// Super+D: everything out of the way, and the same ones back the next time
void aside(void) { int up = 0; for (GList *l = wins; l; l = l->next) { struct win *w = l->data; up |= !w->min && !w->kid; } for (GList *l = wins; l; l = l->next) { struct win *w = l->data; if (up) { if ((w->off = !w->min && !w->kid)) zwlr_foreign_toplevel_handle_v1_set_minimized(w->h); } else if (w->off) { w->off = 0; zwlr_foreign_toplevel_handle_v1_unset_minimized(w->h); } } }
