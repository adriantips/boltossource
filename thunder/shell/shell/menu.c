// The menu: programs, and once you type, settings and files as well.
#include "desk.h"
#include "../find.h"
#include <dirent.h>

static GtkWidget *list, *srch; static char want[16], *typed;
static const struct { const char *id, *nm, *keys; } cats[] = { { "", N_("All"), "" }, { "net", N_("Internet"), "Network;WebBrowser;Email" }, { "game", N_("Games"), "Game" }, { "media", N_("Media"), "AudioVideo;Audio;Video;Graphics;Photography" }, { "office", N_("Office"), "Office" }, { "tool", N_("Tools"), "Utility;TextEditor;Archiving;FileManager;TerminalEmulator" }, { "sys", N_("System"), "System;Settings;Monitor" }, { "dev", N_("Coding"), "Development" } };
void launch(GAppInfo *a) { GdkAppLaunchContext *c = gdk_display_get_app_launch_context(gdk_display_get_default()); GError *e = NULL; if (!g_app_info_launch(a, NULL, G_APP_LAUNCH_CONTEXT(c), &e)) { g_printerr("launch: %s\n", e->message); g_error_free(e); } g_object_unref(c); }

// ---- the panel's row of icons, from here and from a window's own button
static void repin(GtkWidget *w, gpointer d) {
    (void)w; const char *id = d; char *p = th_get("pins", "firefox-esr.desktop;thunar.desktop;thunder-store.desktop;foot.desktop"), **l = g_strsplit(p, ";", 0); GString *o = g_string_new(NULL); int had = 0;
    for (int i = 0; l[i]; i++) if (*l[i]) { if (!strcmp(l[i], id)) had = 1; else g_string_append_printf(o, "%s;", l[i]); }
    if (!had) g_string_append_printf(o, "%s;", id); th_set("pins", o->str); pins(); g_string_free(o, TRUE); g_strfreev(l); g_free(p);
}
static void *shut_; static void (*shut)(gpointer);
static void closeit(GtkWidget *w, gpointer d) { (void)w; (void)d; if (shut) shut(shut_); }
static void away(GtkWidget *w, gpointer d) { (void)w; char *c = g_strdup_printf("thunder-store '%s'", (char *)d); run1(NULL, c); g_free(c); }
static GtkWidget *item(GtkWidget *m, const char *t, void (*f)(GtkWidget *, gpointer), char *d) { GtkWidget *i = gtk_menu_item_new_with_label(t); g_signal_connect_data(i, "activate", G_CALLBACK(f), d, d ? (GClosureNotify)(void (*)(void))g_free : NULL, 0); gtk_menu_shell_append(GTK_MENU_SHELL(m), i); return i; }
void pinmenu(const char *id, GtkWidget *at, GdkEvent *e, void (*close)(gpointer), gpointer d) {
    GtkWidget *m = gtk_menu_new(); shut = close; shut_ = d; th_class(m, "th", 1);
    if (id) { char *p = th_get("pins", "firefox-esr.desktop;thunar.desktop;thunder-store.desktop;foot.desktop"), *a = g_strdup_printf(";%s;", p), *b = g_strdup_printf(";%s;", id); item(m, strstr(a, b) ? _("Take off the panel") : _("Keep on the panel"), repin, g_strdup(id)); g_free(p); g_free(a); g_free(b); if (!close) item(m, _("Show in Apps"), away, g_strdup(id)); }
    if (close) item(m, _("Close"), closeit, NULL); gtk_menu_attach_to_widget(GTK_MENU(m), at, NULL); g_signal_connect(m, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL); gtk_widget_show_all(m); gtk_menu_popup_at_widget(GTK_MENU(m), at, close ? GDK_GRAVITY_NORTH_WEST : GDK_GRAVITY_SOUTH_WEST, close ? GDK_GRAVITY_SOUTH_WEST : GDK_GRAVITY_NORTH_WEST, e);
}

