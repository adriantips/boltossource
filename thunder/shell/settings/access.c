// Accessibility: bigger, clearer, one key at a time.
#include "set.h"

static void set(const char *k, const char *v) { char *c = g_strdup_printf("gsettings set org.gnome.desktop.interface %s %s", k, v); th_run(c); g_free(c); }
static void size(const char *id, gpointer d) { (void)d; th_set("text", id); set("text-scaling-factor", id); th_rc(); }
static void arrow(const char *id, gpointer d) { (void)d; th_set("pointer", id); set("cursor-size", id); th_env(); }
static void sticky(int on, gpointer d) { (void)d; th_set("sticky", on ? "1" : "0"); th_env(); }
static void plain(int on, gpointer d) { (void)d; th_set("contrast", on ? "1" : "0"); refresh(); }
void p_access(GtkWidget *p) {
    static const char *const ts[] = { "1.0", "100%", "1.15", "115%", "1.3", "130%", "1.5", "150%", "1.75", "175%", "2.0", "200%", NULL }, *const ps[] = { "24", N_("Normal"), "36", N_("Big"), "48", N_("Bigger"), "72", N_("Huge"), NULL }; char *t = th_get("text", "1.0"), *a = th_get("pointer", "24");
    GtkWidget *c = th_card(p, _("Seeing")); th_row(c, _("Text size"), _("Just the letters. Display has a size for everything"), th_combo(ts, t, size, NULL)); th_row(c, _("Big pointer"), NULL, th_combo(ps, a, arrow, NULL)); th_row(c, _("High contrast"), _("Black, white, and clear lines around things"), th_switch(th_num("contrast", 0), plain, NULL)); th_row(c, _("Magnifier"), _("Shows what's around the pointer twice as big"), th_label("Win + M", "mono"));
    c = th_card(p, _("Typing")); th_row(c, _("Sticky keys"), _("Shift, Ctrl and Alt wait for the next key, so you never have to hold two. Twice keeps them down"), th_switch(th_num("sticky", 0), sticky, NULL)); g_free(t); g_free(a);
}
