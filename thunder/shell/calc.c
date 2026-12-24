// Calculator: type a sum or press the keys. The second page turns miles into kilometres and so on.
#include "th.h"
#include <math.h>
static GtkWidget *in, *out, *hist, *kind, *from, *to, *amount, *turned; static double ans; static int bad, pct;

// ---- sums
static double sum(const char **s);
static void sp(const char **s) { for (;;) { if (**s == ' ') ++*s; else if (g_str_has_prefix(*s, "\u00a0")) *s += 2; else if (g_str_has_prefix(*s, "\u202f")) *s += 3; else return; } }
static int eat(const char **s, const char *t) { sp(s); size_t n = strlen(t); if (strncmp(*s, t, n)) return 0; *s += n; return 1; }
static double unary(const char **s);
static double atom(const char **s) {
    static const struct { const char *n; double (*f)(double); } fn[] = { { "sqrt", sqrt }, { "√", sqrt }, { "sin", sin }, { "cos", cos }, { "tan", tan }, { "asin", asin }, { "acos", acos }, { "atan", atan }, { "ln", log }, { "log", log10 }, { "abs", fabs }, { "round", round }, { "floor", floor }, { "ceil", ceil }, { "exp", exp } };
    double v; sp(s); if (g_ascii_isdigit(**s) || **s == '.' || **s == ',') { if (!th_digits(s, &v)) bad = 1; return v; }
    if (eat(s, "(")) { v = sum(s); if (!eat(s, ")") && **s) bad = 1; return v; }
    if (eat(s, "π") || eat(s, "pi")) return M_PI;
    if (eat(s, "ans")) return ans;
    for (unsigned i = 0; i < G_N_ELEMENTS(fn); i++) { const char *was = *s; if (eat(s, fn[i].n) && !g_ascii_isalpha(**s)) return fn[i].f(unary(s)); *s = was; }
    if (**s == 'e' && !g_ascii_isalpha((*s)[1])) { ++*s; return M_E; }
    bad = 1; return 0;
}
static double post(const char **s) { double v = atom(s); for (;;) { if (eat(s, "%")) { v /= 100; pct = 1; } else if (eat(s, "!")) { v = v < 0 || v > 170 || v != floor(v) ? NAN : round(tgamma(v + 1)); pct = 0; } else if (eat(s, "²")) { v *= v; pct = 0; } else return v; } }
static double power(const char **s) { double v = post(s); if (eat(s, "^") || eat(s, "**")) { v = pow(v, unary(s)); pct = 0; } return v; }
static double unary(const char **s) { if (eat(s, "-") || eat(s, "−")) return -unary(s); if (eat(s, "+")) return unary(s); return power(s); }
static double prod(const char **s) {
    double v = unary(s);
    for (;;) {
        if (eat(s, "×") || (strncmp(*s, "**", 2) && eat(s, "*"))) { v *= unary(s); pct = 0; } else if (eat(s, "÷") || eat(s, "/")) { double d = unary(s); v = d ? v / d : NAN; pct = 0; } else if (eat(s, "mod")) { v = fmod(v, unary(s)); pct = 0; }
        else { sp(s); if (**s == '(' || g_ascii_isalpha(**s) || g_str_has_prefix(*s, "π") || g_str_has_prefix(*s, "√")) { v *= power(s); pct = 0; } else return v; }       // 2π, 3(4+1)
        if (bad) return 0;
    }
}
static double sum(const char **s) { double v = prod(s); for (;;) { int k = eat(s, "+") ? 1 : eat(s, "-") || eat(s, "−") ? -1 : 0; if (!k || bad) return v; pct = 0; double d = prod(s); v += k * (pct ? v * d : d); pct = 0; } }      // 80 + 10% is 88
static char *number(double v) { if (isnan(v)) return g_strdup(_("can't be done")); if (isinf(v)) return g_strdup(_("too big")); if (fabs(v) < 1e-13) v = 0; return g_strdup_printf(fabs(v) < 1e10 ? "%.12g" : "%.15g", v); }
static int work(const char *t, double *v) { const char *s = t; bad = pct = 0; sp(&s); if (!*s) return 0; *v = sum(&s); sp(&s); return !bad && !*s; }