// ---- rows: kind 0 is a program, 1 a setting, 2 a file
static int kind(GtkListBoxRow *r) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "kind")); }
static GtkWidget *mkrow(int k, GtkWidget *icon, const char *name, const char *sub) {
    GtkWidget *r = gtk_list_box_row_new(), *g = th_box(0, 11, 0), *v = th_box(1, 1, 0), *t = th_label(name, NULL); th_class(g, "app", 1); gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END); gtk_widget_set_valign(v, GTK_ALIGN_CENTER); th_add(v, t, 0);
    if (sub && *sub) { GtkWidget *s = th_label(sub, "tiny"); gtk_label_set_ellipsize(GTK_LABEL(s), PANGO_ELLIPSIZE_END); th_add(v, s, 0); } th_add(g, icon, 0); th_add(g, v, 1); gtk_container_add(GTK_CONTAINER(r), g); g_object_set_data(G_OBJECT(r), "kind", GINT_TO_POINTER(k)); return r;
}
static GAppInfo *appof(GtkListBoxRow *r) { return g_object_get_data(G_OBJECT(r), "app"); }
static void go(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; GAppInfo *a = appof(r); if (a) { g_object_ref(a); unpop(); launch(a); g_object_unref(a); } else run1(NULL, g_object_get_data(G_OBJECT(r), "run")); }
static int hascat(GDesktopAppInfo *a, const char *keys) { const char *c = g_desktop_app_info_get_categories(a); if (!c) return 0; char **k = g_strsplit(keys, ";", 0), **have = g_strsplit(c, ";", 0); int y = 0; for (int i = 0; k[i]; i++) if (*k[i] && g_strv_contains((const char *const *)have, k[i])) y = 1; g_strfreev(k); g_strfreev(have); return y; }
static int says(const char *s) { if (!s) return 0; char *x = g_utf8_casefold(s, -1), *y = strstr(x, typed); int r = !y ? 0 : y == x ? 3 : y[-1] == ' ' ? 2 : 1; g_free(x); return r; }
static int score(GtkListBoxRow *r) {      // the name counts most, then what it's for
    GDesktopAppInfo *a = g_object_get_data(G_OBJECT(r), "app"); if (!typed || !*typed) return 1; if (!a) return 1; int s = says(g_app_info_get_display_name(G_APP_INFO(a))); if (s) return 10 + s; if (says(g_app_info_get_name(G_APP_INFO(a)))) return 10;
    const char *const *k = g_desktop_app_info_get_keywords(a); for (int i = 0; k && k[i]; i++) if (says(k[i]) > 1) return 8; if (says(g_desktop_app_info_get_generic_name(a)) || says(g_app_info_get_executable(G_APP_INFO(a)))) return 6; return says(g_app_info_get_description(G_APP_INFO(a))) > 1 ? 4 : 0;
}
static gboolean filt(GtkListBoxRow *r, gpointer d) {
    (void)d; GDesktopAppInfo *a = g_object_get_data(G_OBJECT(r), "app"); if (!a) return TRUE; int sys = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "shy")); if (typed && *typed) return score(r) > (sys ? 9 : 0);
    if (sys) return FALSE; for (unsigned i = 1; i < G_N_ELEMENTS(cats); i++) if (!strcmp(want, cats[i].id)) return hascat(a, cats[i].keys); return TRUE;
}
static int order(GtkListBoxRow *a, GtkListBoxRow *b, gpointer d) {
    (void)d; if (kind(a) != kind(b)) return kind(a) - kind(b); if (kind(a)) return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "n")) - GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "n"));
    int s = score(b) - score(a); return s ? s : g_utf8_collate(g_app_info_get_display_name(appof(a)), g_app_info_get_display_name(appof(b)));
}
static void heads(GtkListBoxRow *r, GtkListBoxRow *before, gpointer d) { (void)d; int k = kind(r); GtkWidget *l = NULL; if (k && (!before || kind(before) != k)) { l = th_label(k == 1 ? _("Settings") : _("Files"), "tiny"); g_object_set(l, "margin-start", 9, "margin-top", before ? 10 : 2, "margin-bottom", 3, NULL); gtk_widget_show(l); } gtk_list_box_row_set_header(r, l); }
static void first(void) { for (int i = 0;; i++) { GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i); if (!r) break; if (gtk_widget_get_child_visible(GTK_WIDGET(r))) { gtk_list_box_select_row(GTK_LIST_BOX(list), r); break; } } }
static void dropkind(int k) { GList *l = gtk_container_get_children(GTK_CONTAINER(list)); for (GList *i = l; i; i = i->next) if (kind(i->data) == k) gtk_widget_destroy(i->data); g_list_free(l); }

