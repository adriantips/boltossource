// Apps: everything the "thunder" command can install, with buttons. The command does the work, this shows how it's going.
#include "th.h"

enum { IDLE, QUEUED, RUNNING };
struct app { char *id, *name, *cat, *icon, *about, *src, *desk, *tags, *why; int has, nonfree, top, deb, st, away, mark, seen; GtkWidget *row, *sub, *from, *bar, *b, *rm; };
static GPtrArray *apps; static GHashTable *by; static GQueue todo = G_QUEUE_INIT;
static GtkWidget *win, *list, *cats, *box, *none, *srch; static GSubprocess *job; static char *cat, *want; static guint timer; static int searching;
static const char *cs[][3] = { { "top", N_("Popular"), "starred-symbolic" }, { "all", N_("All apps"), "view-app-grid-symbolic" }, { "has", N_("Installed"), "emblem-ok-symbolic" }, { NULL, NULL, NULL }, { "chat", N_("Chat"), "user-available-symbolic" }, { "web", N_("Internet"), "web-browser-symbolic" }, { "office", N_("Office"), "x-office-document-symbolic" },
    { "create", N_("Create"), "applications-graphics-symbolic" }, { "media", N_("Music and video"), "applications-multimedia-symbolic" }, { "games", N_("Games"), "applications-games-symbolic" }, { "dev", N_("Coding"), "applications-engineering-symbolic" }, { "tools", N_("Tools"), "applications-utilities-symbolic" }, { "learn", N_("Learning"), "applications-science-symbolic" } };
static void next(void); static void look(struct app *a); static void find(void); static gboolean rows(gpointer all);

static void ran(struct app *a) { g_queue_push_tail(&todo, a); a->st = QUEUED; g_clear_pointer(&a->why, g_free); look(a); next(); }
static void press(GtkWidget *w, gpointer d) {
    (void)w; struct app *a = d;
    if (a->st == QUEUED) { g_queue_remove(&todo, a); a->st = IDLE; look(a); return; }
    if (a->st == RUNNING) { if (job) { GOutputStream *o = g_subprocess_get_stdin_pipe(job); g_output_stream_write(o, "stop\n", 5, NULL, NULL); g_output_stream_flush(o, NULL, NULL); gtk_widget_set_sensitive(a->b, FALSE); } return; }
    if (!a->has) { a->away = 0; ran(a); return; }
    GDesktopAppInfo *i = *a->desk ? g_desktop_app_info_new_from_filename(a->desk) : NULL; if (i) { g_app_info_launch(G_APP_INFO(i), NULL, G_APP_LAUNCH_CONTEXT(gdk_display_get_app_launch_context(gdk_display_get_default())), NULL); g_object_unref(i); }
}
static void away(GtkWidget *w, gpointer d) { (void)w; struct app *a = d; char *q = g_strdup_printf(_("Remove %s?"), a->name); if (th_ask(win, q, _("Your own files and settings stay where they are."), _("Remove"))) { a->away = 1; ran(a); } g_free(q); }
static void look(struct app *a) {
    if (!a->row) return;
    int open = a->has && !a->st; gtk_button_set_label(GTK_BUTTON(a->b), a->st == QUEUED ? _("Waiting") : a->st == RUNNING ? _("Stop") : !a->has ? _("Install") : *a->desk ? _("Open") : _("Installed"));
    th_class(a->b, "main", open && *a->desk); gtk_widget_set_sensitive(a->b, a->st || !a->has || *a->desk); gtk_widget_set_visible(a->rm, open);
    gtk_label_set_text(GTK_LABEL(a->sub), a->st == RUNNING ? _("Starting") : a->st == QUEUED ? _("Waiting for the one before it") : a->why ? a->why : a->about); th_class(a->sub, "err", a->why && !a->st);
    gtk_widget_set_visible(a->bar, a->st == RUNNING); if (a->st == RUNNING) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->bar), 0);
}

