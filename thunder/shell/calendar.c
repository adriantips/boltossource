// Calendar: a month, and what's on it. One event per line in ~/.local/share/thunder/calendar: date, time or -, repeats (n w m y), title.
// The panel reads the same file and speaks up when something starts.
#include "th.h"
#include <langinfo.h>
struct ev { GDate d; char at[6], rep; char *t; };
static GPtrArray *evs; static GDate sel, view; static GtkWidget *win, *title, *day, *list, *what, *hour, *min, *allday, *rep, *cell[42], *num[42], *txt[42]; static char *path; static int mon1;

static int on(struct ev *e, const GDate *d) {
    int n = g_date_days_between(&e->d, d); if (n < 0) return 0; if (!n) return 1; int last = g_date_get_days_in_month(g_date_get_month(d), g_date_get_year(d)), dd = MIN(g_date_get_day(&e->d), last);
    return e->rep == 'w' ? n % 7 == 0 : e->rep == 'm' ? g_date_get_day(d) == dd : e->rep == 'y' ? g_date_get_month(d) == g_date_get_month(&e->d) && g_date_get_day(d) == dd : 0;
}
static int early(gconstpointer a, gconstpointer b) { const struct ev *x = *(struct ev **)a, *y = *(struct ev **)b; int c = strcmp(x->at, y->at); return c ? c : g_utf8_collate(x->t, y->t); }
static void load(void) {
    char *s = NULL; if (!g_file_get_contents(path, &s, NULL, NULL)) return; char **l = g_strsplit(s, "\n", -1); g_free(s);
    for (int i = 0; l[i]; i++) { char **f = g_strsplit(l[i], "\t", 4); int y, m, d; if (g_strv_length(f) == 4 && sscanf(f[0], "%d-%d-%d", &y, &m, &d) == 3 && g_date_valid_dmy(d, m, y)) { struct ev *e = g_new0(struct ev, 1); g_date_set_dmy(&e->d, d, m, y); g_strlcpy(e->at, f[1], 6); e->rep = *f[2]; e->t = g_strdup(f[3]); g_ptr_array_add(evs, e); } g_strfreev(f); }
    g_strfreev(l); g_ptr_array_sort(evs, early);
}
static void save(void) { GString *s = g_string_new(NULL); for (guint i = 0; i < evs->len; i++) { struct ev *e = evs->pdata[i]; g_string_append_printf(s, "%04d-%02d-%02d\t%s\t%c\t%s\n", g_date_get_year(&e->d), g_date_get_month(&e->d), g_date_get_day(&e->d), e->at, e->rep, e->t); } g_file_set_contents(path, s->str, -1, NULL); g_string_free(s, TRUE); }
static void draw(void);
static void drop(GtkWidget *w, gpointer d) { (void)w; struct ev *e = d; if (e->rep != 'n' && !th_ask(win, _("This one repeats."), _("Deleting it takes every one of them off the calendar."), _("Delete"))) return; g_ptr_array_remove(evs, e); g_free(e->t); g_free(e); save(); draw(); }
static void draw(void) {
    char b[128]; g_date_strftime(b, 128, _("%OB %Y"), &view); gtk_label_set_text(GTK_LABEL(title), b); GDate d = view, now; g_date_set_time_t(&now, time(NULL)); int lead = ((int)g_date_get_weekday(&view) - (mon1 ? 1 : 7) + 7) % 7; g_date_subtract_days(&d, lead);
    for (int i = 0; i < 42; i++) {
        g_snprintf(b, 128, "%d", g_date_get_day(&d)); gtk_label_set_text(GTK_LABEL(num[i]), b); th_class(num[i], "dim", g_date_get_month(&d) != g_date_get_month(&view)); th_class(cell[i], "today", !g_date_compare(&d, &now)); th_class(cell[i], "on", !g_date_compare(&d, &sel));
        GString *s = g_string_new(NULL); int n = 0; for (guint k = 0; k < evs->len; k++) if (on(evs->pdata[k], &d) && n++ < 2) g_string_append_printf(s, "%s%s", s->len ? "\n" : "", ((struct ev *)evs->pdata[k])->t); if (n > 2) g_string_append_printf(s, ngettext("\n%d more", "\n%d more", n - 2), n - 2); gtk_label_set_text(GTK_LABEL(txt[i]), s->str); g_string_free(s, TRUE); g_date_add_days(&d, 1);
    }
    g_date_strftime(b, 128, _("%A %-d %B"), &sel); gtk_label_set_text(GTK_LABEL(day), b); th_empty(list); int n = 0;
    for (guint k = 0; k < evs->len; k++) { struct ev *e = evs->pdata[k]; if (!on(e, &sel)) continue; n++; GtkWidget *h = th_box(0, 8, 0), *v = th_box(1, 0, 0), *l = th_label(e->t, NULL); gtk_label_set_line_wrap(GTK_LABEL(l), TRUE); gtk_label_set_max_width_chars(GTK_LABEL(l), 22); th_add(v, l, 0); char *at = th_hm(e->at); g_snprintf(b, 128, "%s%s", *e->at == '-' ? _("All day") : at, e->rep == 'w' ? _(", every week") : e->rep == 'm' ? _(", every month") : e->rep == 'y' ? _(", every year") : ""); g_free(at); th_add(v, th_label(b, "tiny"), 0); th_add(h, v, 1); th_add(h, th_tool("window-close-symbolic", _("Delete"), drop, e), 0); th_add(list, h, 0); }
    if (!n) th_add(list, th_label(_("Nothing planned"), "dim"), 0); gtk_widget_show_all(list);
}
static void pick(GtkWidget *w, gpointer p) { (void)w; GDate d = view; g_date_subtract_days(&d, ((int)g_date_get_weekday(&view) - (mon1 ? 1 : 7) + 7) % 7); g_date_add_days(&d, GPOINTER_TO_INT(p)); sel = d; if (g_date_get_month(&d) != g_date_get_month(&view)) { view = d; g_date_set_day(&view, 1); } draw(); }
static void step(GtkWidget *w, gpointer p) { (void)w; int n = GPOINTER_TO_INT(p); if (!n) { g_date_set_time_t(&sel, time(NULL)); view = sel; g_date_set_day(&view, 1); } else if (n > 0) g_date_add_months(&view, 1); else g_date_subtract_months(&view, 1); draw(); }
static void add(GtkWidget *w, gpointer p) {
    (void)w; (void)p; char *t = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(what)))); g_strdelimit(t, "\t\n", ' '); if (!*t) { g_free(t); gtk_widget_grab_focus(what); return; } struct ev *e = g_new0(struct ev, 1); e->d = sel; e->t = t; e->rep = *gtk_combo_box_get_active_id(GTK_COMBO_BOX(rep));
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(allday))) strcpy(e->at, "-"); else g_snprintf(e->at, 6, "%02d:%02d", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(hour)) % 24, gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(min)) % 60);
    g_ptr_array_add(evs, e); g_ptr_array_sort(evs, early); save(); gtk_entry_set_text(GTK_ENTRY(what), ""); gtk_combo_box_set_active(GTK_COMBO_BOX(rep), 0); draw();
}
static void whole(void) { int y = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(allday)); gtk_widget_set_sensitive(hour, !y); gtk_widget_set_sensitive(min, !y); }
static gboolean two(GtkSpinButton *s) { char b[4]; g_snprintf(b, 4, "%02d", gtk_spin_button_get_value_as_int(s) % 100); gtk_entry_set_text(GTK_ENTRY(s), b); return TRUE; }

