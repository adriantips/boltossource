// Notes: plain text files in Documents/Notes, saved while you type. The first line is the title.
#include "th.h"
static GtkWidget *win, *list, *text, *find; static GtkTextBuffer *buf; static char *dir, *path; static guint timer; static int quiet;

static char *title(const char *t) { while (*t == '\n' || *t == ' ') t++; char *s = g_strndup(t, strcspn(t, "\n")); if (!*s) { g_free(s); s = g_strdup(_("New note")); } return s; }
static char *body(void) { GtkTextIter a, z; gtk_text_buffer_get_bounds(buf, &a, &z); return gtk_text_buffer_get_text(buf, &a, &z, FALSE); }
static void name_row(GtkWidget *r, const char *t, time_t at) {
    GtkWidget *b = gtk_bin_get_child(GTK_BIN(r)); if (b) gtk_widget_destroy(b); b = th_box(1, 1, 0); char *n = title(t), *d; GDateTime *g = g_date_time_new_from_unix_local(at), *now = g_date_time_new_now_local(); d = g_date_time_format(g, g_date_time_get_year(g) == g_date_time_get_year(now) && g_date_time_get_day_of_year(g) == g_date_time_get_day_of_year(now) ? "" : _("%-d %b %Y")); if (!*d) { g_free(d); d = th_when(g, 0); } g_date_time_unref(g); g_date_time_unref(now);
    GtkWidget *l = th_add(b, th_label(n, NULL), 0); gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END); th_add(b, th_label(d, "tiny"), 0); g_free(n); g_free(d); gtk_container_add(GTK_CONTAINER(r), b); gtk_widget_show_all(r); g_object_set_data_full(G_OBJECT(r), "text", g_utf8_strdown(t, -1), g_free);
}
static gboolean save(gpointer d) {
    (void)d; timer = 0; if (!path) return FALSE; char *t = body(); GError *e = NULL; if (!g_file_set_contents(path, t, -1, &e)) { gtk_window_set_title(GTK_WINDOW(win), e->message); g_clear_error(&e); } else gtk_window_set_title(GTK_WINDOW(win), _("Notes"));
    GtkListBoxRow *r;      // not the one that's lit: somebody may be on their way to the next note already
    for (int i = 0; (r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i)); i++) if (!strcmp(g_object_get_data(G_OBJECT(r), "path"), path)) { name_row(GTK_WIDGET(r), t, time(NULL)); break; }
    g_free(t); return FALSE;
}
static void changed(void) { if (quiet) return; if (timer) g_source_remove(timer); timer = g_timeout_add(600, save, NULL); }
static void flush(void) { if (timer) { g_source_remove(timer); save(NULL); } }
static GtkWidget *add(const char *p, int top) { char *t = NULL; GStatBuf s; if (!g_file_get_contents(p, &t, NULL, NULL)) t = g_strdup(""); if (g_stat(p, &s)) s.st_mtime = time(NULL); if (!g_utf8_validate(t, -1, NULL)) { char *u = g_utf8_make_valid(t, -1); g_free(t); t = u; } GtkWidget *r = gtk_list_box_row_new(); g_object_set_data_full(G_OBJECT(r), "path", g_strdup(p), g_free); name_row(r, t, s.st_mtime); gtk_list_box_insert(GTK_LIST_BOX(list), r, top ? 0 : -1); g_free(t); return r; }
static void open_(GtkListBox *l, GtkListBoxRow *r, gpointer d) {
    (void)l; (void)d; flush(); g_clear_pointer(&path, g_free); quiet = 1; char *t = NULL; if (r) { path = g_strdup(g_object_get_data(G_OBJECT(r), "path")); g_file_get_contents(path, &t, NULL, NULL); if (t && !g_utf8_validate(t, -1, NULL)) { char *u = g_utf8_make_valid(t, -1); g_free(t); t = u; } }
    gtk_text_buffer_set_text(buf, t ? t : "", -1); g_free(t); gtk_widget_set_sensitive(text, r != NULL); quiet = 0;
}
static void fresh(GtkWidget *w, gpointer d) { (void)w; (void)d; gtk_entry_set_text(GTK_ENTRY(find), ""); if (path && !gtk_text_buffer_get_char_count(buf)) { gtk_widget_grab_focus(text); return; }      // this one's still empty
    GDateTime *n = g_date_time_new_now_local(); char *f = g_date_time_format(n, "Note %Y-%m-%d %H.%M.%S.txt"), *p = g_build_filename(dir, f, NULL); g_date_time_unref(n); g_file_set_contents(p, "", -1, NULL); GtkWidget *r = add(p, 1); gtk_list_box_select_row(GTK_LIST_BOX(list), GTK_LIST_BOX_ROW(r)); gtk_widget_grab_focus(text); g_free(f); g_free(p); }
