// Weather: you say where, open-meteo.com says what it's like there. It never guesses your place.
#include "th.h"
static GtkWidget *win, *stack, *in, *found, *place, *temp, *pic, *what, *more, *hours, *days, *note, *unit; static int busy, once;       // once: once more, they changed their mind
static void fetch(void);
static GSubprocess *ask(const char *a, const char *b, const char *c, const char *d, GAsyncReadyCallback cb) { GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL, "/usr/lib/thunder/weather.py", a, b, c, d, NULL); if (p) g_subprocess_communicate_utf8_async(p, NULL, NULL, cb, NULL); return p; }

static void got(GObject *s, GAsyncResult *r, gpointer d) {
    (void)d; busy = 0; char *o = NULL; g_subprocess_communicate_utf8_finish(G_SUBPROCESS(s), r, &o, NULL, NULL); g_object_unref(s); if (once) { once = 0; g_free(o); fetch(); return; } char **l = g_strsplit(o ? o : "", "\n", -1); g_free(o); int nd = 0, fresh = 0;
    for (int i = 0; l[i]; i++) {
        char **f = g_strsplit(l[i], "\t", -1), b[256]; int n = (int)g_strv_length(f);
        if (n > 1 && !strcmp(f[0], "fail")) gtk_label_set_text(GTK_LABEL(note), _(f[1]));
        else if (n > 8 && !strcmp(f[0], "now")) {
            fresh = 1; th_empty(hours); th_empty(days); g_snprintf(b, 128, "%s°", f[1]); gtk_label_set_text(GTK_LABEL(temp), b); gtk_image_set_from_icon_name(GTK_IMAGE(pic), f[4], GTK_ICON_SIZE_DIALOG); gtk_label_set_text(GTK_LABEL(what), *f[3] ? _(f[3]) : "");
            char *up = th_hm(f[7]), *dn = th_hm(f[8]); g_snprintf(b, sizeof b, _("Feels like %s°, wind %s, humidity %s%%\nSun up %s, down %s"), f[2], f[6], f[5], up, dn); g_free(up); g_free(dn); gtk_label_set_text(GTK_LABEL(more), b); GDateTime *t = g_date_time_new_now_local(); char *w = th_when(t, 0), *c = g_strdup_printf(_("Updated %s. Data from open-meteo.com"), w); gtk_label_set_text(GTK_LABEL(note), c); g_free(c); g_free(w); g_date_time_unref(t);
        } else if (n > 4 && !strcmp(f[0], "hour")) {
            GtkWidget *v = th_box(1, 4, 0); g_snprintf(b, 128, "%s°", f[2]); char *hm = th_hm(f[1]); GtkWidget *x[] = { th_label(hm, "tiny"), th_icon(f[3], 32), th_label(b, NULL), NULL }; g_snprintf(b, 128, atoi(f[4]) > 9 ? "%s%%" : " ", f[4]); x[3] = th_label(b, "tiny"); g_free(hm); for (int k = 0; k < 4; k++) { gtk_widget_set_halign(x[k], GTK_ALIGN_CENTER); th_add(v, x[k], 0); } gtk_widget_set_size_request(v, 50, -1); th_add(hours, v, 0);
        } else if (n > 6 && !strcmp(f[0], "day")) {
            int y, m, dd; if (sscanf(f[1], "%d-%d-%d", &y, &m, &dd) == 3 && g_date_valid_dmy(dd, m, y)) { GDate g; g_date_set_dmy(&g, dd, m, y); g_date_strftime(b, 128, nd ? "%A" : _("Today"), &g); GtkWidget *a = th_label(b, NULL), *w = th_label(*f[4] ? _(f[4]) : "", "dim"); gtk_widget_set_size_request(a, 110, -1); gtk_grid_attach(GTK_GRID(days), a, 0, nd, 1, 1); gtk_grid_attach(GTK_GRID(days), th_icon(f[5], 24), 1, nd, 1, 1); gtk_widget_set_hexpand(w, TRUE); gtk_grid_attach(GTK_GRID(days), w, 2, nd, 1, 1);
            g_snprintf(b, 128, atoi(f[6]) > 9 ? _("%s%% rain") : " ", f[6]); gtk_grid_attach(GTK_GRID(days), th_label(b, "tiny"), 3, nd, 1, 1); g_snprintf(b, 128, "%s°", f[2]); w = th_label(b, "dim"); gtk_label_set_xalign(GTK_LABEL(w), 1); gtk_widget_set_size_request(w, 40, -1); gtk_grid_attach(GTK_GRID(days), w, 4, nd, 1, 1); g_snprintf(b, 128, "%s°", f[3]); w = th_label(b, NULL); gtk_label_set_xalign(GTK_LABEL(w), 1); gtk_widget_set_size_request(w, 40, -1); gtk_grid_attach(GTK_GRID(days), w, 5, nd++, 1, 1); }
        }
        g_strfreev(f);
    }
    g_strfreev(l); if (fresh) { gtk_widget_show_all(hours); gtk_widget_show_all(days); }
}
static void fetch(void) {
    char *a = th_get("weather_lat", ""), *b = th_get("weather_lon", ""), *n = th_get("weather_place", ""), *u = th_get("weather_unit", "C");
    if (*a && *b) { gtk_label_set_text(GTK_LABEL(place), n); gtk_button_set_label(GTK_BUTTON(unit), *u == 'F' ? "°F" : "°C"); gtk_label_set_text(GTK_LABEL(note), _("Getting the forecast")); gtk_stack_set_visible_child_name(GTK_STACK(stack), "w"); if (busy) once = 1; else busy = ask("at", a, b, u, got) != NULL; } else if (!*a) gtk_stack_set_visible_child_name(GTK_STACK(stack), "f");
    g_free(a); g_free(b); g_free(n); g_free(u);
}
static gboolean again(gpointer d) { (void)d; fetch(); return TRUE; }
static void chose(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; th_set("weather_lat", g_object_get_data(G_OBJECT(r), "lat")); th_set("weather_lon", g_object_get_data(G_OBJECT(r), "lon")); th_set("weather_place", g_object_get_data(G_OBJECT(r), "name")); gtk_label_set_text(GTK_LABEL(temp), ""); gtk_label_set_text(GTK_LABEL(what), ""); gtk_label_set_text(GTK_LABEL(more), ""); th_empty(hours); th_empty(days); fetch(); }
static void places(GObject *s, GAsyncResult *r, gpointer d) {
    (void)d; char *o = NULL; g_subprocess_communicate_utf8_finish(G_SUBPROCESS(s), r, &o, NULL, NULL); g_object_unref(s); th_empty(found); char **l = g_strsplit(o ? o : "", "\n", -1); g_free(o); int n = 0;
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", -1); if (g_strv_length(f) == 4) { GtkWidget *w = gtk_list_box_row_new(), *v = th_box(1, 0, 8); th_add(v, th_label(f[0], NULL), 0); th_add(v, th_label(f[1], "dim"), 0); gtk_container_add(GTK_CONTAINER(w), v); g_object_set_data_full(G_OBJECT(w), "name", g_strdup(f[0]), g_free); g_object_set_data_full(G_OBJECT(w), "lat", g_strdup(f[2]), g_free); g_object_set_data_full(G_OBJECT(w), "lon", g_strdup(f[3]), g_free); gtk_container_add(GTK_CONTAINER(found), w); n++; } else if (g_strv_length(f) == 2) { th_add(found, th_label(_(f[1]), "dim"), 0); n++; } g_strfreev(f); }
    g_strfreev(l); if (!n) gtk_container_add(GTK_CONTAINER(found), th_label(_("No place by that name"), "dim")); gtk_widget_show_all(found);
}
static void look(void) { char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(in)))); if (*t) ask("find", t, NULL, NULL, places); g_free(t); }
static void change(GtkWidget *w, gpointer d) { (void)w; (void)d; gtk_stack_set_visible_child_name(GTK_STACK(stack), "f"); gtk_widget_grab_focus(in); }
static void flip(GtkWidget *w, gpointer d) { (void)w; (void)d; char *u = th_get("weather_unit", "C"); th_set("weather_unit", *u == 'F' ? "C" : "F"); g_free(u); fetch(); }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-weather", _("Weather"), "weather", 480, 640); stack = gtk_stack_new(); gtk_container_add(GTK_CONTAINER(win), stack);
    GtkWidget *f = th_box(1, 12, 20), *v = th_box(1, 14, 20), *h = th_box(0, 8, 0); in = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(in), _("City or town")); th_add(f, th_label(_("Where are you?"), "h1"), 0); th_add(h, in, 1); th_add(h, th_button(_("Search"), "main", (void (*)(GtkWidget *, gpointer))look, NULL), 0); th_add(f, h, 0); found = gtk_list_box_new(); gtk_list_box_set_selection_mode(GTK_LIST_BOX(found), GTK_SELECTION_NONE); th_add(f, th_scroll(found), 1); gtk_stack_add_named(GTK_STACK(stack), f, "f");
    h = th_box(0, 6, 0); place = th_add(h, th_label("", "h1"), 1); unit = th_add(h, th_button("°C", "flat", flip, NULL), 0); th_add(h, th_button(_("Change place"), "flat", change, NULL), 0); th_add(v, h, 0); h = th_box(0, 14, 0); pic = gtk_image_new(); gtk_image_set_pixel_size(GTK_IMAGE(pic), 72); th_add(h, pic, 0); temp = th_add(h, th_label("", "big"), 0); GtkWidget *t = th_box(1, 2, 0); gtk_widget_set_valign(t, GTK_ALIGN_CENTER); what = th_add(t, th_label("", "h2"), 0); more = th_add(t, th_label("", "dim"), 0); th_add(h, t, 1); th_add(v, h, 0);
    hours = th_box(0, 0, 0); GtkWidget *s = gtk_scrolled_window_new(NULL, NULL); gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER); gtk_container_add(GTK_CONTAINER(s), hours); th_add(v, s, 0); th_add(v, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0); days = gtk_grid_new(); gtk_grid_set_row_spacing(GTK_GRID(days), 8); gtk_grid_set_column_spacing(GTK_GRID(days), 10); th_add(v, days, 1); note = th_add(v, th_label("", "tiny"), 0); gtk_stack_add_named(GTK_STACK(stack), v, "w");
    g_signal_connect(in, "activate", G_CALLBACK(look), NULL); g_signal_connect(found, "row-activated", G_CALLBACK(chose), NULL); gtk_widget_show_all(win); fetch(); g_timeout_add_seconds(1800, again, NULL); gtk_main(); return 0;
}