int main(int argc, char **argv) {
    gtk_init(&argc, &argv); win = th_window("thunder-calendar", _("Calendar"), "office-calendar", 900, 560); path = th_data("calendar"); evs = g_ptr_array_new(); load(); mon1 = *nl_langinfo(_NL_TIME_FIRST_WEEKDAY) != 1; g_date_set_time_t(&sel, time(NULL)); view = sel; g_date_set_day(&view, 1);
    GtkWidget *h = th_box(0, 0, 0), *l = th_box(1, 10, 16), *t = th_box(0, 6, 0), *r = th_box(1, 10, 0), *g = gtk_grid_new(); gtk_container_add(GTK_CONTAINER(win), h); th_add(h, l, 1); th_class(r, "side", 1); gtk_widget_set_size_request(r, 250, -1); th_add(h, r, 0);
    title = th_add(t, th_label("", "h1"), 1); th_add(t, th_button(_("Today"), NULL, step, GINT_TO_POINTER(0)), 0); th_add(t, th_tool("go-previous-symbolic", _("Last month"), step, GINT_TO_POINTER(-1)), 0); th_add(t, th_tool("go-next-symbolic", _("Next month"), step, GINT_TO_POINTER(1)), 0); th_add(l, t, 0);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE); gtk_grid_set_row_spacing(GTK_GRID(g), 4); gtk_grid_set_column_spacing(GTK_GRID(g), 4); th_add(l, g, 1);
    GDate d; g_date_set_dmy(&d, mon1 ? 1 : 7, 1, 2024); for (int i = 0; i < 7; i++) { char b[32]; g_date_strftime(b, 32, "%a", &d); GtkWidget *w = th_label(b, "dim"); gtk_widget_set_margin_start(w, 9); gtk_grid_attach(GTK_GRID(g), w, i, 0, 1, 1); g_date_add_days(&d, 1); }
    for (int i = 0; i < 42; i++) { GtkWidget *b = cell[i] = gtk_button_new(), *v = th_box(1, 0, 0); th_class(b, "day", 1); num[i] = th_add(v, th_label("", NULL), 0); txt[i] = th_add(v, th_label("", "tiny"), 0); gtk_label_set_ellipsize(GTK_LABEL(txt[i]), PANGO_ELLIPSIZE_END); gtk_container_add(GTK_CONTAINER(b), v); gtk_widget_set_vexpand(b, TRUE); g_signal_connect(b, "clicked", G_CALLBACK(pick), GINT_TO_POINTER(i)); gtk_grid_attach(GTK_GRID(g), b, i % 7, 1 + i / 7, 1, 1); }
    day = th_label("", "h2"); g_object_set(day, "margin", 6, NULL); th_add(r, day, 0); list = th_box(1, 8, 6); th_add(r, th_scroll(list), 1); GtkWidget *f = th_box(1, 8, 6), *tm = th_box(0, 6, 0); what = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(what), _("Add something")); th_add(f, what, 0);
    allday = gtk_check_button_new_with_label(_("All day")); hour = gtk_spin_button_new_with_range(0, 23, 1); min = gtk_spin_button_new_with_range(0, 59, 5); gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(hour), TRUE); gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(min), TRUE); g_signal_connect(hour, "output", G_CALLBACK(two), NULL); g_signal_connect(min, "output", G_CALLBACK(two), NULL); gtk_entry_set_width_chars(GTK_ENTRY(hour), 2); gtk_entry_set_width_chars(GTK_ENTRY(min), 2); gtk_spin_button_set_value(GTK_SPIN_BUTTON(hour), 9);
    th_add(tm, hour, 1); th_add(tm, th_label(":", NULL), 0); th_add(tm, min, 1); th_add(f, tm, 0); th_add(f, allday, 0); rep = th_drop(); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rep), "n", _("Just once")); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rep), "w", _("Every week")); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rep), "m", _("Every month")); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rep), "y", _("Every year")); gtk_combo_box_set_active(GTK_COMBO_BOX(rep), 0); th_add(f, rep, 0); th_add(f, th_button(_("Add"), "main", add, NULL), 0); th_add(r, f, 0);
    g_signal_connect(allday, "toggled", G_CALLBACK(whole), NULL); g_signal_connect(what, "activate", G_CALLBACK(add), NULL); draw(); gtk_widget_show_all(win); gtk_main(); return 0;
}