static void bin(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(list)); if (!r) return; char *t = body(); int blank = !*g_strstrip(t); g_free(t); if (!blank && !th_ask(win, _("Delete this note?"), _("It goes to the trash."), _("Delete"))) return;
    if (timer) { g_source_remove(timer); save(NULL); } GFile *f = g_file_new_for_path(path); if (!g_file_trash(f, NULL, NULL)) { if (blank || th_ask(win, _("There's no trash here."), _("Delete it for good?"), _("Delete"))) g_file_delete(f, NULL, NULL); else { g_object_unref(f); return; } } g_object_unref(f); g_clear_pointer(&path, g_free);
    int i = gtk_list_box_row_get_index(r); gtk_widget_destroy(GTK_WIDGET(r)); GtkListBoxRow *n = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i); if (!n && i) n = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i - 1); if (n) gtk_list_box_select_row(GTK_LIST_BOX(list), n); else open_(NULL, NULL, NULL);
}
static gboolean match(GtkListBoxRow *r, gpointer d) { (void)d; char *q = g_utf8_strdown(gtk_entry_get_text(GTK_ENTRY(find)), -1); int y = !*q || strstr(g_object_get_data(G_OBJECT(r), "text"), q); g_free(q); return y; }
static int newer(gconstpointer a, gconstpointer b) { GStatBuf x, y; if (g_stat(*(char **)a, &x) || g_stat(*(char **)b, &y)) return 0; return x.st_mtime < y.st_mtime ? 1 : x.st_mtime > y.st_mtime ? -1 : 0; }

static gboolean ready(gpointer d) { (void)d; gtk_widget_grab_focus(text); return FALSE; }
int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-notes", _("Notes"), "accessories-notes", 760, 520); dir = th_docs("Notes"); g_mkdir_with_parents(dir, 0755);
    GtkWidget *h = th_box(0, 0, 0), *s = th_box(1, 8, 0), *t = th_box(0, 6, 0); gtk_container_add(GTK_CONTAINER(win), h); th_class(s, "side", 1); gtk_widget_set_size_request(s, 230, -1); th_add(h, s, 0);
    find = gtk_search_entry_new(); gtk_entry_set_width_chars(GTK_ENTRY(find), 12); th_add(t, find, 1); th_add(t, th_tool("list-add-symbolic", _("New note"), fresh, NULL), 0); th_add(t, th_tool("user-trash-symbolic", _("Delete this note"), bin, NULL), 0); th_add(s, t, 0); list = gtk_list_box_new(); th_add(s, th_scroll(list), 1);
    text = gtk_text_view_new(); buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR); g_object_set(text, "left-margin", 22, "right-margin", 22, "top-margin", 18, "bottom-margin", 18, "pixels-below-lines", 3, NULL); th_add(h, th_scroll(text), 1);
    GPtrArray *v = g_ptr_array_new(); GDir *g = g_dir_open(dir, 0, NULL); const char *n; while (g && (n = g_dir_read_name(g))) if (g_str_has_suffix(n, ".txt") || g_str_has_suffix(n, ".md")) g_ptr_array_add(v, g_build_filename(dir, n, NULL)); if (g) g_dir_close(g); g_ptr_array_sort(v, newer); for (guint i = 0; i < v->len; i++) add(v->pdata[i], 0);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(list), match, NULL, NULL); g_signal_connect_swapped(find, "search-changed", G_CALLBACK(gtk_list_box_invalidate_filter), list); g_signal_connect(buf, "changed", G_CALLBACK(changed), NULL); g_signal_connect(list, "row-selected", G_CALLBACK(open_), NULL);
    if (v->len) gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0)); else gtk_widget_set_sensitive(text, FALSE);
    gtk_widget_show_all(win); if (!v->len) fresh(NULL, NULL); g_idle_add(ready, NULL); gtk_main(); flush(); return 0;
}