// ---- files: a thread walks the home folder, nearest first, and stops as soon as somebody types something else
static int turn_; static guint later;
struct hunt { char *q; int turn; GPtrArray *hits; };
static void hfree(gpointer p) { struct hunt *h = p; g_free(h->q); g_ptr_array_unref(h->hits); g_free(h); }
static void walk(GTask *t, gpointer s, gpointer p, GCancellable *c) {
    (void)s; (void)c; struct hunt *h = p; GQueue q = G_QUEUE_INIT; int seen = 0; g_queue_push_tail(&q, g_strdup(g_get_home_dir()));
    for (char *d; (d = g_queue_pop_head(&q)); g_free(d)) {
        DIR *o = h->turn == __atomic_load_n(&turn_, __ATOMIC_RELAXED) && h->hits->len < 8 && seen < 400000 ? opendir(d) : NULL; if (!o) continue;
        for (struct dirent *e; (e = readdir(o));) {
            if (e->d_name[0] == '.' || !strcmp(e->d_name, "node_modules")) continue; seen++; char *f = g_build_filename(d, e->d_name, NULL), *n = g_filename_to_utf8(e->d_name, -1, NULL, NULL, NULL), *k = n ? g_utf8_casefold(n, -1) : NULL;
            if (k && strstr(k, h->q) && h->hits->len < 8) g_ptr_array_add(h->hits, g_strdup(f)); g_free(n); g_free(k); if (e->d_type == DT_DIR) g_queue_push_tail(&q, f); else g_free(f);
        }
        closedir(o);
    }
    g_task_return_boolean(t, TRUE);
}
static void found(GObject *o, GAsyncResult *r, gpointer d) {
    (void)o; (void)d; struct hunt *h = g_task_get_task_data(G_TASK(r)); if (h->turn != turn_ || !popped(MENU)) return; dropkind(2);
    for (guint i = 0; i < h->hits->len; i++) {
        char *f = h->hits->pdata[i], *b = g_path_get_basename(f), *dir = g_path_get_dirname(f), *u = g_filename_display_name(dir), *q = g_shell_quote(f); gsize hl = strlen(g_get_home_dir()); char *sub = g_str_has_prefix(u, g_get_home_dir()) ? u[hl] ? g_strdup(u + hl + 1) : g_strdup(_("Home folder")) : g_strdup(u), *t = g_file_test(f, G_FILE_TEST_IS_DIR) ? g_strdup("inode/directory") : g_content_type_guess(b, NULL, 0, NULL), *n = g_filename_display_name(b);
        GIcon *ic = g_content_type_get_icon(t); GtkWidget *im = gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_DND), *row = mkrow(2, im, n, sub); gtk_image_set_pixel_size(GTK_IMAGE(im), 28); g_object_set_data(G_OBJECT(row), "n", GINT_TO_POINTER(i)); g_object_set_data_full(G_OBJECT(row), "run", g_strdup_printf("xdg-open %s", q), g_free); gtk_container_add(GTK_CONTAINER(list), row); gtk_widget_show_all(row);
        g_object_unref(ic); g_free(b); g_free(dir); g_free(u); g_free(q); g_free(sub); g_free(t); g_free(n);
    }
    if (!gtk_list_box_get_selected_row(GTK_LIST_BOX(list))) first();
}
static gboolean hunt(gpointer d) { (void)d; later = 0; struct hunt *h = g_new0(struct hunt, 1); h->q = g_strdup(typed); h->turn = turn_; h->hits = g_ptr_array_new_with_free_func(g_free); GTask *t = g_task_new(NULL, NULL, found, NULL); g_task_set_task_data(t, h, hfree); g_task_run_in_thread(t, walk); g_object_unref(t); return FALSE; }
static void settings(void) {
    char **w = g_strsplit(typed, " ", 0); int n = 0; for (unsigned i = 0; i < G_N_ELEMENTS(finds) && n < 4; i++) {
        if (!findable(i)) continue;
        char *s = g_strdup_printf(" %s %s %s", _(finds[i].name), finds[i].name, finds[i].more), *c = g_utf8_casefold(s, -1); int y = 1; for (int k = 0; w[k]; k++) { char *x = g_strconcat(" ", w[k], NULL); if (!strstr(c, x)) y = 0; g_free(x); } g_free(s); g_free(c); if (!y) continue;
        GtkWidget *r = mkrow(1, th_icon("preferences-system", 28), _(finds[i].name), NULL); g_object_set_data(G_OBJECT(r), "n", GINT_TO_POINTER(n++)); g_object_set_data_full(G_OBJECT(r), "run", g_strdup_printf("thunder-settings '%s/%s'", finds[i].page, finds[i].name), g_free); gtk_container_add(GTK_CONTAINER(list), r); gtk_widget_show_all(r);
    } g_strfreev(w);
}
static void changed(GtkEntry *e, gpointer d) {
    (void)d; g_free(typed); typed = g_utf8_casefold(gtk_entry_get_text(e), -1); g_strstrip(typed); __atomic_add_fetch(&turn_, 1, __ATOMIC_RELAXED); if (later) g_source_remove(later); later = 0; dropkind(1); dropkind(2);
    if (g_utf8_strlen(typed, -1) > 1) { settings(); later = g_timeout_add(150, hunt, NULL); } gtk_list_box_invalidate_sort(GTK_LIST_BOX(list)); gtk_list_box_invalidate_filter(GTK_LIST_BOX(list)); gtk_list_box_unselect_all(GTK_LIST_BOX(list)); first(); GtkAdjustment *v = gtk_list_box_get_adjustment(GTK_LIST_BOX(list)); if (v) gtk_adjustment_set_value(v, 0);
}
static void enter(GtkEntry *e, gpointer d) { (void)e; (void)d; GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(list)); if (r) go(NULL, r, NULL); }
static void catgo(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; if (!r) return; g_strlcpy(want, cats[gtk_list_box_row_get_index(r)].id, sizeof want); if (typed && *typed) gtk_entry_set_text(GTK_ENTRY(srch), ""); gtk_list_box_invalidate_filter(GTK_LIST_BOX(list)); first(); gtk_widget_grab_focus(srch); }
static gboolean key(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)w; (void)d; int k = e->keyval == GDK_KEY_Down ? 1 : e->keyval == GDK_KEY_Up ? -1 : 0; if (!k) return FALSE; GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(list)); int i = r ? gtk_list_box_row_get_index(r) : -1;
    for (i += k; i >= 0 && (r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i)); i += k) if (gtk_widget_get_child_visible(GTK_WIDGET(r))) { gtk_list_box_select_row(GTK_LIST_BOX(list), r); GtkAllocation a; gtk_widget_get_allocation(GTK_WIDGET(r), &a); GtkAdjustment *v = gtk_list_box_get_adjustment(GTK_LIST_BOX(list)); if (v) gtk_adjustment_clamp_page(v, a.y, a.y + a.height); break; }
    return TRUE;
}
static gboolean rclick(GtkWidget *l, GdkEventButton *e, gpointer d) { (void)d; GtkListBoxRow *r = e->button == 3 ? gtk_list_box_get_row_at_y(GTK_LIST_BOX(l), (int)e->y) : NULL; if (!r || !appof(r)) return FALSE; gtk_list_box_select_row(GTK_LIST_BOX(l), r); pinmenu(g_app_info_get_id(appof(r)), GTK_WIDGET(r), (GdkEvent *)e, NULL, NULL); return TRUE; }
static void leaving(GtkWidget *w, gpointer d) { (void)w; bye(d); }
void launcher(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *b = mkpop(MENU, 0); if (!b) return; gtk_widget_set_size_request(b, 580, 520); *want = 0; g_clear_pointer(&typed, g_free);
    srch = th_add(b, gtk_entry_new(), 0); gtk_entry_set_placeholder_text(GTK_ENTRY(srch), _("Search apps, settings and files")); g_object_set(srch, "margin", 10, NULL); g_signal_connect(srch, "changed", G_CALLBACK(changed), NULL); g_signal_connect(srch, "activate", G_CALLBACK(enter), NULL); g_signal_connect(srch, "key-press-event", G_CALLBACK(key), NULL); th_add(b, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0);
    GtkWidget *h = th_add(b, th_box(0, 0, 0), 1), *cl = th_add(h, gtk_list_box_new(), 0), *f = th_box(0, 2, 0); th_class(cl, "cats", 1); gtk_widget_set_size_request(cl, 140, -1); GList *all = g_app_info_get_all();
    for (unsigned i = 0; i < G_N_ELEMENTS(cats); i++) { int n = !i; for (GList *l = all; l && !n; l = l->next) if (g_app_info_should_show(l->data) && hascat(l->data, cats[i].keys)) n = 1; GtkWidget *x = th_label(_(cats[i].nm), NULL); gtk_container_add(GTK_CONTAINER(cl), x); gtk_widget_show(x); if (!n) { gtk_widget_set_no_show_all(gtk_widget_get_parent(x), TRUE); gtk_widget_hide(gtk_widget_get_parent(x)); } }
    list = gtk_list_box_new(); g_object_set(list, "margin", 6, NULL); gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    for (GList *l = all; l; l = l->next) {      // Monitor stays out of the way, but whoever types its name means it
        GAppInfo *a = l->data; int shy = !g_strcmp0(g_app_info_get_id(a), "thunder-monitor.desktop"); if (!shy && !g_app_info_should_show(a)) continue; if (g_desktop_app_info_get_boolean(G_DESKTOP_APP_INFO(a), "X-Thunder-Live") && !th_live()) continue; GIcon *ic = g_app_info_get_icon(a); GtkWidget *i = ic ? gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_DND) : th_icon("application-x-executable", 32); gtk_image_set_pixel_size(GTK_IMAGE(i), 32);
        GtkWidget *r = mkrow(0, i, g_app_info_get_display_name(a), g_app_info_get_description(a)); g_object_set_data_full(G_OBJECT(r), "app", g_object_ref(a), g_object_unref); g_object_set_data(G_OBJECT(r), "shy", GINT_TO_POINTER(shy)); gtk_container_add(GTK_CONTAINER(list), r);
    }
    g_list_free_full(all, g_object_unref); gtk_list_box_set_filter_func(GTK_LIST_BOX(list), filt, NULL, NULL); gtk_list_box_set_sort_func(GTK_LIST_BOX(list), order, NULL, NULL); gtk_list_box_set_header_func(GTK_LIST_BOX(list), heads, NULL, NULL); g_signal_connect(list, "row-activated", G_CALLBACK(go), NULL); g_signal_connect(list, "button-press-event", G_CALLBACK(rclick), NULL); g_signal_connect(cl, "row-selected", G_CALLBACK(catgo), NULL); th_add(h, th_scroll(list), 1);
    th_class(f, "foot", 1); const char *rn = g_get_real_name(); GtkWidget *u = th_label(rn && strcmp(rn, "Unknown") && *rn ? rn : g_get_user_name(), NULL); gtk_widget_set_margin_start(u, 10); gtk_label_set_ellipsize(GTK_LABEL(u), PANGO_ELLIPSIZE_END); th_add(f, u, 1);
    th_add(f, th_button(_("Settings"), "flat", run1, "thunder-settings"), 0); if (!th_live()) { th_add(f, th_button(_("Lock"), "flat", run1, "/usr/lib/thunder/lock"), 0); th_add(f, th_button(_("Log out"), "flat", leaving, "leave"), 0); } th_add(f, th_button(_("Restart"), "flat", leaving, "restart"), 0); th_add(f, th_button(_("Shut down"), "flat", leaving, "off"), 0); th_end(b, f);
    popshow(); gtk_widget_grab_focus(srch); first();
}
