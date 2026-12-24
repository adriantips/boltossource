// Music: what's in your Music folder, played by mpv with nobody looking at it.
#include "th.h"
#include <gio/gunixsocketaddress.h>
#include <signal.h>
static GtkWidget *win, *list, *find, *now, *sub, *play, *pos, *left, *total, *shuf, *none; static GOutputStream *out; static GPtrArray *all; static int cur = -1, drag; static double dur; static char *sock; static GPid pid; static GtkWidget *pimg;

static void say(const char *fmt, ...) { if (!out) return; va_list a; va_start(a, fmt); char *s = g_strdup_vprintf(fmt, a); va_end(a); g_output_stream_write_all(out, s, strlen(s), NULL, NULL, NULL); g_free(s); }
static char *esc(const char *s) { GString *g = g_string_new(NULL); for (; *s; s++) if (*s == '"' || *s == '\\') g_string_append_printf(g, "\\%c", *s); else if ((unsigned char)*s < 32) g_string_append_printf(g, "\\u%04x", *s); else g_string_append_c(g, *s); return g_string_free(g, FALSE); }
static void clockf(GtkWidget *l, double s) { char b[32]; int t = s > 0 ? (int)s : 0; if (t >= 3600) g_snprintf(b, 32, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60); else g_snprintf(b, 32, "%d:%02d", t / 60, t % 60); gtk_label_set_text(GTK_LABEL(l), b); }
static void state(int on) { gtk_image_set_from_icon_name(GTK_IMAGE(pimg), on ? "media-playback-pause-symbolic" : "media-playback-start-symbolic", GTK_ICON_SIZE_BUTTON); }
static void start(int i) {
    if (i < 0 || i >= (int)all->len) return; cur = i; GtkWidget *r = all->pdata[i]; char *e = esc(g_object_get_data(G_OBJECT(r), "path")); say("{\"command\":[\"loadfile\",\"%s\"]}\n{\"command\":[\"set_property\",\"pause\",false]}\n", e); g_free(e);
    gtk_label_set_text(GTK_LABEL(now), g_object_get_data(G_OBJECT(r), "name")); gtk_label_set_text(GTK_LABEL(sub), g_object_get_data(G_OBJECT(r), "dir")); gtk_list_box_select_row(GTK_LIST_BOX(list), GTK_LIST_BOX_ROW(r)); state(1);
}
static int step(int by) { int n = (int)all->len; if (!n) return -1; if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(shuf)) && n > 1) { int i; do i = g_random_int_range(0, n); while (i == cur); return i; } return cur + by; }
static void nextb(GtkWidget *w, gpointer d) { (void)w; (void)d; int i = step(1); start(i >= (int)all->len ? 0 : i); }
static void prev(GtkWidget *w, gpointer d) { (void)w; (void)d; if (gtk_range_get_value(GTK_RANGE(pos)) > 4) { say("{\"command\":[\"seek\",0,\"absolute\"]}\n"); return; } start(MAX(0, step(-1))); }
static void toggle(GtkWidget *w, gpointer d) { (void)w; (void)d; if (cur < 0) { start(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(shuf)) ? step(1) : 0); return; } say("{\"command\":[\"cycle\",\"pause\"]}\n"); }
static void clicked(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; for (guint i = 0; i < all->len; i++) if (all->pdata[i] == (gpointer)r) start((int)i); }
static gboolean seek(GtkRange *r, GtkScrollType t, double v, gpointer d) { (void)r; (void)t; (void)d; say("{\"command\":[\"seek\",%d,\"absolute\"]}\n", (int)CLAMP(v, 0, dur)); drag = 3; return FALSE; }

