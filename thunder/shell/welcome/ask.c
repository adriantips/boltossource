// The questions everybody gets.
#include "wel.h"

static GtkWidget *row(GtkWidget *l, const char *id, const char *name, int on) {
    GtkWidget *r = gtk_list_box_row_new(), *t = th_label(name, NULL); g_object_set(t, "margin", 9, "margin-start", 12, NULL); gtk_container_add(GTK_CONTAINER(r), t); g_object_set_data_full(G_OBJECT(r), "id", g_strdup(id), g_free); gtk_container_add(GTK_CONTAINER(l), r);
    if (on) { gtk_list_box_select_row(GTK_LIST_BOX(l), GTK_LIST_BOX_ROW(r)); g_object_set_data(G_OBJECT(l), "on", r); } return r;
}
static gboolean see(gpointer l) { GtkWidget *r = g_object_get_data(l, "on"); if (r && gtk_widget_get_mapped(r)) gtk_widget_grab_focus(r); g_object_unref(l); return FALSE; }
static const char *idof(GtkListBoxRow *r) { return g_object_get_data(G_OBJECT(r), "id"); }

// ---- language. The guess for the keyboard comes along, until they've picked one
static int own; static char *kb;
static gboolean same(gpointer d) { (void)d; go(0); return FALSE; }
static void spoke(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; if (!strcmp(idof(r), th_lang())) return; th_setlang(idof(r)); if (!own) { g_free(kb); kb = g_strdup(th_keyof(idof(r))); th_setkeys(kb); } th_run("thunder-shell reload"); g_idle_add(same, NULL); }
void m_lang(GtkWidget *p) { GtkWidget *l = rows(p, spoke, 1); for (int i = 0; th_langs[i]; i += 2) row(l, th_langs[i], th_langs[i + 1], !strcmp(th_langs[i], th_lang())); g_timeout_add(60, see, g_object_ref(l)); }

static GtkWidget *hint2;
static void swaps(void) { char *a, *b; th_kbd(&a, &b); gtk_widget_set_visible(hint2, !strcmp(b, "us")); g_free(a); g_free(b); }
static void keyed(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; own = 1; g_free(kb); kb = g_strdup(idof(r)); th_setkeys(kb); swaps(); th_run("thunder-shell reload"); }
void m_keys(GtkWidget *p) {
    if (!kb) { char *b; th_kbd(&kb, &b); g_free(b); }
    GtkWidget *l = rows(p, keyed, 1), *e = gtk_entry_new(); const char *const *k = th_abc(th_keys); for (int i = 0; k[i]; i += 2) row(l, k[i], _(k[i + 1]), !strcmp(k[i], kb)); gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Try it here")); gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE); th_add(p, e, 0); hint2 = th_add(p, th_wrap(_("Win + Space switches between this one and English."), "dim", 70), 0); gtk_widget_set_no_show_all(hint2, TRUE); swaps(); g_timeout_add(60, see, g_object_ref(l));
}
void m_air(GtkWidget *p) { GtkWidget *c = th_box(1, 0, 0); th_class(c, "card", 1); th_add(p, c, 1); th_add(c, th_wifi(300), 1); }
static void looked(void) { th_apply(); th_run("thunder-shell reload"); }
void m_look(GtkWidget *p) { th_looks(p, win, looked, 136); }

