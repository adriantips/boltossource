// Keyboard and mouse
#include "set.h"

static int busy;
static gboolean tune(gpointer d) { (void)d; busy = 0; th_rc(); return FALSE; }
static void soon(void) { if (busy) g_source_remove(busy); busy = g_timeout_add(250, tune, NULL); }
static void slid(GtkRange *r, gpointer k) { char b[16]; g_snprintf(b, 16, "%d", (int)gtk_range_get_value(r)); th_set(k, b); soon(); }
static void flip(int on, gpointer k) { th_set(k, on ? "1" : "0"); soon(); }
static GtkWidget *slide(const char *key, int lo, int hi, int def, int step) { GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, lo, hi, step); gtk_scale_set_draw_value(GTK_SCALE(s), FALSE); gtk_widget_set_size_request(s, 220, -1); gtk_range_set_value(GTK_RANGE(s), th_num(key, def)); g_signal_connect(s, "value-changed", G_CALLBACK(slid), (gpointer)key); return s; }
static GtkWidget *two;
static void keys(const char *id, gpointer d) { (void)d; th_setkeys(id); char *a, *b; th_kbd(&a, &b); th_pick(two, *b ? b : "-"); g_free(a); g_free(b); th_run("thunder-shell reload"); }
static void keys2(const char *id, gpointer d) { (void)d; th_setkeys2(*id == '-' ? "" : id); char *a, *b; th_kbd(&a, &b); if (!*b) th_pick(two, "-"); g_free(a); g_free(b); th_run("thunder-shell reload"); }
// the same list with "None" on top
static const char *const *andnone(void) { const char *const *k = th_abc(th_keys); size_t n = 0; while (k[n]) n++; const char **v = g_new0(const char *, n + 3); v[0] = "-"; v[1] = N_("None"); memcpy(v + 2, k, n * sizeof *v); return v; }
static void typing(GtkWidget *w, gpointer d) { (void)w; (void)d; th_run("thunder-store typing"); }
void p_input(GtkWidget *p) {
    static const char *const cut[][2] = { { N_("Windows key"), N_("The menu. Start typing to search") }, { "Alt + Tab", N_("The next window") }, { N_("Win + arrows"), N_("Half the screen, or all of it") }, { "Win + F", N_("Nothing but this window") }, { "Win + D", N_("Show the desktop") }, { "Win + Q", N_("Close the window") }, { "Win + E", N_("Files") }, { "Win + B", N_("Web browser") }, { "Win + I", N_("Settings") }, { "Win + L", N_("Lock the screen") }, { N_("Ctrl + Alt + T"), N_("Terminal") }, { N_("Ctrl + Shift + Esc"), N_("Monitor") }, { N_("Print Screen"), N_("A picture of the screen") }, { N_("Win + Shift + S"), N_("A picture of a part of it") } };
    GtkWidget *c = th_card(p, _("Keyboard")), *e; char *k, *k2; th_kbd(&k, &k2);
    th_row(c, _("Keyboard layout"), NULL, th_combo(th_abc(th_keys), k, keys, NULL)); two = th_combo(andnone(), *k2 ? k2 : "-", keys2, NULL); th_row(c, _("Second layout"), _("Win + Space switches between them, and so do the letters in the panel"), two); th_row(c, _("Key repeat"), _("How soon a key you hold starts repeating"), slide("keydelay", 1, 9, 5, 1)); th_row(c, _("Repeat speed"), NULL, slide("keyrate", 5, 60, 25, 1)); th_row(c, _("Num Lock on at the start"), NULL, th_switch(th_num("numlock", 1), flip, "numlock"));
    e = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Try it here")); gtk_widget_set_size_request(e, 220, -1); th_row(c, _("Test"), NULL, e); th_row(c, _("Typing Chinese, Japanese or Korean"), _("Comes from Apps, one for each language"), th_button(_("Show"), NULL, typing, NULL)); g_free(k); g_free(k2);
    c = th_card(p, _("Mouse")); th_row(c, _("Pointer speed"), NULL, slide("speed", -100, 100, 0, 5)); th_row(c, _("Faster when you move faster"), _("Off is steadier for games"), th_switch(th_num("accel", 1), flip, "accel")); th_row(c, _("Wheel speed"), NULL, slide("wheel", 25, 400, 100, 25)); th_row(c, _("Natural scrolling"), _("The page follows your finger"), th_switch(th_num("natural", 0), flip, "natural")); th_row(c, _("Left-handed"), _("Swaps the two buttons"), th_switch(th_num("lefty", 0), flip, "lefty"));
    c = th_card(p, _("Shortcuts")); for (unsigned i = 0; i < G_N_ELEMENTS(cut); i++) { GtkWidget *l = th_label(_(cut[i][0]), "mono"); th_row(c, _(cut[i][1]), NULL, l); }
}