static struct app *add(const char *id) { struct app *a = g_hash_table_lookup(by, id); if (!a) { a = g_new0(struct app, 1); a->id = g_strdup(id); a->desk = g_strdup(""); g_hash_table_insert(by, a->id, a); g_ptr_array_add(apps, a); } return a; }
static void put(char **p, const char *s) { g_free(*p); *p = g_strdup(s); }
static GSubprocess *ask(void) { return g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL, "/usr/bin/thunder", "apps", "--raw", NULL); }
static void take(char *o) {
    if (!o || !*o) { g_free(o); return; } for (guint i = 0; i < apps->len; i++) ((struct app *)apps->pdata[i])->seen = 0;
    char **l = g_strsplit(o, "\n", -1); g_free(o);
    for (int i = 0; l[i]; i++) {
        char **f = g_strsplit(l[i], "\t", -1); if (g_strv_length(f) < 11) { g_strfreev(f); continue; }
        struct app *a = add(f[0]); put(&a->name, f[1]); put(&a->cat, f[2]); put(&a->icon, f[3]); put(&a->about, f[4]); a->has = *f[5] == '1'; a->nonfree = *f[6] == '1'; put(&a->src, f[7]); put(&a->desk, f[8]); put(&a->tags, f[9]); a->top = *f[10] == '1'; a->seen = 1; g_strfreev(f); look(a);
    }
    g_strfreev(l);
}
static void load(GSubprocess *p) { char *o = NULL; if (p) { g_subprocess_communicate_utf8(p, NULL, NULL, &o, NULL, NULL); g_object_unref(p); } take(o); }

static void said(GObject *s, GAsyncResult *r, gpointer d) {
    struct app *a = d; char *t = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(s), r, NULL, NULL);
    if (!t) {
        g_object_unref(s); g_subprocess_wait(job, NULL, NULL); int ok = g_subprocess_get_if_exited(job) && !g_subprocess_get_exit_status(job); g_clear_object(&job); a->st = IDLE;
        if (!ok && !a->why) a->why = g_strdup(_("It stopped before it was done. Try again."));
        if (a->why && !strcmp(a->why, "Stopped.")) g_clear_pointer(&a->why, g_free);
        if (a->deb && ok) a->has = !a->away;
        load(ask()); look(a); if (!gtk_window_is_active(GTK_WINDOW(win)) && ok && !a->away) { char *n = g_strdup_printf(_("%s is installed"), a->name), *v[] = { "notify-send", "-a", "Apps", "-i", a->icon, n, NULL }; g_spawn_async(NULL, v, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); g_free(n); }
        gtk_list_box_invalidate_filter(GTK_LIST_BOX(list)); next(); return;
    }
    if (g_str_has_prefix(t, "fail ")) put(&a->why, t + 5);
    else if (g_ascii_isdigit(*t)) { char *m = strchr(t, ' '); if (a->row) { gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->bar), CLAMP(atoi(t), 0, 100) / 100.); if (m) gtk_label_set_text(GTK_LABEL(a->sub), m + 1); } }
    g_free(t); g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(s), 0, NULL, said, a);
}
static void next(void) {
    if (job || g_queue_is_empty(&todo)) return;
    struct app *a = g_queue_pop_head(&todo); a->st = RUNNING; look(a); gtk_widget_set_sensitive(a->b, TRUE);
    job = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDIN_PIPE, NULL, "/usr/bin/thunder", a->away ? "remove" : "install", "--raw", a->id, NULL);
    if (!job) { a->st = IDLE; put(&a->why, _("The thunder command is missing.")); look(a); return; }
    g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stdout_pipe(job)), 0, NULL, said, a);
}
// Back at this window? Something may have come or gone meanwhile
static void anew(GObject *s, GAsyncResult *r, gpointer d) { (void)d; char *o = NULL; g_subprocess_communicate_utf8_finish(G_SUBPROCESS(s), r, &o, NULL, NULL); g_object_unref(s); if (job) { g_free(o); return; } take(o); rows(win); gtk_list_box_invalidate_filter(GTK_LIST_BOX(list)); }
static gboolean back(GtkWidget *w, GdkEvent *e, gpointer d) { (void)w; (void)e; (void)d; static gint64 last; gint64 n = g_get_monotonic_time(); GSubprocess *p = last && n - last > 2000000 && !job ? ask() : NULL; last = n; if (p) g_subprocess_communicate_utf8_async(p, NULL, NULL, anew, NULL); return FALSE; }
static void updates(GtkWidget *w, gpointer d) { (void)w; (void)d; th_run("thunder-settings updates"); }

