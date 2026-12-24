// Default apps: what opens what, and what starts along with the computer.
#include "set.h"

static const struct { const char *name, *types; } kind[] = {
    { N_("Web browser"), "x-scheme-handler/https x-scheme-handler/http text/html application/xhtml+xml" }, { N_("Mail"), "x-scheme-handler/mailto" }, { N_("Text"), "text/plain text/markdown application/json application/xml text/x-csrc text/x-python" },
    { N_("Pictures"), "image/png image/jpeg image/gif image/webp image/bmp image/tiff image/svg+xml" }, { N_("Music"), "audio/mpeg audio/flac audio/x-flac audio/ogg audio/x-vorbis+ogg audio/mp4 audio/x-wav audio/wav audio/aac audio/opus audio/x-opus+ogg" },
    { N_("Video"), "video/mp4 video/x-matroska video/webm video/quicktime video/x-msvideo video/mpeg video/ogg" }, { N_("PDF"), "application/pdf" }, { N_("Archives"), "application/zip application/x-tar application/x-7z-compressed application/x-compressed-tar application/x-xz-compressed-tar application/x-bzip-compressed-tar application/vnd.rar application/gzip" }, { N_("Folders"), "inode/directory" } };
static void use(const char *id, gpointer d) {
    GDesktopAppInfo *a = g_desktop_app_info_new(id); if (!a) return; char **t = g_strsplit(kind[GPOINTER_TO_INT(d)].types, " ", 0), *first = t[0];
    // Only what it says it can open. The first one it gets either way, that's the one people meant
    for (int i = 0; t[i]; i++) { GList *l = g_app_info_get_all_for_type(t[i]); int can = t[i] == first; for (GList *k = l; k && !can; k = k->next) can = !g_strcmp0(g_app_info_get_id(k->data), id); g_list_free_full(l, g_object_unref); if (can) g_app_info_set_as_default_for_type(G_APP_INFO(a), t[i], NULL); }
    g_strfreev(t); g_object_unref(a);
}

// ---- what starts by itself: plain .desktop files in ~/.config/autostart, like everywhere else
static GtkWidget *self;
static char *place(const char *id) { char *d = g_build_filename(g_get_user_config_dir(), "autostart", NULL), *f; g_mkdir_with_parents(d, 0755); f = g_build_filename(d, id, NULL); g_free(d); return f; }
static void fill(void);
static void off(GtkWidget *w, gpointer d) { (void)w; char *f = place(d); g_unlink(f); g_free(f); fill(); }
static void on(const char *id, gpointer d) { (void)d; GDesktopAppInfo *a = *id ? g_desktop_app_info_new(id) : NULL; if (!a) return; char *t = th_file(g_desktop_app_info_get_filename(a)), *f = place(id); g_file_set_contents(f, t, -1, NULL); g_free(t); g_free(f); g_object_unref(a); fill(); }
static gint byname(gconstpointer a, gconstpointer b) { char *x = g_utf8_casefold(g_app_info_get_display_name((gpointer)a), -1), *y = g_utf8_casefold(g_app_info_get_display_name((gpointer)b), -1); int r = g_utf8_collate(x, y); g_free(x); g_free(y); return r; }
static void fill(void) {
    char *d = place(""); GDir *g = g_dir_open(d, 0, NULL); const char *n; th_empty(self); GPtrArray *have = g_ptr_array_new_with_free_func(g_free);
    while (g && (n = g_dir_read_name(g))) if (g_str_has_suffix(n, ".desktop")) { char *f = g_build_filename(d, n, NULL); GDesktopAppInfo *a = g_desktop_app_info_new_from_filename(f); if (a && !g_desktop_app_info_get_is_hidden(a)) { GtkWidget *h = th_box(0, 10, 0); th_add(h, th_button(_("Remove"), NULL, off, g_strdup(n)), 0); th_row(self, g_app_info_get_display_name(G_APP_INFO(a)), NULL, h); g_ptr_array_add(have, g_strdup(n)); } g_clear_object(&a); g_free(f); }
    if (g) g_dir_close(g); g_free(d); GtkWidget *b = th_combo(NULL, NULL, on, NULL); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(b), "", _("Choose a program")); GList *l = g_list_sort(g_app_info_get_all(), byname);
    for (GList *i = l; i; i = i->next) { const char *id = g_app_info_get_id(i->data); if (!id || !g_app_info_should_show(i->data)) continue; int skip = 0; for (guint k = 0; k < have->len; k++) skip |= !strcmp(have->pdata[k], id); if (!skip) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(b), id, g_app_info_get_display_name(i->data)); }
    g_list_free_full(l, g_object_unref); g_ptr_array_unref(have); th_pick(b, ""); th_row(self, _("Add one"), NULL, b); gtk_widget_show_all(self);
}
void p_apps(GtkWidget *p) {
    GtkWidget *c = th_card(p, NULL); for (unsigned i = 0; i < G_N_ELEMENTS(kind); i++) {
        char *t = g_strndup(kind[i].types, strcspn(kind[i].types, " ")); GtkWidget *b = th_combo(NULL, NULL, use, GINT_TO_POINTER(i)); GAppInfo *d = g_app_info_get_default_for_type(t, FALSE); GList *l = g_app_info_get_recommended_for_type(t); int n = 0, in = 0;
        for (GList *k = l; k; k = k->next) { const char *id = g_app_info_get_id(k->data); if (!id) continue; gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(b), id, g_app_info_get_display_name(k->data)); n++; if (d && !g_strcmp0(id, g_app_info_get_id(d))) in = 1; }
        if (d && !in && g_app_info_get_id(d)) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(b), g_app_info_get_id(d), g_app_info_get_display_name(d)); n++; }
        if (d) th_pick(b, g_app_info_get_id(d)); if (n) th_row(c, _(kind[i].name), NULL, b); else { gtk_widget_destroy(b); th_row(c, _(kind[i].name), NULL, th_label(_("Nothing installed"), "dim")); }
        g_clear_object(&d); g_list_free_full(l, g_object_unref); g_free(t);
    }
    self = th_card(p, _("Starts with the computer")); fill();
}