static void live(void) { double v; const char *t = gtk_entry_get_text(GTK_ENTRY(in)); if (work(t, &v)) { char *n = number(v), *m = g_strdup_printf("= %s", n); gtk_label_set_text(GTK_LABEL(out), m); g_free(n); g_free(m); } else gtk_label_set_text(GTK_LABEL(out), ""); }
static void reuse(GtkWidget *w, gpointer d) { (void)d; int p = -1; gtk_editable_insert_text(GTK_EDITABLE(in), g_object_get_data(G_OBJECT(w), "n"), -1, &p); gtk_widget_grab_focus(in); gtk_editable_set_position(GTK_EDITABLE(in), -1); }
static gboolean bottom(gpointer d) { GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(d); gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a)); return FALSE; }
static void equals(void) {
    double v; const char *t = gtk_entry_get_text(GTK_ENTRY(in)); if (!work(t, &v)) { if (*t) gtk_label_set_text(GTK_LABEL(out), _("That's not a sum I can read")); return; }
    char *n = number(v), *m = g_strdup_printf("%s  =  %s", t, n); GtkWidget *b = th_button(m, "flat", reuse, NULL); g_object_set_data_full(G_OBJECT(b), "n", g_strdup(n), g_free); gtk_label_set_ellipsize(GTK_LABEL(gtk_bin_get_child(GTK_BIN(b))), PANGO_ELLIPSIZE_START); gtk_widget_set_halign(b, GTK_ALIGN_END); gtk_widget_show(b); th_add(hist, b, 0); g_idle_add(bottom, gtk_widget_get_ancestor(hist, GTK_TYPE_SCROLLED_WINDOW));
    if (!isnan(v) && !isinf(v)) ans = v, gtk_entry_set_text(GTK_ENTRY(in), n); gtk_label_set_text(GTK_LABEL(out), isnan(v) || isinf(v) ? n : ""); gtk_editable_set_position(GTK_EDITABLE(in), -1); g_free(n); g_free(m);
}
static void key(GtkWidget *w, gpointer d) {
    (void)w; const char *k = d; int p = gtk_editable_get_position(GTK_EDITABLE(in)), a, z; gtk_widget_grab_focus(in); gtk_editable_select_region(GTK_EDITABLE(in), p, p);
    if (!strcmp(k, "=")) { equals(); return; } if (!strcmp(k, "C")) { gtk_entry_set_text(GTK_ENTRY(in), ""); return; }
    if (!strcmp(k, "⌫")) { if (gtk_editable_get_selection_bounds(GTK_EDITABLE(in), &a, &z)) gtk_editable_delete_selection(GTK_EDITABLE(in)); else if (p) gtk_editable_delete_text(GTK_EDITABLE(in), p - 1, p); return; }
    gtk_editable_insert_text(GTK_EDITABLE(in), !strcmp(k, "xʸ") ? "^" : k, -1, &p); gtk_editable_set_position(GTK_EDITABLE(in), p);
}