static void show_row(struct app *a) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1); g_object_set(h, "margin", 10, NULL); a->row = gtk_list_box_row_new(); gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(a->row), FALSE); gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(a->row), FALSE); g_object_set_data(G_OBJECT(a->row), "app", a);
    const char *ic = a->deb || !gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), a->icon) ? "package-x-generic-symbolic" : a->icon; GtkWidget *i = th_icon(ic, 40); gtk_widget_set_valign(i, GTK_ALIGN_START); gtk_box_pack_start(GTK_BOX(h), i, 0, 0, 0);
    a->sub = th_label(a->about, "dim"); gtk_label_set_line_wrap(GTK_LABEL(a->sub), TRUE); gtk_label_set_max_width_chars(GTK_LABEL(a->sub), 52); a->bar = gtk_progress_bar_new(); gtk_box_pack_start(GTK_BOX(v), th_label(a->name, "h2"), 0, 0, 0); gtk_box_pack_start(GTK_BOX(v), a->sub, 0, 0, 0); gtk_box_pack_start(GTK_BOX(v), a->bar, 0, 0, 5);
    char *s = a->deb ? NULL : g_strdup_printf(_("From %s%s"), a->src, a->nonfree ? _(". Not open source. Installing it means you accept its terms") : ""); if (s) { a->from = th_label(s, "tiny"); gtk_label_set_line_wrap(GTK_LABEL(a->from), TRUE); gtk_label_set_max_width_chars(GTK_LABEL(a->from), 60); gtk_box_pack_start(GTK_BOX(v), a->from, 0, 0, 2); g_free(s); }
    a->b = th_button(_("Install"), NULL, press, a); gtk_widget_set_size_request(a->b, 96, -1); a->rm = th_button(_("Remove"), "flat", away, a); gtk_widget_set_valign(a->b, GTK_ALIGN_CENTER); gtk_widget_set_valign(a->rm, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(h), v, 1, 1, 0); gtk_box_pack_end(GTK_BOX(h), a->b, 0, 0, 0); gtk_box_pack_end(GTK_BOX(h), a->rm, 0, 0, 0); gtk_container_add(GTK_CONTAINER(a->row), h); gtk_widget_show_all(a->row); gtk_container_add(GTK_CONTAINER(list), a->row); look(a);
}
// The first screenful at once, the others while you look at it. Whoever is quicker than that gets all of them right away
static int order(const void *x, const void *y) { const struct app *a = *(struct app **)x, *b = *(struct app **)y; return a->top != b->top ? b->top - a->top : g_utf8_collate(a->name, b->name); }
static gboolean rows(gpointer all) { static guint i; for (int n = 0; i < apps->len && (all || n < 9); i++) { struct app *a = apps->pdata[i]; if (!a->row && !a->deb) { show_row(a); n++; } } return i < apps->len; }
static int hit(struct app *a, const char *q) { char *t = g_strdup_printf("%s %s %s %s", a->id, a->name, a->about, a->tags ? a->tags : ""), *l = g_utf8_strdown(t, -1), **w = g_strsplit(q, " ", -1); int r = 1; for (int i = 0; w[i]; i++) if (*w[i] && !strstr(l, w[i])) r = 0; g_free(t); g_free(l); g_strfreev(w); return r; }
static gboolean filter(GtkListBoxRow *r, gpointer d) {
    (void)d; struct app *a = g_object_get_data(G_OBJECT(r), "app"); if (!a) return want && *want; if (!a->deb && !a->seen && !a->st) return FALSE;       // came from a file and is gone again
    if (want && *want) return a->deb ? a->mark : hit(a, want);
    if (a->deb) return a->st || (!strcmp(cat, "has") && a->has);
    return !strcmp(cat, "all") || (!strcmp(cat, "top") ? a->top : !strcmp(cat, "has") ? a->has || a->st : !strcmp(cat, a->cat));
}
static int sort(GtkListBoxRow *x, GtkListBoxRow *y, gpointer d) {
    (void)d; struct app *a = g_object_get_data(G_OBJECT(x), "app"), *b = g_object_get_data(G_OBJECT(y), "app"); if (a->deb != b->deb) return a->deb - b->deb; if (a->deb) return a->mark - b->mark;
    if (want && *want) { char *p = g_utf8_strdown(a->name, -1), *q = g_utf8_strdown(b->name, -1); int i = !strstr(p, want), j = !strstr(q, want); g_free(p); g_free(q); if (i != j) return i - j; }
    return g_utf8_collate(a->name, b->name);
}
static void head(GtkListBoxRow *r, GtkListBoxRow *b, gpointer d) {
    (void)d; struct app *a = g_object_get_data(G_OBJECT(r), "app"), *p = b ? g_object_get_data(G_OBJECT(b), "app") : NULL; int on = a->deb && (!p || !p->deb); GtkWidget *h = gtk_list_box_row_get_header(r); if (!on) { gtk_list_box_row_set_header(r, NULL); return; } if (h) return;
    h = th_label(_("More from Debian"), "h2"); g_object_set(h, "margin", 10, "margin-top", 18, NULL); gtk_widget_show(h); gtk_list_box_row_set_header(r, h);
}
static void refilter(void) { gtk_list_box_invalidate_sort(GTK_LIST_BOX(list)); gtk_list_box_invalidate_filter(GTK_LIST_BOX(list)); gtk_list_box_invalidate_headers(GTK_LIST_BOX(list)); gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(list, GTK_TYPE_SCROLLED_WINDOW))), 0); }