static void heard(GObject *s, GAsyncResult *r, gpointer d) {
    (void)d; char *t = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(s), r, NULL, NULL); if (!t) { out = NULL; state(0); return; } char *v = strstr(t, "\"data\":"); if (v) v += 7;
    if (strstr(t, "\"event\":\"end-file\"")) { if (strstr(t, "\"reason\":\"eof\"")) { int i = step(1); if (i < (int)all->len) start(i); else { cur = -1; state(0); gtk_label_set_text(GTK_LABEL(now), _("Nothing playing")); gtk_label_set_text(GTK_LABEL(sub), ""); } } else if (strstr(t, "\"reason\":\"error\"")) { gtk_label_set_text(GTK_LABEL(sub), _("This file won't play")); state(0); } }
    else if (v && strstr(t, "\"time-pos\"")) { double x = g_ascii_strtod(v, NULL); if (drag) drag--; else gtk_range_set_value(GTK_RANGE(pos), x); clockf(left, x); }
    else if (v && strstr(t, "\"duration\"")) { dur = g_ascii_strtod(v, NULL); gtk_range_set_range(GTK_RANGE(pos), 0, MAX(dur, .1)); clockf(total, dur); }
    else if (v && strstr(t, "\"name\":\"pause\"")) { if (cur >= 0) state(!g_str_has_prefix(v, "true")); }
    g_free(t); g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(s), 0, NULL, heard, NULL);
}
static int asked = -1;
static gboolean join(gpointer d) {
    (void)d; static int tries; GSocketClient *c = g_socket_client_new(); GSocketAddress *a = g_unix_socket_address_new(sock); GSocketConnection *k = g_socket_client_connect(c, G_SOCKET_CONNECTABLE(a), NULL, NULL); g_object_unref(a); g_object_unref(c);
    if (!k) { if (++tries > 100) { gtk_label_set_text(GTK_LABEL(sub), _("mpv didn't start")); return FALSE; } return TRUE; }
    out = g_io_stream_get_output_stream(G_IO_STREAM(k)); g_data_input_stream_read_line_async(g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(k))), 0, NULL, heard, NULL);
    say("{\"command\":[\"observe_property\",1,\"time-pos\"]}\n{\"command\":[\"observe_property\",2,\"duration\"]}\n{\"command\":[\"observe_property\",3,\"pause\"]}\n"); if (asked >= 0) start(asked); return FALSE;
}
static int song(const char *n) { static const char *x[] = { ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".wav", ".aac", ".wma", ".aiff", ".oga" }; char *l = g_ascii_strdown(n, -1); int y = 0; for (unsigned i = 0; i < G_N_ELEMENTS(x); i++) y |= g_str_has_suffix(l, x[i]); g_free(l); return y; }
static void add(const char *p, const char *dir) {
    char *b = g_path_get_basename(p), *u = g_filename_display_name(b), *e = strrchr(u, '.'); if (e) *e = 0; GtkWidget *r = gtk_list_box_row_new(), *v = th_box(1, 0, 6), *a = th_label(u, NULL), *s = th_label(dir, "tiny"); gtk_label_set_ellipsize(GTK_LABEL(a), PANGO_ELLIPSIZE_END); gtk_label_set_ellipsize(GTK_LABEL(s), PANGO_ELLIPSIZE_END); th_add(v, a, 0); if (*dir) th_add(v, s, 0); else g_object_ref_sink(s), g_object_unref(s); g_object_set(v, "margin-start", 14, "valign", GTK_ALIGN_CENTER, NULL); gtk_container_add(GTK_CONTAINER(r), v);
    char *k = g_strdup_printf("%s %s", u, dir); g_object_set_data_full(G_OBJECT(r), "path", g_strdup(p), g_free); g_object_set_data_full(G_OBJECT(r), "name", u, g_free); g_object_set_data_full(G_OBJECT(r), "dir", g_strdup(dir), g_free); g_object_set_data_full(G_OBJECT(r), "key", g_utf8_strdown(k, -1), g_free); g_free(k); g_free(b); gtk_container_add(GTK_CONTAINER(list), r); g_ptr_array_add(all, r);
}
static int abc(gconstpointer a, gconstpointer b) { return g_utf8_collate(*(char **)a, *(char **)b); }
static void scan(const char *dir, const char *name, int deep) {
    GDir *g = g_dir_open(dir, 0, NULL); if (!g) return; GPtrArray *f = g_ptr_array_new_with_free_func(g_free); const char *n; while ((n = g_dir_read_name(g))) if (*n != '.') g_ptr_array_add(f, g_strdup(n)); g_dir_close(g); g_ptr_array_sort(f, abc);
    for (guint i = 0; i < f->len; i++) { char *p = g_build_filename(dir, f->pdata[i], NULL); if (g_file_test(p, G_FILE_TEST_IS_DIR)) { if (deep < 5) scan(p, f->pdata[i], deep + 1); } else if (song(f->pdata[i])) add(p, name); g_free(p); } g_ptr_array_free(f, TRUE);
}
// Songs from Files, whether this was already open or not. The first of them plays
static int have(const char *p) { if (!g_file_test(p, G_FILE_TEST_EXISTS)) return -1; for (guint k = 0; k < all->len; k++) if (!strcmp(g_object_get_data(G_OBJECT(all->pdata[k]), "path"), p)) return (int)k; add(p, ""); gtk_widget_show_all(all->pdata[all->len - 1]); return (int)all->len - 1; }
static void take(const char *s) { char **v = g_strsplit(s, "\n", 0); int f = -1; for (int i = 0; v[i]; i++) { int k = *v[i] ? have(v[i]) : -1; if (f < 0) f = k; } g_strfreev(v); if (f < 0) return; gtk_widget_hide(none); if (out) start(f); else asked = f; }
static gboolean match(GtkListBoxRow *r, gpointer d) { (void)d; char *q = g_utf8_strdown(gtk_entry_get_text(GTK_ENTRY(find)), -1); int y = !*q || strstr(g_object_get_data(G_OBJECT(r), "key"), q); g_free(q); return y; }
static void folder(GtkWidget *w, gpointer d) { (void)w; char *q = g_shell_quote(d), *c = g_strdup_printf("exec thunar %s", q); th_run(c); g_free(c); g_free(q); }
static gboolean keys(GtkWidget *w, GdkEventKey *e, gpointer d) { (void)w; (void)d; if (e->keyval == GDK_KEY_space && !gtk_widget_has_focus(find)) { toggle(NULL, NULL); return TRUE; } return FALSE; }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); GString *ask = g_string_new(NULL); for (int i = 1; i < argc; i++) { char *p = g_canonicalize_filename(argv[i], NULL); g_string_append_printf(ask, "%s\n", p); g_free(p); } th_only("thunder-music", ask->str, take); win = th_window("thunder-music", _("Music"), "org.gnome.Music", 620, 560); all = g_ptr_array_new(); sock = g_strdup_printf("%s/thunder-music.sock", g_get_user_runtime_dir()); unlink(sock); const char *md = g_get_user_special_dir(G_USER_DIRECTORY_MUSIC); char *dir = md ? g_strdup(md) : g_build_filename(g_get_home_dir(), "Music", NULL); g_mkdir_with_parents(dir, 0755);
    GtkWidget *v = th_box(1, 0, 0), *top = th_box(0, 8, 14), *bot = th_box(1, 6, 0), *h = th_box(0, 6, 0), *t = th_box(0, 10, 0), *n = th_box(1, 0, 0); gtk_container_add(GTK_CONTAINER(win), v); find = gtk_search_entry_new(); th_add(top, find, 1); th_add(top, th_button(_("Open the folder"), NULL, folder, dir), 0); th_add(v, top, 0);
    list = gtk_list_box_new(); GtkWidget *mid = th_box(1, 0, 0); none = th_label(_("Put some music in your Music folder and it shows up here."), "dim"); g_object_set(none, "margin", 20, NULL); th_add(mid, none, 0); th_add(mid, list, 0); th_add(v, th_scroll(mid), 1); th_class(bot, "under", 1); th_add(v, bot, 0);
    now = th_add(n, th_label(_("Nothing playing"), "h2"), 0); sub = th_add(n, th_label("", "dim"), 0); gtk_label_set_ellipsize(GTK_LABEL(now), PANGO_ELLIPSIZE_END); th_add(h, n, 1); shuf = gtk_toggle_button_new(); gtk_container_add(GTK_CONTAINER(shuf), th_icon("media-playlist-shuffle-symbolic", 16)); th_class(shuf, "flat", 1); th_class(shuf, "tool", 1); gtk_widget_set_tooltip_text(shuf, _("Shuffle")); th_add(h, shuf, 0); th_add(h, th_tool("media-skip-backward-symbolic", _("Back"), prev, NULL), 0); play = th_tool("media-playback-start-symbolic", _("Play"), toggle, NULL); th_class(play, "flat", 0); th_class(play, "main", 1); pimg = gtk_bin_get_child(GTK_BIN(play)); th_add(h, play, 0); th_add(h, th_tool("media-skip-forward-symbolic", _("Next"), nextb, NULL), 0); th_add(bot, h, 0);
    left = th_add(t, th_label("0:00", "tiny"), 0); pos = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 1); gtk_scale_set_draw_value(GTK_SCALE(pos), FALSE); th_add(t, pos, 1); total = th_add(t, th_label("0:00", "tiny"), 0); th_add(bot, t, 0);
    scan(dir, "", 0); take(ask->str); g_string_free(ask, TRUE);
    char *so = g_strdup_printf("--input-ipc-server=%s", sock), *av[] = { "mpv", "--idle=yes", "--no-video", "--no-terminal", "--no-config", so, NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_DO_NOT_REAP_CHILD, th_child, NULL, &pid, NULL); g_timeout_add(100, join, NULL);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(list), match, NULL, NULL); g_signal_connect_swapped(find, "search-changed", G_CALLBACK(gtk_list_box_invalidate_filter), list); g_signal_connect(list, "row-activated", G_CALLBACK(clicked), NULL); g_signal_connect(pos, "change-value", G_CALLBACK(seek), NULL); g_signal_connect(win, "key-press-event", G_CALLBACK(keys), NULL);
    gtk_widget_show_all(win); gtk_widget_set_visible(none, !all->len); gtk_widget_grab_focus(list); gtk_main(); say("{\"command\":[\"quit\"]}\n"); if (pid) kill(pid, SIGTERM); unlink(sock); return 0;
}
