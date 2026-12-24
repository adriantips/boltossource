// The desktop: wallpaper, panel, menu, notifications. One process, no scripting engine, nothing polling faster than it has to.
#include "desk.h"

static void r_add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) { (void)d; if (!strcmp(i, "zwlr_foreign_toplevel_manager_v1")) tops(r, n, v); else if (!strcmp(i, "ext_idle_notifier_v1")) idles(r, n, v); else if (!strcmp(i, "zwlr_data_control_manager_v1")) clips(r, n); }
static void r_del(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener rl = { r_add, r_del };
static void mkbar(void) {
    GtkWidget *bar = layer(GTK_LAYER_SHELL_LAYER_TOP, 38, 1, 1, 0, 1), *h = th_box(0, 0, 0), *m = gtk_button_new(); th_class(bar, "bar", 1); gtk_widget_set_size_request(bar, -1, 38); gtk_container_add(GTK_CONTAINER(bar), h); gtk_container_add(GTK_CONTAINER(m), th_mark(18, "#f2b63c")); th_class(m, "mark", 1); hint(m, _("Menu")); g_signal_connect(m, "clicked", G_CALLBACK(launcher), NULL);
    th_add(h, m, 0); th_add(h, mktasks(), 1); th_end(h, mktray()); gtk_widget_show_all(bar);
}
// What asked to start with the computer: .desktop files in ~/.config/autostart. Once a session, even if this program has to come back
static gboolean early(gpointer d) {
    (void)d; char *m = g_build_filename(g_get_user_runtime_dir(), "thunder-started", NULL), *p = g_build_filename(g_get_user_config_dir(), "autostart", NULL), *t = th_file(m); const char *n, *s = g_getenv("THUNDER_SESSION"); int again = s && !strcmp(t, s); g_free(t); if (!again && s) g_file_set_contents(m, s, -1, NULL); GDir *o = again ? NULL : g_dir_open(p, 0, NULL);
    while (o && (n = g_dir_read_name(o))) if (g_str_has_suffix(n, ".desktop")) { char *f = g_build_filename(p, n, NULL); GDesktopAppInfo *a = g_desktop_app_info_new_from_filename(f); if (a && !g_desktop_app_info_get_is_hidden(a) && g_desktop_app_info_get_show_in(a, NULL)) launch(G_APP_INFO(a)); g_clear_object(&a); g_free(f); }
    if (o) g_dir_close(o); g_free(m); g_free(p); return FALSE;
}
// Somebody's settings came without the rest, from the stick or an older disk. Then everybody hears about light or dark once more
static void dress(void) { char *f = g_build_filename(g_get_user_config_dir(), "labwc", "themerc-override", NULL), *m = th_get("mode", ""); if (*m && access(f, F_OK)) th_apply(); g_free(f); g_free(m); }
// Something got installed or went away. labwc looks up icons for the title bars only once, so it gets told
static gboolean appsnow(gpointer t) { *(guint *)t = 0; pins(); th_run("pkill -HUP -x labwc"); return FALSE; }
static void apps(GAppInfoMonitor *m, gpointer d) { (void)m; (void)d; static guint t; if (t) g_source_remove(t); t = g_timeout_add(2000, appsnow, &t); }
// "thunder-shell menu" from a key, "reload" from Settings, "focus APP" from a program that was already open, "volume +5" from the keyboard
static int heard(GApplication *a, GApplicationCommandLine *c, gpointer d) {
    (void)d; int n; char **v = g_application_command_line_get_arguments(c, &n); static int up; const char *w = n > 1 ? v[1] : "", *x = n > 2 ? v[2] : "";
    if (!up) {
        up = 1; gtk_init(NULL, NULL); g_application_hold(a); th_style(); dress(); struct wl_display *o = gdk_wayland_display_get_wl_display(gdk_display_get_default()); seat = gdk_wayland_seat_get_wl_seat(gdk_display_get_default_seat(gdk_display_get_default())); mkwall(); mkbar();
        struct wl_registry *r = wl_display_get_registry(o); wl_registry_add_listener(r, &rl, NULL); wl_display_roundtrip(o); mknotes(); stillagain(); g_signal_connect(g_app_info_monitor_get(), "changed", G_CALLBACK(apps), NULL); g_timeout_add_seconds(2, early, NULL);
    }
    if (!strcmp(w, "menu")) launcher(NULL, NULL); else if (!strcmp(w, "reload")) { char *l = th_get("language", ""); if (*l && strcmp(l, th_lang())) execlp("thunder-shell", "thunder-shell", NULL);      // it learned another language
        g_free(l); th_style(); wallagain(); screens(); pins(); trayagain(); stillagain(); notesagain(); } else if (!strcmp(w, "focus") && *x) focus(x); else if (!strcmp(w, "desktop")) aside(); else if (!strcmp(w, "keys")) otherkeys(); else if (!strcmp(w, "wallpaper") && g_file_test(x, G_FILE_TEST_IS_REGULAR)) { th_set("wallpaper", x); wallagain(); } else if (!strcmp(w, "volume") && *x) volkey(x); else if (!strcmp(w, "leave") || !strcmp(w, "restart") || !strcmp(w, "off")) bye(w);
    g_strfreev(v); return 0;
}
int main(int c, char **v) {
    gdk_set_allowed_backends("wayland"); g_set_prgname("thunder-shell"); GApplication *a = g_application_new("dev.boltos.thunder.shell", G_APPLICATION_HANDLES_COMMAND_LINE);      // not a GtkApplication: that one wakes the screen sharing portal at every login
    g_signal_connect(a, "command-line", G_CALLBACK(heard), NULL); return g_application_run(a, c, v); }