static void refreshed(GObject *s, GAsyncResult *r, gpointer d) { (void)d; g_subprocess_wait_finish(G_SUBPROCESS(s), r, NULL); searching = 0; int ok = g_subprocess_get_if_exited(G_SUBPROCESS(s)) && !g_subprocess_get_exit_status(G_SUBPROCESS(s)); if (ok) find(); else gtk_label_set_text(GTK_LABEL(none), _("Couldn't get Debian's list of packages. Is the network connected?")); g_object_unref(s); }
static void more(GtkWidget *w, gpointer d) { (void)w; (void)d; if (searching || job) return; searching = 1; gtk_widget_hide(box); gtk_label_set_text(GTK_LABEL(none), _("Getting Debian's list of packages. This happens once a day at most.")); GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE, NULL, "/usr/bin/thunder", "refresh", "--raw", NULL); if (p) g_subprocess_wait_async(p, NULL, refreshed, NULL); }
static void got(GObject *s, GAsyncResult *r, gpointer d) {
    char *o = NULL, *q = d; g_subprocess_communicate_utf8_finish(G_SUBPROCESS(s), r, &o, NULL, NULL); g_object_unref(s); searching = 0; if (strcmp(q, want ? want : "")) { g_free(q); g_free(o); find(); return; } g_free(q);
    for (guint i = 0; i < apps->len; i++) { struct app *a = apps->pdata[i]; a->mark = 0; }
    if (o && *o == '!') { gtk_label_set_text(GTK_LABEL(none), _("Not here? Debian has 60,000 more packages.")); gtk_widget_show(box); }
    else if (o) { char **l = g_strsplit(o, "\n", -1); int n = 0; for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", 3); if (g_strv_length(f) == 3) { struct app *a = add(f[0]); if (!a->name) { a->name = g_strdup(f[0]); a->icon = g_strdup("package-x-generic"); a->cat = g_strdup(""); a->src = g_strdup("Debian"); a->deb = 1; } put(&a->about, f[2]); a->has = *f[1] == '1'; a->mark = ++n; if (!a->row) show_row(a); else look(a); } g_strfreev(f); } g_strfreev(l); int ours = 0; for (guint i = 0; i < apps->len; i++) { struct app *a = apps->pdata[i]; ours |= !a->deb && hit(a, want); } gtk_label_set_text(GTK_LABEL(none), n ? "" : ours ? _("Nothing else by that name.") : _("Nothing by that name")); gtk_widget_hide(box); }
    g_free(o); refilter();
}
static void find(void) {
    if (searching || !want || strlen(want) < 3) return; char **w = g_strsplit(want, " ", 6); GPtrArray *v = g_ptr_array_new(); g_ptr_array_add(v, "/usr/bin/thunder"); g_ptr_array_add(v, "search"); g_ptr_array_add(v, "--raw"); for (int i = 0; w[i]; i++) if (*w[i] && *w[i] != '-') g_ptr_array_add(v, w[i]); g_ptr_array_add(v, NULL);
    GSubprocess *p = v->len > 4 ? g_subprocess_newv((const char *const *)v->pdata, G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL) : NULL; if (p) { searching = 1; gtk_label_set_text(GTK_LABEL(none), _("Looking through Debian's packages too")); g_subprocess_communicate_utf8_async(p, NULL, NULL, got, g_strdup(want)); } g_ptr_array_free(v, TRUE); g_strfreev(w);
}
static gboolean later(gpointer d) { (void)d; timer = 0; find(); return FALSE; }
static void typed(GtkSearchEntry *e, gpointer d) {
    (void)d; rows(win); g_free(want); char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(e)))); want = g_utf8_strdown(t, -1); g_free(t); for (guint i = 0; i < apps->len; i++) { struct app *a = apps->pdata[i]; a->mark = 0; }
    gtk_label_set_text(GTK_LABEL(none), ""); gtk_widget_hide(box); if (timer) g_source_remove(timer); timer = g_timeout_add(450, later, NULL); refilter();
}
static void chosen(GtkListBox *l, GtkListBoxRow *r, gpointer e) { (void)l; if (!r) return; cat = g_object_get_data(G_OBJECT(r), "cat"); if (strcmp(cat, "top")) rows(win); gtk_entry_set_text(GTK_ENTRY(e), ""); refilter(); }
static void page(const char *p) {
    GList *l = gtk_container_get_children(GTK_CONTAINER(cats)); int hit = 0; for (GList *i = l; i; i = i->next) { const char *c = g_object_get_data(G_OBJECT(i->data), "cat"); if (c && !strcmp(c, p)) { gtk_list_box_select_row(GTK_LIST_BOX(cats), i->data); hit = 1; } } g_list_free(l); if (hit) return;
    char *w = g_strdup(p); if (g_str_has_suffix(p, ".desktop")) for (guint i = 0; i < apps->len; i++) { struct app *a = apps->pdata[i]; if (g_str_has_suffix(a->desk, p)) { g_free(w); w = g_strdup(a->name); } } if (g_str_has_suffix(w, ".desktop")) { GDesktopAppInfo *d = g_desktop_app_info_new(w); if (d) { g_free(w); w = g_strdup(g_app_info_get_name(G_APP_INFO(d))); g_object_unref(d); } } gtk_entry_set_text(GTK_ENTRY(srch), w); g_free(w);
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); g_set_prgname("thunder-store"); th_only("thunder-store", argc > 1 ? argv[1] : NULL, page); GSubprocess *p = ask(); th_style(); apps = g_ptr_array_new(); by = g_hash_table_new(g_str_hash, g_str_equal); cat = "top";
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(win), _("Apps")); th_class(win, "th", 1); gtk_window_set_default_size(GTK_WINDOW(win), 920, 640); gtk_window_set_icon_name(GTK_WINDOW(win), "thunder-store"); GtkWidget *h = th_box(0, 0, 0), *s = th_box(1, 8, 0), *m = th_box(1, 10, 18), *in = th_box(1, 4, 0), *b; gtk_container_add(GTK_CONTAINER(win), h); th_class(s, "side", 1); g_object_set(m, "margin-bottom", 0, NULL); cats = gtk_list_box_new(); list = gtk_list_box_new();
    for (unsigned i = 0; i < G_N_ELEMENTS(cs); i++) {
        GtkWidget *r = gtk_list_box_row_new(); gtk_container_add(GTK_CONTAINER(cats), r); if (!cs[i][0]) { GtkWidget *l = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL); g_object_set(l, "margin-top", 4, "margin-bottom", 4, NULL); gtk_container_add(GTK_CONTAINER(r), l); gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(r), FALSE); gtk_widget_set_sensitive(r, FALSE); continue; }
        b = th_box(0, 10, 0); th_add(b, th_icon(cs[i][2], 16), 0); th_add(b, th_label(_(cs[i][1]), NULL), 0); gtk_container_add(GTK_CONTAINER(r), b); g_object_set_data(G_OBJECT(r), "cat", (gpointer)cs[i][0]);
    }
    th_add(s, th_scroll(cats), 1); th_end(s, th_button(_("Updates"), NULL, updates, NULL)); gtk_widget_set_size_request(s, 200, -1); th_add(h, s, 0); th_add(h, m, 1); srch = th_add(m, gtk_search_entry_new(), 0); gtk_entry_set_placeholder_text(GTK_ENTRY(srch), _("Search for an app"));
    if (th_live()) th_add(m, th_wrap(_("You're running from the stick, so what you install here is gone after a restart. Install ThunderOS to a disk to keep it."), "note", 80), 0);
    none = th_wrap("", "dim", 60); box = th_button(_("Search those too"), NULL, more, NULL); gtk_widget_set_halign(box, GTK_ALIGN_START); g_object_set(none, "margin-start", 10, "margin-top", 8, NULL); g_object_set(box, "margin-start", 10, "margin-bottom", 16, NULL); gtk_widget_set_no_show_all(box, TRUE); th_add(in, list, 0); th_add(in, none, 0); th_add(in, box, 0); th_add(m, th_scroll(in), 1);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE); gtk_list_box_set_filter_func(GTK_LIST_BOX(list), filter, NULL, NULL); gtk_list_box_set_sort_func(GTK_LIST_BOX(list), sort, NULL, NULL); gtk_list_box_set_header_func(GTK_LIST_BOX(list), head, NULL, NULL); load(p); g_ptr_array_sort(apps, order); rows(NULL);
    g_signal_connect(srch, "search-changed", G_CALLBACK(typed), NULL); g_signal_connect(cats, "row-selected", G_CALLBACK(chosen), srch); gtk_list_box_select_row(GTK_LIST_BOX(cats), gtk_list_box_get_row_at_index(GTK_LIST_BOX(cats), 0)); g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL); g_signal_connect(win, "focus-in-event", G_CALLBACK(back), NULL); gtk_widget_show_all(win); for (guint i = 0; i < apps->len; i++) look(apps->pdata[i]); if (argc > 1) page(argv[1]); g_idle_add_full(G_PRIORITY_LOW, rows, NULL, NULL); gtk_main(); return 0;
}