// ---- units: how many of the first one each is
static const struct unit { const char *kind, *n; double x; } un[] = {
    { N_("Length"), N_("metres"), 1 }, { "Length", N_("kilometres"), 1000 }, { "Length", N_("centimetres"), .01 }, { "Length", N_("millimetres"), .001 }, { "Length", N_("miles"), 1609.344 }, { "Length", N_("yards"), .9144 }, { "Length", N_("feet"), .3048 }, { "Length", N_("inches"), .0254 },
    { N_("Weight"), N_("kilograms"), 1 }, { "Weight", N_("grams"), .001 }, { "Weight", N_("tonnes"), 1000 }, { "Weight", N_("pounds"), .45359237 }, { "Weight", N_("ounces"), .028349523125 }, { "Weight", N_("stone"), 6.35029318 },
    { N_("Temperature"), "°C", 1 }, { "Temperature", "°F", 2 }, { "Temperature", N_("kelvin"), 3 },
    { N_("space\4Volume"), N_("litres"), 1 }, { "space\4Volume", N_("millilitres"), .001 }, { "space\4Volume", N_("cubic metres"), 1000 }, { "space\4Volume", N_("US gallons"), 3.785411784 }, { "space\4Volume", N_("US cups"), .2365882365 }, { "space\4Volume", N_("US fluid ounces"), .0295735295625 }, { "space\4Volume", N_("UK gallons"), 4.54609 }, { "space\4Volume", N_("UK pints"), .56826125 }, { "space\4Volume", N_("tablespoons"), .0147867648 }, { "space\4Volume", N_("teaspoons"), .0049289216 },
    { N_("Area"), N_("square metres"), 1 }, { "Area", N_("square kilometres"), 1e6 }, { "Area", N_("hectares"), 1e4 }, { "Area", N_("acres"), 4046.8564224 }, { "Area", N_("square feet"), .09290304 }, { "Area", N_("square miles"), 2589988.110336 },
    { N_("Speed"), "km/h", 1 }, { "Speed", "mph", 1.609344 }, { "Speed", "m/s", 3.6 }, { "Speed", N_("knots"), 1.852 },
    { N_("Time"), N_("seconds"), 1 }, { "Time", N_("minutes"), 60 }, { "Time", N_("hours"), 3600 }, { "Time", N_("days"), 86400 }, { "Time", N_("weeks"), 604800 }, { "Time", N_("years"), 31557600 },
    { N_("Data"), "MB", 1 }, { "Data", "kB", .001 }, { "Data", "GB", 1000 }, { "Data", "TB", 1e6 }, { "Data", "MiB", 1.048576 }, { "Data", "GiB", 1073.741824 }, { "Data", N_("megabits"), .125 },
};
static const char *kin(const char *k) { const char *t = _(k), *p = strchr(t, 4); return p ? p + 1 : t; }        // Volume is a size here, and loudness everywhere else
static double factor(GtkWidget *c) { const char *i = gtk_combo_box_get_active_id(GTK_COMBO_BOX(c)); return i ? un[atoi(i)].x : 1; }
static void turn(void) {
    double v, a = factor(from), b = factor(to); if (!work(gtk_entry_get_text(GTK_ENTRY(amount)), &v)) { gtk_label_set_text(GTK_LABEL(turned), ""); return; }
    const char *k = gtk_combo_box_get_active_id(GTK_COMBO_BOX(kind)); if (k && !strcmp(k, "Temperature")) { double c = a == 1 ? v : a == 2 ? (v - 32) / 1.8 : v - 273.15; v = b == 1 ? c : b == 2 ? c * 1.8 + 32 : c + 273.15; } else v = v * a / b;
    char *t = g_strdup_printf(fabs(v) < 1e7 ? "%.8g" : "%.12g", v), *u = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(to)), *m = g_strdup_printf("%s %s", t, u ? u : ""); g_free(t); gtk_label_set_text(GTK_LABEL(turned), m); g_free(u); g_free(m);
}
static void sort_of(void) {
    const char *k = gtk_combo_box_get_active_id(GTK_COMBO_BOX(kind)); gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(from)); gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(to));
    for (unsigned i = 0; i < G_N_ELEMENTS(un); i++) if (k && !strcmp(un[i].kind, k)) { char b[8]; g_snprintf(b, 8, "%u", i); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(from), b, _(un[i].n)); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(to), b, _(un[i].n)); }
    gtk_combo_box_set_active(GTK_COMBO_BOX(from), 0); gtk_combo_box_set_active(GTK_COMBO_BOX(to), 1);
}
static void swap(GtkWidget *w, gpointer d) { (void)w; (void)d; int a = gtk_combo_box_get_active(GTK_COMBO_BOX(from)), b = gtk_combo_box_get_active(GTK_COMBO_BOX(to)); gtk_combo_box_set_active(GTK_COMBO_BOX(from), b); gtk_combo_box_set_active(GTK_COMBO_BOX(to), a); }

