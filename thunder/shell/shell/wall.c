// The wallpaper, and the opposite of one: a black sheet over everything while nobody's here. Every screen gets its own of both.
#include "desk.h"
#include "../backdrop.h"

static struct sheet { GdkMonitor *m; GtkWidget *wall, *night; cairo_surface_t *pic; int w, h, s; char *file; } sh[8]; static int ns, off; static guint soon;
static gboolean draw(GtkWidget *w, cairo_t *c, gpointer d) {
    struct sheet *x = d; int s = gtk_widget_get_scale_factor(w), W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w); char *f = th_get("wallpaper", "/usr/share/backgrounds/thunder/ridge.png");
    if (!x->pic || W != x->w || H != x->h || s != x->s || g_strcmp0(f, x->file)) {
        g_clear_pointer(&x->pic, cairo_surface_destroy); g_free(x->file); x->file = g_strdup(f); x->w = W; x->h = H; x->s = s; GdkPixbuf *p = cover(f, W * s, H * s);
        x->pic = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W * s, H * s); cairo_t *k = cairo_create(x->pic); cairo_set_source_rgb(k, .09, .1, .12); cairo_paint(k);
        if (p) { gdk_cairo_set_source_pixbuf(k, p, (W * s - gdk_pixbuf_get_width(p)) / 2., (H * s - gdk_pixbuf_get_height(p)) / 2.); cairo_paint(k); g_object_unref(p); } cairo_destroy(k); cairo_surface_set_device_scale(x->pic, s, s);
    }
    g_free(f); cairo_set_source_surface(c, x->pic, 0, 0); cairo_paint(c); return TRUE;
}
static void through(GtkWidget *w, gpointer d) { (void)d; cairo_region_t *r = cairo_region_create(); gtk_widget_input_shape_combine_region(w, r); cairo_region_destroy(r); }
static gboolean black(GtkWidget *w, cairo_t *c, gpointer d) { (void)w; (void)d; cairo_set_source_rgb(c, 0, 0, 0); cairo_paint(c); return TRUE; }
static void nopointer(GtkWidget *w, gpointer d) { (void)d; GdkCursor *c = gdk_cursor_new_for_display(gdk_display_get_default(), GDK_BLANK_CURSOR); gdk_window_set_cursor(gtk_widget_get_window(w), c); g_object_unref(c); }
static GtkWidget *sheet(struct sheet *x, int lay, GCallback paint, GCallback made, GtkWidget **at) {
    GtkWidget *w = *at = layer(lay, -1, 1, 1, 1, 1); g_object_set_data(G_OBJECT(w), "own", w); gtk_layer_set_monitor(GTK_WINDOW(w), x->m); gtk_widget_set_app_paintable(w, TRUE);
    g_signal_connect(w, "draw", paint, x); g_signal_connect_after(w, "realize", made, NULL); g_signal_connect(w, "destroy", G_CALLBACK(gtk_widget_destroyed), at); return w;
}
static void nights(void) {
    for (int i = 0; i < ns; i++) if (off && !sh[i].night) { sheet(&sh[i], GTK_LAYER_SHELL_LAYER_OVERLAY, G_CALLBACK(black), G_CALLBACK(nopointer), &sh[i].night); if (!i) gtk_layer_set_keyboard_mode(GTK_WINDOW(sh[i].night), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE); gtk_widget_show_all(sh[i].night); }
    else if (!off && sh[i].night) gtk_widget_destroy(sh[i].night);
}
void dark(int on) { off = on; if (on) unpop(); nights(); }     // it takes the keyboard too, so the key that wakes it up doesn't end up in somebody's letter
void wallagain(void) { char *f = th_get("wallpaper", "/usr/share/backgrounds/thunder/ridge.png"); for (int i = 0; i < ns; i++) if (sh[i].wall && g_strcmp0(f, sh[i].file)) gtk_widget_queue_draw(sh[i].wall); g_free(f); }

// The one with the panel. Settings keeps its number, counted from the left
GdkMonitor *mainscreen(void) {
    GdkDisplay *d = gdk_display_get_default(); int n = gdk_display_get_n_monitors(d), want = CLAMP(th_num("main", 0), 0, MAX(n - 1, 0));
    for (int i = 0; i < n; i++) { GdkRectangle a, b; int before = 0; gdk_monitor_get_geometry(gdk_display_get_monitor(d, i), &a); for (int k = 0; k < n; k++) { gdk_monitor_get_geometry(gdk_display_get_monitor(d, k), &b); before += b.x < a.x || (b.x == a.x && k < i); } if (before == want) return gdk_display_get_monitor(d, i); }
    return n ? gdk_display_get_monitor(d, 0) : NULL;
}
static void clear(struct sheet *x) { if (x->wall) gtk_widget_destroy(x->wall); if (x->night) gtk_widget_destroy(x->night); g_clear_pointer(&x->pic, cairo_surface_destroy); g_clear_pointer(&x->file, g_free); g_clear_object(&x->m); }
static gboolean settle(gpointer d) {        // screens came, went or moved
    (void)d; soon = 0; GdkDisplay *y = gdk_display_get_default(); GdkMonitor *now[8]; int n = MIN(gdk_display_get_n_monitors(y), 8), same = n == ns; for (int i = 0; i < n; i++) { now[i] = gdk_display_get_monitor(y, i); same &= now[i] == sh[i].m && sh[i].wall != NULL; }
    if (!same) { for (int i = 0; i < ns; i++) clear(&sh[i]); ns = n; for (int i = 0; i < n; i++) { sh[i].m = g_object_ref(now[i]); gtk_widget_show_all(sheet(&sh[i], GTK_LAYER_SHELL_LAYER_BACKGROUND, G_CALLBACK(draw), G_CALLBACK(through), &sh[i].wall)); } nights(); }
    onmain(); return FALSE;
}
void screens(void) { if (!soon) soon = g_timeout_add(150, settle, NULL); }
static void watch(GdkMonitor *m) { g_signal_connect(m, "notify::geometry", G_CALLBACK(screens), NULL); }
static void came(GdkDisplay *d, GdkMonitor *m, gpointer u) { (void)d; (void)u; watch(m); th_run("exec /usr/lib/thunder/screen"); screens(); }
void mkwall(void) { GdkDisplay *d = gdk_display_get_default(); for (int i = 0; i < gdk_display_get_n_monitors(d); i++) watch(gdk_display_get_monitor(d, i)); g_signal_connect(d, "monitor-added", G_CALLBACK(came), NULL); g_signal_connect(d, "monitor-removed", G_CALLBACK(screens), NULL); settle(NULL); }
