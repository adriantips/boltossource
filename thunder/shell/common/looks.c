// Dark or light, one colour, and what's behind it all. Settings shows it, and so does the first start.
#include "../th.h"

static GtkWidget *flow, *win; static void (*told)(void); static int px;
static void mode(GtkWidget *w, gpointer v) { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w))) { th_set("mode", v); told(); } }
static void tint(GtkWidget *w, gpointer v) { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w))) { th_set("accent", v); told(); } }
static gboolean dot(GtkWidget *w, cairo_t *c, gpointer col) { GdkRGBA k; gdk_rgba_parse(&k, col); gdk_cairo_set_source_rgba(c, &k); cairo_arc(c, gtk_widget_get_allocated_width(w) / 2., gtk_widget_get_allocated_height(w) / 2., 9, 0, 6.2832); cairo_fill(c); return FALSE; }
static void paper(GtkFlowBox *f, GtkFlowBoxChild *c, gpointer d) { (void)f; (void)d; th_set("wallpaper", g_object_get_data(G_OBJECT(c), "f")); th_run("thunder-shell reload"); }

// The little pictures come one at a time, in the background, so the page is there before they are. Cut to fit, never squashed
static GdkPixbuf *fit(GdkPixbuf *a) {
    GdkPixbuf *p = gdk_pixbuf_apply_embedded_orientation(a); int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), W = px, H = px * 9 / 16; double k = MAX((double)W / w, (double)H / h);
    GdkPixbuf *r = gdk_pixbuf_new(GDK_COLORSPACE_RGB, gdk_pixbuf_get_has_alpha(p), 8, W, H); gdk_pixbuf_scale(p, r, 0, 0, W, H, (W - w * k) / 2, (H - h * k) / 2, k, k, GDK_INTERP_BILINEAR); g_object_unref(p); g_object_unref(a); return r;
}
static void drawn(GObject *o, GAsyncResult *r, gpointer c) { (void)o; GdkPixbuf *p = gdk_pixbuf_new_from_stream_finish(r, NULL); if (p) { p = fit(p); if (gtk_widget_get_parent(c)) { GtkWidget *i = gtk_image_new_from_pixbuf(p); gtk_container_add(c, i); gtk_widget_show(i); } g_object_unref(p); } g_object_unref(c); }
static void hang(const char *path, int now) {
    GtkWidget *c = gtk_flow_box_child_new(); gtk_widget_set_size_request(c, px + 8, px * 9 / 16 + 8); g_object_set_data_full(G_OBJECT(c), "f", g_strdup(path), g_free); gtk_container_add(GTK_CONTAINER(flow), c); gtk_widget_show_all(c); if (now) gtk_flow_box_select_child(GTK_FLOW_BOX(flow), GTK_FLOW_BOX_CHILD(c));
    GFile *f = g_file_new_for_path(path); GFileInputStream *s = g_file_read(f, NULL, NULL); if (s) { gdk_pixbuf_new_from_stream_at_scale_async(G_INPUT_STREAM(s), px * 2, -1, TRUE, NULL, drawn, g_object_ref(c)); g_object_unref(s); } g_object_unref(f);
}
static void pick(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *f = gtk_file_chooser_dialog_new(_("Choose a picture"), GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN, _("Cancel"), GTK_RESPONSE_CANCEL, _("Use it"), GTK_RESPONSE_ACCEPT, NULL); GtkFileFilter *x = gtk_file_filter_new(); gtk_file_filter_add_pixbuf_formats(x); gtk_file_chooser_set_filter(GTK_FILE_CHOOSER(f), x);
    const char *pd = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES); if (pd) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(f), pd);
    if (gtk_dialog_run(GTK_DIALOG(f)) == GTK_RESPONSE_ACCEPT) { char *n = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(f)); th_set("wallpaper", n); hang(n, 1); th_run("thunder-shell reload"); g_free(n); } gtk_widget_destroy(f);
}
static gint byname(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }
GtkWidget *th_looks(GtkWidget *p, GtkWidget *w0, void (*changed)(void), int wide) {
    win = w0; told = changed; px = wide;
    GtkWidget *c = th_card(p, NULL), *h = th_box(0, 6, 0), *g = NULL; char *m = th_get("mode", "dark"), *a = th_get("accent", "amber"), *w = th_get("wallpaper", "/usr/share/backgrounds/thunder/ridge.png"); static const char *const md[][2] = { { "dark", N_("Dark") }, { "light", N_("Light") } };
    static const char *const ac[][3] = { { "amber", "#f2b63c", N_("Amber") }, { "blue", "#6aa5f0", N_("Blue") }, { "green", "#7dbd7c", N_("Green") }, { "red", "#e8776b", N_("Red") }, { "grey", "#b9c0cc", N_("Grey") } };
    for (int i = 0; i < 2; i++) { GtkWidget *r = gtk_radio_button_new_with_label_from_widget(g ? GTK_RADIO_BUTTON(g) : NULL, _(md[i][1])); g = r; gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(r), FALSE); if (!strcmp(m, md[i][0])) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r), TRUE); g_signal_connect(r, "toggled", G_CALLBACK(mode), (gpointer)md[i][0]); th_add(h, r, 0); }
    th_row(c, _("Dark or light"), NULL, h); h = th_box(0, 6, 0); g = NULL;
    for (int i = 0; i < 5; i++) { GtkWidget *r = gtk_radio_button_new_from_widget(g ? GTK_RADIO_BUTTON(g) : NULL), *o = gtk_drawing_area_new(); g = r; gtk_widget_set_size_request(o, 20, 20); g_signal_connect(o, "draw", G_CALLBACK(dot), (gpointer)ac[i][1]); gtk_container_add(GTK_CONTAINER(r), o); gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(r), FALSE); gtk_widget_set_tooltip_text(r, _(ac[i][2])); if (!strcmp(a, ac[i][0])) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(r), TRUE); g_signal_connect(r, "toggled", G_CALLBACK(tint), (gpointer)ac[i][0]); th_add(h, r, 0); }
    th_row(c, _("Accent colour"), NULL, h);
    GtkWidget *first = c; c = th_card(p, _("Wallpaper")); flow = th_add(c, gtk_flow_box_new(), 0); gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 6); gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 2); gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 6); gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 6); gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    GPtrArray *l = g_ptr_array_new_with_free_func(g_free); GDir *d = g_dir_open("/usr/share/backgrounds/thunder", 0, NULL); const char *n; while (d && (n = g_dir_read_name(d))) g_ptr_array_add(l, g_build_filename("/usr/share/backgrounds/thunder", n, NULL)); if (d) g_dir_close(d); g_ptr_array_sort(l, byname);
    int mine = *w != 0; for (guint i = 0; i < l->len; i++) { int now = !strcmp(w, l->pdata[i]); if (now) mine = 0; hang(l->pdata[i], now); } if (mine && !access(w, R_OK)) hang(w, 1); g_ptr_array_unref(l);
    g_signal_connect(flow, "child-activated", G_CALLBACK(paper), NULL); GtkWidget *b = th_add(c, th_button(_("Choose a picture"), NULL, pick, NULL), 0); gtk_widget_set_halign(b, GTK_ALIGN_START); g_free(m); g_free(a); g_free(w); return first;
}
