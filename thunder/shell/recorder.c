// Recorder: the microphone, or whatever the computer is playing. Saved as FLAC in Music/Recordings.
#include "th.h"
#include <signal.h>
#include <sys/wait.h>
static GtkWidget *win, *list, *src, *go, *t, *none, *lvl; static char *dir, *file; static GPid rec, play; static gint64 since; static GtkWidget *playb;
static void pic(GtkWidget *b, const char *n) { gtk_image_set_from_icon_name(GTK_IMAGE(gtk_bin_get_child(GTK_BIN(b))), n, GTK_ICON_SIZE_BUTTON); }
static void fill(void);
static void played(GPid p, int st, gpointer d) { (void)st; (void)d; g_spawn_close_pid(p); if (p != play) return; play = 0; if (playb) pic(playb, "media-playback-start-symbolic"); playb = NULL; }
static void hush(void) { if (play) { kill(play, SIGTERM); play = 0; } if (playb) pic(playb, "media-playback-start-symbolic"); playb = NULL; }
static void playit(GtkWidget *w, gpointer d) { int same = w == playb; hush(); if (same || rec) return; char *v[] = { "mpv", "--no-video", "--no-terminal", "--no-config", "--", d, NULL }; if (g_spawn_async(NULL, v, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, th_child, NULL, &play, NULL)) { playb = w; pic(w, "media-playback-stop-symbolic"); g_child_watch_add(play, played, NULL); } }
static void bin(GtkWidget *w, gpointer d) { (void)w; char *b = g_path_get_basename(d), *q = g_strdup_printf(_("Delete %s?"), b); if (th_ask(win, q, _("It goes to the trash."), _("Delete"))) { hush(); GFile *f = g_file_new_for_path(d); if (!g_file_trash(f, NULL, NULL) && th_ask(win, _("There's no trash here."), _("Delete it for good?"), _("Delete"))) g_file_delete(f, NULL, NULL); g_object_unref(f); fill(); } g_free(b); g_free(q); }
static int newer(gconstpointer a, gconstpointer b) { return -strcmp(*(char **)a, *(char **)b); }
static void fill(void) {
    hush(); th_empty(list); GPtrArray *v = g_ptr_array_new(); GDir *g = g_dir_open(dir, 0, NULL); const char *n; while (g && (n = g_dir_read_name(g))) if (g_str_has_suffix(n, ".flac")) g_ptr_array_add(v, g_build_filename(dir, n, NULL)); if (g) g_dir_close(g); g_ptr_array_sort(v, newer);
    for (guint i = 0; i < v->len; i++) { char *p = v->pdata[i], *b = g_path_get_basename(p), s[32]; GStatBuf st; b[strlen(b) - 5] = 0; if (g_stat(p, &st)) st.st_size = 0; g_snprintf(s, 32, st.st_size > 1000000 ? "%.1f %s" : "%.0f %s", st.st_size / (st.st_size > 1000000 ? 1e6 : 1e3), st.st_size > 1000000 ? _("MB") : _("kB")); GtkWidget *r = gtk_list_box_row_new(), *h = th_box(0, 10, 6), *x = th_box(1, 0, 0); g_object_set_data_full(G_OBJECT(r), "p", p, g_free); th_add(h, th_tool("media-playback-start-symbolic", _("Play"), playit, p), 0); th_add(x, th_label(b, NULL), 0); th_add(x, th_label(s, "tiny"), 0); th_add(h, x, 1); th_add(h, th_tool("user-trash-symbolic", _("Delete"), bin, p), 0); gtk_container_add(GTK_CONTAINER(r), h); gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), FALSE); gtk_container_add(GTK_CONTAINER(list), r); g_free(b); }
    gtk_widget_show_all(list); gtk_widget_set_visible(none, !v->len); g_ptr_array_free(v, TRUE);
}
static void ended(GPid p, int st, gpointer d) {
    (void)d; g_spawn_close_pid(p); if (p != rec) return; rec = 0; gtk_button_set_label(GTK_BUTTON(go), _("Record")); gtk_widget_set_sensitive(src, TRUE); GStatBuf s; int bad = g_stat(file, &s) || s.st_size < 200 || (WIFEXITED(st) && WEXITSTATUS(st)); if (bad) { unlink(file); gtk_label_set_text(GTK_LABEL(t), "00:00"); gtk_label_set_text(GTK_LABEL(lvl), _("Nothing came in. Try the other source.")); } else gtk_label_set_text(GTK_LABEL(lvl), _("Saved")); g_clear_pointer(&file, g_free); fill();
}
static void press(GtkWidget *w, gpointer d) {
    (void)w; (void)d; if (rec) { kill(rec, SIGINT); return; } const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(src)); if (!id) return; hush(); GDateTime *n = g_date_time_new_now_local(); char *f = g_date_time_format(n, "%Y-%m-%d %H.%M.%S.flac"), *dv = g_strdup_printf("--device=%s", id); file = g_build_filename(dir, f, NULL); g_free(f); g_date_time_unref(n);
    char *v[] = { "parecord", "--file-format=flac", dv, "--rate=44100", "--", file, NULL }; GError *e = NULL; if (g_spawn_async(NULL, v, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, th_child, NULL, &rec, &e)) { since = g_get_monotonic_time(); gtk_button_set_label(GTK_BUTTON(go), _("Stop")); gtk_widget_set_sensitive(src, FALSE); gtk_label_set_text(GTK_LABEL(lvl), _("Recording")); g_child_watch_add(rec, ended, NULL); } else { gtk_label_set_text(GTK_LABEL(lvl), e->message); g_clear_error(&e); } g_free(dv);
}
static gboolean tick(gpointer d) { (void)d; if (rec) { char b[32]; int s = (int)((g_get_monotonic_time() - since) / 1000000); g_snprintf(b, 32, "%02d:%02d", s / 60, s % 60); gtk_label_set_text(GTK_LABEL(t), b); } return TRUE; }
static void sources(void) {
    char *o = NULL, *v[] = { "pactl", "list", "short", "sources", NULL }; g_spawn_sync(NULL, v, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &o, NULL, NULL, NULL); char **l = g_strsplit(o ? o : "", "\n", -1); g_free(o); int mic = 0;
    for (int k = 0; k < 2; k++) for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", 3); if (g_strv_length(f) == 3) { int m = g_str_has_suffix(f[1], ".monitor"); if (m == k) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(src), f[1], m ? _("What the computer is playing") : mic++ ? _("Another microphone") : _("Microphone")); } } g_strfreev(f); } g_strfreev(l); gtk_combo_box_set_active(GTK_COMBO_BOX(src), 0);
}
static void bye(void) { if (rec) { kill(rec, SIGINT); waitpid(rec, NULL, 0); } hush(); gtk_main_quit(); }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-recorder", _("Recorder"), "org.gnome.SoundRecorder", 420, 520); const char *m = g_get_user_special_dir(G_USER_DIRECTORY_MUSIC); dir = m ? g_build_filename(m, "Recordings", NULL) : g_build_filename(g_get_home_dir(), "Music", "Recordings", NULL); g_mkdir_with_parents(dir, 0755);
    GtkWidget *v = th_box(1, 12, 18); gtk_container_add(GTK_CONTAINER(win), v); t = th_add(v, th_label("00:00", "big"), 0); gtk_label_set_xalign(GTK_LABEL(t), .5); lvl = th_add(v, th_label("", "dim"), 0); gtk_label_set_xalign(GTK_LABEL(lvl), .5); src = th_add(v, th_drop(), 0); go = th_add(v, th_button(_("Record"), "main", press, NULL), 0); none = th_label(_("Your recordings show up here."), "dim"); th_add(v, none, 0); list = gtk_list_box_new(); gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE); th_add(v, th_scroll(list), 1);
    sources(); g_signal_connect(win, "destroy", G_CALLBACK(bye), NULL); g_timeout_add(250, tick, NULL); gtk_widget_show_all(win); fill(); gtk_main(); return 0;
}