int main(int argc, char **argv) {
    if (argc > 1) { for (int i = 1; i < argc; i++) { double v; char *n; if (work(argv[i], &v)) { n = number(v); puts(n); ans = v; } else puts("?"); } return 0; }        // thunder-calc '2+2' in a terminal
    gtk_init(&argc, &argv); GtkWidget *w = th_window("thunder-calc", _("Calculator"), "accessories-calculator", 360, 540), *v = th_box(1, 10, 14), *st = gtk_stack_new(), *sw = gtk_stack_switcher_new(), *a = th_box(1, 6, 0), *b = th_box(1, 12, 0); gtk_container_add(GTK_CONTAINER(w), v);
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(st)); gtk_widget_set_halign(sw, GTK_ALIGN_CENTER); th_add(v, sw, 0); th_add(v, st, 1); gtk_stack_add_titled(GTK_STACK(st), a, "sum", _("Calculator")); gtk_stack_add_titled(GTK_STACK(st), b, "turn", _("Convert"));
    hist = th_box(1, 0, 0); gtk_widget_set_valign(hist, GTK_ALIGN_END); th_add(a, th_scroll(hist), 1); in = th_add(a, gtk_entry_new(), 0); gtk_entry_set_alignment(GTK_ENTRY(in), 1); PangoAttrList *l = pango_attr_list_new(); pango_attr_list_insert(l, pango_attr_scale_new(1.8)); gtk_entry_set_attributes(GTK_ENTRY(in), l); out = th_add(a, th_label("", "dim"), 0); gtk_label_set_xalign(GTK_LABEL(out), 1);
    static const char *ks[][4] = { { "√", "π", "xʸ", "%" }, { "(", ")", "C", "⌫" }, { "7", "8", "9", "÷" }, { "4", "5", "6", "×" }, { "1", "2", "3", "−" }, { "0", ".", "=", "+" } }; ks[5][1] = th_dot(); GtkWidget *g = gtk_grid_new(); gtk_grid_set_row_homogeneous(GTK_GRID(g), TRUE); gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE); gtk_grid_set_row_spacing(GTK_GRID(g), 6); gtk_grid_set_column_spacing(GTK_GRID(g), 6);
    for (int y = 0; y < 6; y++) for (int x = 0; x < 4; x++) { GtkWidget *k = th_button(ks[y][x], "key", key, (gpointer)ks[y][x]); if (*ks[y][x] == '=') th_class(k, "main", 1); gtk_widget_set_can_focus(k, FALSE); gtk_grid_attach(GTK_GRID(g), k, x, y, 1, 1); } th_add(a, g, 0);
    kind = th_drop(); from = th_drop(); to = th_drop(); amount = gtk_entry_new(); gtk_entry_set_text(GTK_ENTRY(amount), "1"); turned = th_label("", "h1"); gtk_label_set_line_wrap(GTK_LABEL(turned), TRUE); gtk_label_set_selectable(GTK_LABEL(turned), TRUE); for (unsigned i = 0; i < G_N_ELEMENTS(un); i++) if (!i || strcmp(un[i].kind, un[i - 1].kind)) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(kind), un[i].kind, kin(un[i].kind));
    g_object_set(b, "margin-top", 10, NULL); th_add(b, kind, 0); th_add(b, amount, 0); GtkWidget *r = th_add(b, th_box(0, 8, 0), 0); th_add(r, from, 1); th_add(r, th_tool("object-flip-horizontal-symbolic", _("Swap them"), swap, NULL), 0); th_add(r, to, 1); th_add(b, turned, 0);
    g_signal_connect(in, "changed", G_CALLBACK(live), NULL); g_signal_connect(in, "activate", G_CALLBACK(equals), NULL); g_signal_connect(kind, "changed", G_CALLBACK(sort_of), NULL); g_signal_connect(from, "changed", G_CALLBACK(turn), NULL); g_signal_connect(to, "changed", G_CALLBACK(turn), NULL); g_signal_connect(amount, "changed", G_CALLBACK(turn), NULL);
    gtk_combo_box_set_active(GTK_COMBO_BOX(kind), 0); gtk_widget_show_all(w); gtk_widget_grab_focus(in); gtk_main(); return 0;
}
