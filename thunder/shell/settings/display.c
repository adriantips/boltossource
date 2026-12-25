// Display. wlr-randr does the work, this keeps you from losing the picture.
#include "set.h"

static GtkWidget *res, *hz, *size, *turned, *why; static char *out, *was;       // was: the arguments that bring back what worked
struct mode { int w, h, now; double hz; }; static struct mode md[96]; static int nm; static double scale = 1; static char dir[16] = "normal";
// Several screens, from left to right. The rows below are about pick, or whichever one this window is on
static struct scr { char name[64]; int x; } sc[8]; static int ns; static char *pick; static GtkWidget *many, *which, *mainone, *swap;
static const char *place(int i) { static char s[8]; if (ns == 2 || ns == 3) return !i ? _("Left") : i == ns - 1 ? _("Right") : _("Middle"); g_snprintf(s, sizeof s, "%d", i + 1); return s; }
static int bypos(const void *a, const void *b) { return ((const struct scr *)a)->x - ((const struct scr *)b)->x; }
static void keep(const char *key, const char *v, int first) { char *k = g_strdup_printf("%s-%s", key, out); if (ns > 1) th_set(k, v); if (first) th_set(key, v); g_free(k); }
static GtkWidget *more, *nvidia; static void sharper(void), green(void);
static char lead[64];                           // plug number one. The sign-in screen looks like that one
static void see(void); static char *later;      // what the kernel says when only the loader can change the size
static gboolean tock(gpointer d) { int *n = g_object_get_data(d, "n"); GtkWidget *l = g_object_get_data(d, "l"); if (--*n <= 0) { gtk_dialog_response(d, GTK_RESPONSE_CANCEL); return FALSE; } char *s = g_strdup_printf(ngettext("It goes back to how it was in %d second.", "It goes back to how it was in %d seconds.", *n), *n); gtk_label_set_text(GTK_LABEL(l), s); g_free(s); return TRUE; }
static void put(const char *args) { char *q = g_shell_quote(out), *c = g_strdup_printf("wlr-randr --output %s %s", q, args); g_free(th_out(c)); g_free(c); g_free(q); }
// Try it. Whoever can read the question and says so keeps it
static void apply(int w, int h, double r, double s, const char *t) {
    char sb[G_ASCII_DTOSTR_BUF_SIZE], rb[G_ASCII_DTOSTR_BUF_SIZE]; g_ascii_formatd(sb, sizeof sb, "%.2f", s); g_ascii_formatd(rb, sizeof rb, "%.6f", r);
    char *a = g_strdup_printf("--mode %dx%d@%s --scale %s --transform %s", w, h, rb, sb, t), *before = g_strdup(was); int bad = 0; put(a);
    GtkWidget *v, *d = th_dialog(win, _("Does this look right?"), NULL, NULL, _("Go back"), _("Keep it"), &v), *l = th_add(v, th_label("", "dim"), 0); int n = 16; gtk_widget_show(l);
    g_object_set_data(G_OBJECT(d), "n", &n); g_object_set_data(G_OBJECT(d), "l", l); tock(d); guint k = g_timeout_add_seconds(1, tock, d); bad = !th_wait(d); if (n > 0) g_source_remove(k);
    if (bad) put(before); else { char *m = g_strdup_printf("%dx%d@%s", w, h, rb); int first = !strcmp(out, lead); keep("display", m, first); keep("scale", sb, first); keep("turn", t, first); if (first) th_admin(NULL, NULL, NULL, "screen", m, sb, t, NULL); if (ns > 1) g_free(th_out("/usr/lib/thunder/screen")); g_free(m); } g_free(a); g_free(before); see();
}
static struct mode *now(void) { for (int i = 0; i < nm; i++) if (md[i].now) return &md[i]; return nm ? &md[0] : NULL; }
static void now_(int ok, char *o, gpointer d) { (void)o; if (!ok) th_say(win, _("That didn't work.")); else if (d) th_run("thunder-shell restart"); see(); }
static void next(const char *id) {
    char *best = th_val(later, "best"), *is = th_val(later, "now"), *t = th_file("/etc/thunder/display"); g_strstrip(t); if (!strcmp(id, *t ? t : is ? is : "")) { g_free(best); g_free(is); g_free(t); return; } g_free(is); g_free(t);
    int go = th_wait(th_dialog(win, _("Restart now?"), _("This graphics card can only change its resolution while the computer starts."), NULL, _("Later"), _("Restart"), NULL)); th_admin(NULL, now_, GINT_TO_POINTER(go), "display", best && !strcmp(best, id) ? "auto" : id, "later", NULL); g_free(best);
}
static void setres(const char *id, gpointer d) { (void)d; if (later) { next(id); return; } int w, h; struct mode *b = NULL; if (sscanf(id, "%dx%d", &w, &h) != 2) return; for (int i = 0; i < nm; i++) if (md[i].w == w && md[i].h == h && (!b || md[i].hz > b->hz)) b = &md[i]; if (b && b != now()) apply(w, h, b->hz, scale, dir); }
static void sethz(const char *id, gpointer d) { (void)d; struct mode *m = &md[atoi(id)]; if (m != now()) apply(m->w, m->h, m->hz, scale, dir); }
static void setsize(const char *id, gpointer d) { (void)d; struct mode *m = now(); double s = atoi(id) / 100.; if (m && ABS(s - scale) > .01) apply(m->w, m->h, m->hz, s, dir); }
static void setturn(const char *id, gpointer d) { (void)d; struct mode *m = now(); if (m && strcmp(id, dir)) apply(m->w, m->h, m->hz, scale, id); }
static void setwhich(const char *id, gpointer d) { (void)d; int i = atoi(id); if (i < ns && g_strcmp0(pick, sc[i].name)) { g_free(pick); pick = g_strdup(sc[i].name); see(); } }
static void setmain(const char *id, gpointer d) { (void)d; if (atoi(id) == th_num("main", 0)) return; th_set("main", id); th_run("thunder-shell reload"); }
static void swapped(int ok, char *o, gpointer d) { (void)ok; (void)o; (void)d; see(); }
static void swapthem(GtkWidget *w, gpointer d) {    // the left one goes to the right end. The panel stays on the screen it's on
    (void)w; (void)d; if (ns < 2) return; GString *s = g_string_new(NULL); for (int i = 1; i <= ns; i++) g_string_append_printf(s, "%s%s", i > 1 ? " " : "", sc[i % ns].name); char *m = g_strdup_printf("%d", (CLAMP(th_num("main", 0), 0, ns - 1) + ns - 1) % ns);
    th_set("order", s->str); th_set("main", m); g_free(m); g_string_free(s, TRUE); th_do(NULL, swapped, NULL, "sh", "-c", "/usr/lib/thunder/screen; thunder-shell reload", NULL);
}
static void empty(GtkWidget *b) { g_object_set_data(G_OBJECT(b), "hush", b); gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(b)); }
static void heard(int ok, char *t, gpointer d) {
    (void)d; if (!ok) { gtk_label_set_text(GTK_LABEL(why), _("The screen didn't answer.")); return; } char **l = g_strsplit(t, "\n", 0); nm = ns = 0; g_clear_pointer(&out, g_free);
    for (int i = 0; l[i]; i++) if (*l[i] && *l[i] != ' ' && ns < 8) { g_strlcpy(sc[ns].name, l[i], MIN(strcspn(l[i], " ") + 1, sizeof sc[0].name)); sc[ns++].x = 0; } else if (ns) sscanf(l[i], " Position: %d", &sc[ns - 1].x);
    *lead = 0; for (int i = 0; i < ns; i++) if (!*lead || strcmp(sc[i].name, lead) < 0) g_strlcpy(lead, sc[i].name, sizeof lead); qsort(sc, (size_t)ns, sizeof *sc, bypos); int here = 0, mn = CLAMP(th_num("main", 0), 0, MAX(ns - 1, 0)), mine = 0;
    for (int i = 0; i < ns; i++) if (!g_strcmp0(pick, sc[i].name)) here = i + 1; if (!here) here = mn + 1; gtk_widget_set_visible(many, ns > 1);
    if (ns > 1) { empty(which); empty(mainone); for (int i = 0; i < ns; i++) { char n[8]; g_snprintf(n, 8, "%d", i); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(which), n, place(i)); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(mainone), n, place(i)); } char n[8]; g_snprintf(n, 8, "%d", here - 1); th_pick(which, n); g_snprintf(n, 8, "%d", mn); th_pick(mainone, n); }
    for (int i = 0; l[i]; i++) {
        double r; int w, h; char *x = l[i]; if (*x && *x != ' ') { char *n = g_strndup(x, strcspn(x, " ")); if ((mine = ns && !strcmp(n, sc[here - 1].name))) { g_free(out); out = n; } else g_free(n); continue; } if (!mine) continue; g_strchug(x);
        if (nm < 96 && sscanf(x, "%dx%d px", &w, &h) == 2 && strstr(x, "px, ")) { r = g_ascii_strtod(strstr(x, "px, ") + 4, NULL); md[nm++] = (struct mode){ w, h, strstr(x, "current") != NULL, r }; }
        else if (g_str_has_prefix(x, "Scale: ")) scale = g_ascii_strtod(x + 7, NULL); else if (g_str_has_prefix(x, "Transform: ")) g_strlcpy(dir, x + 11, sizeof dir);
    }
    g_strfreev(l); struct mode *m = now(); if (!out || !m) return; char sb[G_ASCII_DTOSTR_BUF_SIZE], rb[G_ASCII_DTOSTR_BUF_SIZE], id[32], s[64]; g_ascii_formatd(sb, sizeof sb, "%.2f", scale); g_ascii_formatd(rb, sizeof rb, "%.6f", m->hz); g_free(was); was = g_strdup_printf("--mode %dx%d@%s --scale %s --transform %s", m->w, m->h, rb, sb, dir);
    // Biggest first, every size once
    empty(res); empty(hz); int done[96] = { 0 }, sizes = 0, rates = 0;
    for (;;) { int b = -1; for (int i = 0; i < nm; i++) if (!done[i] && (b < 0 || (gint64)md[i].w * md[i].h > (gint64)md[b].w * md[b].h)) b = i; if (b < 0) break; for (int i = 0; i < nm; i++) if (md[i].w == md[b].w && md[i].h == md[b].h) done[i] = 1; g_snprintf(id, 32, "%dx%d", md[b].w, md[b].h); g_snprintf(s, 64, "%d × %d", md[b].w, md[b].h); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(res), id, s); sizes++; }
    for (int i = 0; i < nm; i++) if (md[i].w == m->w && md[i].h == m->h) { g_snprintf(id, 32, "%d", i); g_snprintf(s, 64, "%.0f Hz", md[i].hz); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(hz), id, s); rates++; }
    g_snprintf(id, 32, "%dx%d", m->w, m->h); th_pick(res, id); g_snprintf(id, 32, "%d", (int)(m - md)); th_pick(hz, id); g_snprintf(id, 32, "%d", (int)(scale * 100 + .5)); th_pick(size, id); th_pick(turned, dir);
    g_clear_pointer(&later, g_free); char *k = sizes < 2 && !th_live() ? th_kern("display") : NULL, *is = k ? th_val(k, "now") : NULL, *to; if (k && is && strstr(k, "later=1") && strstr(k, "mode=")) {
        later = g_strdup(k); empty(res); sizes = 0; char **v = g_strsplit(k, "\n", 0); int a, b; long last = LONG_MAX;
        for (;;) { long most = 0; for (int i = 0; v[i]; i++) if (sscanf(v[i], "mode=%dx%d", &a, &b) == 2 && a * 10000L * b + a < last) most = MAX(most, a * 10000L * b + a); if (!most) break; last = most; a = (int)(most % 10000); b = (int)(most / 10000 / a); g_snprintf(id, 32, "%dx%d", a, b); g_snprintf(s, 64, "%d × %d", a, b); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(res), id, s); sizes++; }
        g_strfreev(v);
        to = th_file("/etc/thunder/display"); g_strstrip(to); th_pick(res, *to ? to : is); g_object_set_data(G_OBJECT(res), "to", GINT_TO_POINTER(*to && strcmp(to, is))); g_free(to);
    }
    int wait = later && g_object_get_data(G_OBJECT(res), "to"); g_free(k); g_free(is); int no = later && !th_boss(); gtk_widget_set_sensitive(res, sizes > 1 && !no); gtk_widget_set_visible(gtk_widget_get_parent(hz), rates > 1); gtk_label_set_text(GTK_LABEL(why), wait ? _("It changes at the next start.") : no ? _("Only somebody who may change the system can do that.") : _("This graphics card keeps the resolution the computer started with.")); gtk_widget_set_visible(why, sizes < 2 || wait || no);
}
static void see(void) { th_do(NULL, heard, NULL, "wlr-randr", NULL); }
// A PC that only offers small pictures while it starts. The way out is in its own settings, or on the graphics card
static void noted(int ok, char *o, gpointer d) { (void)o; if (!ok) th_say(win, _("That didn't work.")); else if (d) th_run(d); sharper(); }
static void card(GtkWidget *w, gpointer to) {
    (void)w; if (!strcmp(to, "try") && !th_ask(win, _("Restart and try it?"), _("If the screen stays dark, hold the power button for five seconds. The start after that is like before."), _("Restart"))) return;
    int go = strcmp(to, "off") || th_wait(th_dialog(win, _("Restart now?"), _("It changes at the next start."), NULL, _("Later"), _("Restart"), NULL)); th_admin(NULL, noted, go ? "thunder-shell restart" : NULL, "cardrom", to, NULL);
}
// NVIDIA's own driver. Its files come from Debian the first time, thunder-offer knows how
static void stopped(int ok, char *o, gpointer d) { (void)o; if (!ok) th_say(win, _("That didn't work.")); else if (d) th_run("thunder-shell restart"); green(); }
static void nv(GtkWidget *w, gpointer to) {
    (void)w; if (!strcmp(to, "try")) { th_run(access("/usr/lib/firmware/nvidia/550.163.01/gsp_tu10x.bin", R_OK) ? "thunder-offer nvidia thunder-offer trynvidia" : "thunder-offer trynvidia"); return; }
    int go = th_wait(th_dialog(win, _("Restart now?"), _("It changes at the next start."), NULL, _("Later"), _("Restart"), NULL)); th_admin(NULL, stopped, GINT_TO_POINTER(go), "nvidia", "off", NULL);
}
static void green(void) {
    char *k = th_kern("display"), *s = k ? th_val(k, "nvidia") : NULL; th_empty(nvidia); int fit = s && !th_live() && th_boss(); gtk_widget_set_visible(nvidia, fit); if (fit) {
        int on = !strcmp(s, "ok") || !strcmp(s, "kept"), bad = !strcmp(s, "failed") || !strcmp(s, "none"); GtkWidget *q = th_card(nvidia, NULL);
        th_row(q, _("NVIDIA's driver"), on ? _("The card draws the picture, and games get its 3D") : bad ? _("It was tried, and it didn't work here") : _("Every size your screens can do, more than one screen, and 3D in games. It's new here, so it may not work yet"), on ? th_button(_("Stop using it"), NULL, nv, "off") : th_button(_("Try it"), NULL, nv, "try"));
        gtk_widget_set_no_show_all(nvidia, FALSE); gtk_widget_show_all(nvidia); gtk_widget_set_no_show_all(nvidia, TRUE);
    }
    g_free(k); g_free(s);
}
static void setup(GtkWidget *w, gpointer d) { (void)w; (void)d; if (th_ask(win, _("Restart into the PC's own settings?"), _("On ASUS boards press F7, then Boot, CSM, and turn off Launch CSM. F10 saves it."), _("Restart"))) th_admin(NULL, noted, "thunder-shell restart", "next", "setup", NULL); }
static void sharper(void) {
    char *k = th_kern("display"), *c = k ? th_val(k, "cardrom") : NULL, **v = g_strsplit(k ? k : "", "\n", 0); int w = 0, h = 0, a, b, on = c && (!strcmp(c, "ok") || !strcmp(c, "kept")); th_empty(more);
    for (int i = 0; v[i]; i++) if (sscanf(v[i], "mode=%dx%d", &a, &b) == 2 && a > w) { w = a; h = b; }
    int fit = k && strstr(k, "later=1") && strstr(k, "uefi=1") && !th_live() && th_boss() && (on || (w && w < 1600)); gtk_widget_set_visible(more, fit); if (fit) {
        GtkWidget *q = th_card(more, _("A sharper picture")); char *s = g_strdup_printf(_("While it starts, this PC only offers pictures up to %d × %d."), w, h); if (!on) th_add(q, th_wrap(s, "dim", 60), 0); g_free(s);
        if (!on && strstr(k, "csm=1")) th_row(q, _("Turn off CSM"), _("That's the mode for old systems, in the PC's own settings. It's what keeps the picture small"), th_button(_("Restart"), NULL, setup, NULL));
        th_row(q, _("The driver on the graphics card"), on ? _("This picture comes from it") : c ? _("It was tried, and it didn't help") : _("It may know bigger pictures"), on ? th_button(_("Stop using it"), NULL, card, "off") : th_button(_("Try it"), NULL, card, "try")); gtk_widget_set_no_show_all(more, FALSE); gtk_widget_show_all(more); gtk_widget_set_no_show_all(more, TRUE);
    }
    g_strfreev(v); g_free(k); g_free(c);
}
void p_display(GtkWidget *p) {
    static const char *const sz[] = { "100", "100%", "125", "125%", "150", "150%", "175", "175%", "200", "200%", "250", "250%", "300", "300%", NULL }, *const tn[] = { "normal", N_("Upright"), "90", N_("Turned left"), "270", N_("Turned right"), "180", N_("Upside down"), NULL };
    many = th_card(p, NULL); th_row(many, _("Main screen"), _("The one with the panel"), mainone = th_combo(NULL, NULL, setmain, NULL)); th_row(many, _("Order"), _("If the pointer leaves on the wrong side"), swap = th_button(_("Swap left and right"), NULL, swapthem, NULL));
    th_row(many, _("Screen"), _("What's below is only about this one"), which = th_combo(NULL, NULL, setwhich, NULL)); gtk_widget_show_all(many); gtk_widget_hide(many); gtk_widget_set_no_show_all(many, TRUE);
    GtkWidget *c = th_card(p, NULL); th_row(c, _("Resolution"), NULL, res = th_combo(NULL, NULL, setres, NULL)); why = th_add(c, th_wrap("", "dim", 60), 0); gtk_widget_set_no_show_all(why, TRUE);
    gtk_widget_set_no_show_all(th_row(c, _("Refresh rate"), NULL, hz = th_combo(NULL, NULL, sethz, NULL)), TRUE); gtk_widget_show_all(gtk_widget_get_parent(hz)); gtk_widget_hide(gtk_widget_get_parent(hz));
    th_row(c, _("Size of everything"), _("Bigger is easier to read on a sharp screen"), size = th_combo(sz, NULL, setsize, NULL)); th_row(c, _("Picture"), NULL, turned = th_combo(tn, NULL, setturn, NULL));
    nvidia = th_add(p, th_box(1, 0, 0), 0); gtk_widget_set_no_show_all(nvidia, TRUE); green();
    more = th_add(p, th_box(1, 0, 0), 0); gtk_widget_set_no_show_all(more, TRUE); sharper(); see();
}