// ---- extras: what the catalogue calls "first", ours first because they need no internet
struct want { char *id, *name, *icon, *why; int on, state; GtkWidget *say, *bar; }; static GPtrArray *all; static struct th_job *job; static guint cur; static int told;
static void ask(void) {
    if (all) return; all = g_ptr_array_new(); char *o = NULL, *v[] = { "/usr/bin/thunder", "apps", "--raw", NULL }; g_spawn_sync(NULL, v, NULL, 0, NULL, NULL, &o, NULL, NULL, NULL); char **l = g_strsplit(o ? o : "", "\n", 0);
    for (int pass = 0; pass < 2; pass++) for (int i = 0; l[i]; i++) {
        char **f = g_strsplit(l[i], "\t", 0); int pack = g_strv_length(f) > 11 && !strcmp(f[7], "ThunderOS"); const char *t = g_strv_length(f) > 11 ? f[11] : "";
        // A language of its own means: only for the people who write it, and then it's ticked already
        if (*t && (*t == '1' || g_str_has_prefix(th_lang(), t)) && f[5][0] == '0' && pack == !pass) { struct want *w = g_new0(struct want, 1); w->id = g_strdup(f[0]); w->name = g_strdup(f[1]); w->icon = g_strdup(f[3]); w->why = g_strdup(f[4]); w->on = *t != '1'; g_ptr_array_add(all, w); } g_strfreev(f);
    } g_strfreev(l); g_free(o);
}
int wants(void) { int k = 0; for (guint i = 0; all && i < all->len; i++) k += ((struct want *)all->pdata[i])->on; return k; }
int busy(void) { extern int working; return job || working; }
static void tick(GtkToggleButton *b, gpointer w) { ((struct want *)w)->on = gtk_toggle_button_get_active(b); }
static void flip(GtkListBox *l, GtkListBoxRow *r, gpointer d) { (void)l; (void)d; GtkToggleButton *b = g_object_get_data(G_OBJECT(r), "tick"); gtk_toggle_button_set_active(b, !gtk_toggle_button_get_active(b)); }
// One line each: where the whole text won't fit, its first sentence does
static char *brief(const char *s) { int n = 0; for (const char *p = s; *p; p = g_utf8_next_char(p)) n += g_unichar_iswide(g_utf8_get_char(p)) ? 2 : 1; const char *e = strstr(s, ". "), *z = strstr(s, "。"); if (!e || (z && z < e)) e = z; return g_strndup(s, n > 74 && e ? (gsize)(e - s) : strlen(s)); }
static GtkWidget *line(GtkWidget *l, struct want *w, GtkWidget *end) {
    GtkWidget *r = gtk_list_box_row_new(), *h = th_box(0, 14, 0), *v = th_box(1, 1, 0), *t; g_object_set(h, "margin", 8, "margin-start", 12, "margin-end", 14, NULL); th_add(h, th_icon(w->icon, 32), 0); th_add(v, th_label(w->name, NULL), 0); char *y = brief(w->why); t = th_add(v, th_label(y, "dim"), 0); g_free(y); gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END); gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
    th_add(h, v, 1); gtk_widget_set_valign(end, GTK_ALIGN_CENTER); th_end(h, end); gtk_container_add(GTK_CONTAINER(r), h); gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(r), FALSE); gtk_container_add(GTK_CONTAINER(l), r); w->say = t; return r;
}
void m_more(GtkWidget *p) {
    ask(); GtkWidget *l = rows(p, flip, 1);
    for (guint i = 0; i < all->len; i++) { struct want *w = all->pdata[i]; GtkWidget *b = gtk_check_button_new(), *r; gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), w->on); g_signal_connect(b, "toggled", G_CALLBACK(tick), w); r = line(l, w, b); g_object_set_data(G_OBJECT(r), "tick", b); }
}
int l_more(void) { return 1; }

static void turn(void);
static void got(int ok, const char *last, gpointer d) { struct want *w = d; job = NULL; w->state = ok ? 2 : 3; w->bar = NULL; if (w->say) { gtk_label_set_text(GTK_LABEL(w->say), ok ? _("It's here") : last); th_class(w->say, "err", !ok); } cur++; turn(); }
static void turn(void) {
    while (cur < all->len && (!((struct want *)all->pdata[cur])->on || ((struct want *)all->pdata[cur])->state)) cur++;
    if (cur < all->len) { struct want *w = all->pdata[cur]; const char *v[] = { "thunder", "install", "--raw", w->id, NULL }; w->state = 1; job = th_job(v, w->bar, w->say, got, w); if (!job) got(0, _("That didn't work."), w); return; }
    int bad = 0; for (guint i = 0; i < all->len; i++) bad += ((struct want *)all->pdata[i])->state == 3; ready(1);
    if (!gtk_widget_get_visible(win)) { if (!told++) ring(bad ? _("Some programs didn't make it") : _("Your programs are here"), bad ? _("Apps has them all, try again there.") : _("You'll find them in the menu.")); gtk_main_quit(); }
}
static void gone(GtkWidget *l, gpointer w) { (void)l; ((struct want *)w)->say = ((struct want *)w)->bar = NULL; }
void m_get(GtkWidget *p) {
    GtkWidget *l = rows(p, NULL, 1); for (guint i = 0; i < all->len; i++) { struct want *w = all->pdata[i]; if (!w->on) continue; w->bar = gtk_progress_bar_new(); gtk_widget_set_size_request(w->bar, 150, -1); line(l, w, w->bar); gtk_label_set_text(GTK_LABEL(w->say), _("Waiting for its turn")); g_signal_connect(w->say, "destroy", G_CALLBACK(gone), w); }
    if (!job) { cur = 0; turn(); }
}
void m_fin(GtkWidget *p) {
    static const char *const t[][2] = { { "thunder", N_("The bolt in the corner opens the menu. The Windows key does too.") }, { "system-search", N_("Start typing in there and it finds programs, settings and your files.") }, { "preferences-system", N_("Settings has everything else, and a search box of its own.") } };
    GtkWidget *c = th_box(1, 22, 0); th_class(c, "card", 1); th_add(p, c, 0); for (int i = 0; i < 3; i++) { GtkWidget *h = th_box(0, 16, 4); th_add(h, th_icon(t[i][0], 32), 0); th_add(h, th_wrap(_(t[i][1]), NULL, 52), 1); th_add(c, h, 0); }
}
