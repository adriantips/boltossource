// Monitor: who's using the computer, and a way to stop them. A program is one line together with everything it started.
#include "th.h"
#include <errno.h>
#include <signal.h>
#include <pwd.h>
#include <sys/statvfs.h>
enum { ICON, NAME, CPU, MEM, PID, USER, CPUT, MEMT, SEEN, COLS };
static GtkWidget *win, *tree, *endb, *g1, *g2, *l1, *l2, *l3; static GtkListStore *st; static double hc[120], hm[120]; static GHashTable *was, *icons, *names, *apps, *ps, *rows; static unsigned long lb; static gint64 lt; static long hz, pgsz; static int ncpu, stamp, all, over; static double used;
struct pr { int pid, up; uid_t u; char run[20], *name, *dir; double cpu, mem, gc, gm; struct pr *top; };
static struct pr os = { .name = "ThunderOS" };      // whoever isn't a program is part of this one
static gboolean graph(GtkWidget *w, cairo_t *c, gpointer d) {
    double *v = d, W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w); GdkRGBA k, l; GtkStyleContext *s = gtk_widget_get_style_context(w); gtk_style_context_get_color(s, 0, &l); if (!gtk_style_context_lookup_color(s, "ac", &k)) k = l; l.alpha = .15; gdk_cairo_set_source_rgba(c, &l); cairo_set_line_width(c, 1); for (int i = 0; i <= 4; i++) { double y = (int)(i * (H - 1) / 4) + .5; cairo_move_to(c, 0, y); cairo_line_to(c, W, y); } cairo_stroke(c);
    cairo_move_to(c, 0, H); for (int i = 0; i < 120; i++) cairo_line_to(c, i * W / 119, H - v[i] * (H - 1)); cairo_line_to(c, W, H); cairo_close_path(c); GdkRGBA f = k; f.alpha = .18; gdk_cairo_set_source_rgba(c, &f); cairo_fill(c); for (int i = 0; i < 120; i++) { double y = H - v[i] * (H - 1); if (i) cairo_line_to(c, i * W / 119, y); else cairo_move_to(c, 0, y); } gdk_cairo_set_source_rgba(c, &k); cairo_set_line_width(c, 1.5); cairo_stroke(c); return FALSE;
}
static void bytes(char *b, double v) { if (v >= 1e9) g_snprintf(b, 32, "%.1f %s", v / 1e9, _("GB")); else if (v >= 1e6) g_snprintf(b, 32, "%.0f %s", v / 1e6, _("MB")); else g_snprintf(b, 32, "%.0f %s", v / 1e3, _("kB")); }
static void learn(void) { icons = g_hash_table_new(g_str_hash, g_str_equal); names = g_hash_table_new(g_str_hash, g_str_equal); apps = g_hash_table_new(g_str_hash, g_str_equal); GList *l = g_app_info_get_all(); for (GList *i = l; i; i = i->next) { const char *x = g_app_info_get_executable(i->data); GIcon *ic = g_app_info_get_icon(i->data); if (x && ic) { char *b = g_path_get_basename(x); b[MIN(strlen(b), 15)] = 0; if (g_app_info_should_show(i->data) || g_str_has_prefix(b, "thunder-")) g_hash_table_add(apps, g_strdup(b)); if (g_app_info_should_show(i->data) || !g_hash_table_contains(icons, b)) { g_hash_table_insert(icons, b, g_object_ref(ic)); g_hash_table_insert(names, b, g_strdup(g_app_info_get_name(i->data))); } } } g_list_free_full(l, g_object_unref); }
static void freed(gpointer d) { struct pr *p = d; g_free(p->name); g_free(p->dir); g_free(p); }
// The kernel cuts names at 15 letters. The rest is in the command line
static char *called(const char *n, const char *run) {
    const char *k = g_hash_table_lookup(names, run); if (k) return g_strdup(k); if (strlen(run) < 15) return g_strdup(run); char b[64], *c = NULL, *r = NULL; g_snprintf(b, sizeof b, "/proc/%s/cmdline", n);
    if (g_file_get_contents(b, &c, NULL, NULL)) { char *x = strrchr(c, '/'); x = x ? x + 1 : c; if (g_str_has_prefix(x, run)) r = g_strdup(x); } g_free(c); return r ? r : g_strdup(run);
}
static int ours(const char *d) { return g_str_has_prefix(d, "/usr/") ? !g_str_has_prefix(d, "/usr/local/") : g_str_has_prefix(d, "/bin") || g_str_has_prefix(d, "/sbin") || g_str_has_prefix(d, "/lib"); }
// Whose line does it go on? Its own if it's a program or came from outside, else its parent's
static struct pr *top(struct pr *p) {
    static const char *const wine[] = { "services.exe", "winedevice.exe", "plugplay.exe", "explorer.exe", "svchost.exe", "rpcss.exe", "conhost.exe", "start.exe", "wineserver", NULL };
    if (p->top) return p->top; p->top = &os; struct pr *q = g_hash_table_lookup(ps, GINT_TO_POINTER(p->up)), *t = q && q->pid != 1 ? top(q) : &os; int out = p->dir && !ours(p->dir) && !g_strv_contains(wine, p->run);
    if (t != &os && (!strcmp(p->run, t->run) || (out && !g_strcmp0(p->dir, t->dir)))) return p->top = t;
    return p->top = out || g_hash_table_contains(apps, p->run) ? p : t;
}
static void row(struct pr *p, double cpu, double mem) {
    static GIcon *gear; if (!gear) gear = g_themed_icon_new("application-x-executable"); if (!g_hash_table_contains(icons, "")) g_hash_table_insert(icons, "", g_themed_icon_new("thunder"));
    char c1[16] = "", c2[32]; if (cpu >= .1) g_snprintf(c1, 16, "%.1f%%", MIN(cpu, 100)); bytes(c2, mem); GtkTreeIter *it = g_hash_table_lookup(rows, GINT_TO_POINTER(p->pid)), x; GIcon *ic = g_hash_table_lookup(icons, p->run); int put = !it || !over;      // under the mouse nobody changes places
    if (!it) { struct passwd *pw = getpwuid(p->u); gtk_list_store_append(st, &x); it = gtk_tree_iter_copy(&x); g_hash_table_insert(rows, GINT_TO_POINTER(p->pid), it); gtk_list_store_set(st, it, PID, p->pid, USER, pw ? pw->pw_name : "?", -1); }
    gtk_list_store_set(st, it, ICON, ic ? ic : gear, NAME, p->name, CPUT, c1, MEMT, c2, SEEN, stamp, -1); if (put) gtk_list_store_set(st, it, CPU, cpu, MEM, mem, -1);
}
// Programs share a lot, so together they'd claim more memory than there is. Scaled down, it adds up to the number at the top
static void show(void) {
    GHashTableIter h; gpointer v; double sum = 0, c = 0, m = 0; stamp++; g_hash_table_iter_init(&h, ps); while (g_hash_table_iter_next(&h, NULL, &v)) { struct pr *p = v; sum += p->mem; p->gc = p->gm = 0; } double k = sum > used && sum > 0 ? used / sum : 1;
    g_hash_table_iter_init(&h, ps); while (g_hash_table_iter_next(&h, NULL, &v)) { struct pr *p = v, *t = all ? p : top(p); t->gc += p->cpu; t->gm += p->mem * k; }
    g_hash_table_iter_init(&h, ps); while (g_hash_table_iter_next(&h, NULL, &v)) { struct pr *p = v; if (all || p->top == p) { row(p, p->gc, p->gm); c += p->gc; m += p->gm; } }
    if (!all) row(&os, MAX(hc[119] * 100 - c, 0), MAX(used - m, 0)); GtkTreeIter i; gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(st), &i);
    while (ok) { int seen, pid; gtk_tree_model_get(GTK_TREE_MODEL(st), &i, SEEN, &seen, PID, &pid, -1); if (seen != stamp) { g_hash_table_remove(rows, GINT_TO_POINTER(pid)); ok = gtk_list_store_remove(st, &i); } else ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(st), &i); }
}
static gboolean gone(gpointer pid, gpointer v, gpointer d) { (void)v; (void)d; return !g_hash_table_contains(ps, pid); }
// Time passed comes from a clock, not from the idle count: a core that sleeps only hands in its idle time when it wakes up
static gboolean poll_(gpointer d) {
    (void)d; unsigned long v[8] = { 0 }; char b[4096], t[32], t2[32]; FILE *f = fopen("/proc/stat", "r"); if (f) { if (fscanf(f, "cpu %lu %lu %lu %lu %lu %lu %lu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) < 4) v[3] = 1; fclose(f); } unsigned long busy = v[0] + v[1] + v[2] + v[5] + v[6]; gint64 at = g_get_monotonic_time(); double dt = MAX((at - lt) / 1e6 * hz * ncpu, 1), p = lt && busy > lb ? (busy - lb) / dt : 0; lb = busy; lt = at;
    unsigned long mt = 1, ma = 0; f = fopen("/proc/meminfo", "r"); if (f) { while (fgets(b, sizeof b, f)) { sscanf(b, "MemTotal: %lu", &mt); sscanf(b, "MemAvailable: %lu", &ma); } fclose(f); } used = (mt - ma) * 1024.; memmove(hc, hc + 1, sizeof hc - sizeof *hc); memmove(hm, hm + 1, sizeof hm - sizeof *hm); hc[119] = CLAMP(p, 0, 1); hm[119] = CLAMP(1 - (double)ma / mt, 0, 1);
    g_snprintf(b, sizeof b, _("Processor  %d%%"), (int)(hc[119] * 100 + .5)); gtk_label_set_text(GTK_LABEL(l1), b); bytes(t, used); bytes(t2, mt * 1024.); g_snprintf(b, sizeof b, _("Memory  %s of %s"), t, t2); gtk_label_set_text(GTK_LABEL(l2), b); struct statvfs s; double up = 0; f = fopen("/proc/uptime", "r"); if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); } if (!statvfs("/", &s)) { bytes(t, (double)s.f_bavail * s.f_frsize); bytes(t2, (double)s.f_blocks * s.f_frsize); g_snprintf(b, sizeof b, _("Disk: %s free of %s.  On for %d h %02d min.  %d processors"), t, t2, (int)up / 3600, (int)up / 60 % 60, ncpu); gtk_label_set_text(GTK_LABEL(l3), b); }
    g_hash_table_remove_all(ps); GDir *g = g_dir_open("/proc", 0, NULL); const char *n;
    while (g && (n = g_dir_read_name(g))) {
        if (!g_ascii_isdigit(*n)) continue; g_snprintf(b, sizeof b, "/proc/%s/stat", n); f = fopen(b, "r"); if (!f) continue; int got = (int)fread(b, 1, sizeof b - 1, f), mum = 0; struct stat sb; uid_t u = fstat(fileno(f), &sb) ? 0 : sb.st_uid; fclose(f); if (got <= 0) continue; b[got] = 0; char *a = strchr(b, '('), *z = strrchr(b, ')'), *x; if (!a || !z) continue; *z = 0; a++;
        unsigned long ut = 0, kt = 0; long rss = 0; if (sscanf(z + 2, "%*c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %*d %*d %*d %*d %*d %*d %*u %*u %ld", &mum, &ut, &kt, &rss) != 4) continue; int pid = atoi(n); gpointer key = GINT_TO_POINTER(pid); unsigned long now = ut + kt, old = GPOINTER_TO_SIZE(g_hash_table_lookup(was, key)); g_hash_table_insert(was, key, GSIZE_TO_POINTER(now ? now : 1));
        struct pr *q = g_new0(struct pr, 1); q->pid = pid; q->up = mum; q->u = u; q->cpu = old && now >= old ? MIN((now - old) * 100 / dt, 100) : 0; q->mem = (double)rss * pgsz; g_strlcpy(q->run, a, sizeof q->run); q->name = called(n, a);
        if (u == getuid()) { char l[64]; g_snprintf(l, sizeof l, "/proc/%s/exe", n); if ((x = g_file_read_link(l, NULL))) { q->dir = g_path_get_dirname(x); g_free(x); } } g_hash_table_insert(ps, key, q);
    }
    if (g) g_dir_close(g); g_hash_table_foreach_remove(was, gone, NULL); show(); gtk_widget_queue_draw(g1); gtk_widget_queue_draw(g2); return TRUE;
}
static int chosen(char **name) { GtkTreeModel *m; GtkTreeIter i; int pid = 0; if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), &m, &i)) gtk_tree_model_get(m, &i, PID, &pid, NAME, name, -1); return pid; }
// Asked nicely first. Four seconds later it's no question any more, for the helpers too
static void end(GtkWidget *w, gpointer d) {
    (void)w; (void)d; char *n = NULL, *q; int p = chosen(&n); if (!p) return; struct pr *a = g_hash_table_lookup(ps, GINT_TO_POINTER(p)); GHashTableIter h; gpointer v;
    if (kill(p, 0) && errno == EPERM) { q = g_strdup_printf(_("%s belongs to the system, so it stays."), n); th_say(win, q); g_free(q); g_free(n); return; }
    int desk = a && a->u == getuid() && (!strcmp(a->run, "labwc") || !strcmp(a->run, "session") || g_str_has_prefix(a->run, "dbus-run-")); q = g_strdup_printf(_("End %s?"), n);
    if (th_ask(win, q, desk ? _("It's part of the desktop. Everything open closes with it.") : _("Anything it hasn't saved is lost."), _("End it"))) {
        GString *c = g_string_new("sleep 4; kill -9"); g_hash_table_iter_init(&h, ps); while (g_hash_table_iter_next(&h, NULL, &v)) { struct pr *x = v; if (desk ? x->u == getuid() && !strcmp(x->run, "labwc") : x->pid == p || (!all && x->top && x->top->pid == p)) { g_string_append_printf(c, " %d", x->pid); if (desk) p = x->pid; } }
        if (!kill(p, SIGTERM)) th_run(c->str); g_string_free(c, TRUE);
    }
    g_free(q); g_free(n);
}
static int bycpu(GtkTreeModel *m, GtkTreeIter *a, GtkTreeIter *b, gpointer d) { (void)d; double c[2], r[2]; gtk_tree_model_get(m, a, CPU, c, MEM, r, -1); gtk_tree_model_get(m, b, CPU, c + 1, MEM, r + 1, -1); int x = (int)(c[0] * 10), y = (int)(c[1] * 10); return x != y ? (x > y) - (x < y) : (r[0] > r[1]) - (r[0] < r[1]); }
static void extra(void) { for (int i = 3; i < 5; i++) gtk_tree_view_column_set_visible(gtk_tree_view_get_column(GTK_TREE_VIEW(tree), i), all); }
static gboolean mouse(GtkWidget *w, GdkEventCrossing *e, gpointer d) { (void)w; (void)d; over = e->type == GDK_ENTER_NOTIFY; return FALSE; }
static void every(GtkToggleButton *b, gpointer d) { (void)d; all = gtk_toggle_button_get_active(b); extra(); g_hash_table_remove_all(rows); gtk_list_store_clear(st); show(); }
static void sel(void) { char *n = NULL; gtk_widget_set_sensitive(endb, chosen(&n) > 0); g_free(n); }
static void column(const char *t, int txt, int by, int right, int wide) { GtkCellRenderer *r = gtk_cell_renderer_text_new(); GtkTreeViewColumn *c = gtk_tree_view_column_new(); gtk_tree_view_column_set_title(c, t); if (txt == NAME) { GtkCellRenderer *i = gtk_cell_renderer_pixbuf_new(); gtk_tree_view_column_pack_start(c, i, FALSE); gtk_tree_view_column_add_attribute(c, i, "gicon", ICON); g_object_set(i, "xpad", 6, "ypad", 3, NULL); } gtk_tree_view_column_pack_start(c, r, TRUE); gtk_tree_view_column_add_attribute(c, r, "text", txt); g_object_set(r, "xalign", right ? 1. : 0., "ellipsize", PANGO_ELLIPSIZE_END, NULL); gtk_tree_view_column_set_alignment(c, right ? 1 : 0); gtk_tree_view_column_set_sort_column_id(c, by); gtk_tree_view_column_set_resizable(c, TRUE); gtk_tree_view_column_set_min_width(c, wide); gtk_tree_view_column_set_expand(c, txt == NAME); gtk_tree_view_append_column(GTK_TREE_VIEW(tree), c); }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-monitor", _("Monitor"), "utilities-system-monitor", 640, 600); hz = sysconf(_SC_CLK_TCK); pgsz = sysconf(_SC_PAGESIZE); ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN); was = g_hash_table_new(NULL, NULL); ps = g_hash_table_new_full(NULL, NULL, NULL, freed); rows = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)gtk_tree_iter_free); learn();
    GtkWidget *v = th_box(1, 12, 16), *h = th_box(0, 14, 0), *a = th_box(1, 6, 0), *b = th_box(1, 6, 0), *f = th_box(0, 8, 0); gtk_box_set_homogeneous(GTK_BOX(h), TRUE); gtk_container_add(GTK_CONTAINER(win), v); th_add(v, h, 0); th_add(h, a, 1); th_add(h, b, 1); l1 = th_add(a, th_label(_("Processor"), "h2"), 0); l2 = th_add(b, th_label(_("Memory"), "h2"), 0); g1 = th_add(a, gtk_drawing_area_new(), 0); g2 = th_add(b, gtk_drawing_area_new(), 0); gtk_widget_set_size_request(g1, -1, 90); gtk_widget_set_size_request(g2, -1, 90); g_signal_connect(g1, "draw", G_CALLBACK(graph), hc); g_signal_connect(g2, "draw", G_CALLBACK(graph), hm);
    st = gtk_list_store_new(COLS, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_DOUBLE, G_TYPE_DOUBLE, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT); tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st)); column(_("Program"), NAME, NAME, 0, 180); column(_("Processor"), CPUT, CPU, 1, 80); column(_("Memory"), MEMT, MEM, 1, 80); column(_("User"), USER, USER, 0, 104); column(_("Number"), PID, PID, 1, 60); extra(); gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(st), CPU, bycpu, NULL, NULL); gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(st), CPU, GTK_SORT_DESCENDING); gtk_tree_view_set_search_column(GTK_TREE_VIEW(tree), NAME); g_signal_connect(tree, "enter-notify-event", G_CALLBACK(mouse), NULL); g_signal_connect(tree, "leave-notify-event", G_CALLBACK(mouse), NULL); th_add(v, th_scroll(tree), 1);
    l3 = th_add(f, th_label("", "tiny"), 1); g_signal_connect(th_add(f, gtk_check_button_new_with_label(_("Show everything")), 0), "toggled", G_CALLBACK(every), NULL); endb = th_add(f, th_button(_("End it"), NULL, end, NULL), 0); gtk_widget_set_sensitive(endb, FALSE); th_add(v, f, 0); g_signal_connect_swapped(gtk_tree_view_get_selection(GTK_TREE_VIEW(tree)), "changed", G_CALLBACK(sel), NULL); poll_(NULL); g_timeout_add(1500, poll_, NULL); gtk_widget_show_all(win); gtk_main(); return 0;
}
