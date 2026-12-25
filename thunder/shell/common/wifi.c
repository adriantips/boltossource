// Wi-Fi, as far as people see it. The kernel keeps one text file, this shows it and asks root to change it.
#include "../th.h"
#include <math.h>

static char *plain(const char *s) {      // \xNN back to what it was
    GString *o = g_string_new(NULL); for (; *s; s++) if (s[0] == '\\' && s[1] == 'x' && g_ascii_isxdigit(s[2]) && g_ascii_isxdigit(s[3])) { g_string_append_c(o, (char)(g_ascii_xdigit_value(s[2]) << 4 | g_ascii_xdigit_value(s[3]))); s += 3; } else g_string_append_c(o, *s);
    char *r = g_utf8_make_valid(o->str, o->len); g_string_free(o, TRUE); return r;
}
static int level(int dbm) { return dbm >= -58 ? 3 : dbm >= -70 ? 2 : dbm >= -80 ? 1 : 0; }
static int is(const char *t, const char *k, const char *v) { char *x = th_val(t, k); int r = x && !strcmp(x, v); g_free(x); return r; }
int th_wifi_there(void) { char *t = th_kern("wifi"), *c = t ? th_val(t, "card") : NULL; int r = c && !is(t, "driver", "0"); g_free(t); g_free(c); return r; }
// The name of a card we can't use yet, if there is one. It gets looked up in the list of hardware, and that takes a moment
struct cq { void (*f)(const char *, gpointer); gpointer d; };
static void carded(int ok, char *t, gpointer d) { (void)ok; struct cq *q = d; t[strcspn(t, "\n")] = 0; if (*t) q->f(t, q->d); g_free(q); }
void th_wifi_card(void (*f)(const char *, gpointer), gpointer d) {
    char *t = th_kern("wifi"), *c = t ? th_val(t, "card") : NULL; struct cq *q = g_new(struct cq, 1); *q = (struct cq){ f, d }; if (!t || (c && is(t, "driver", "0"))) th_do(NULL, carded, q, "/bin/sh", "-c", "thunder hardware --raw 2>/dev/null | awk -F'\\t' '$1==\"Wi-Fi\"{print $2; exit}'", NULL); else g_free(q);
    g_free(t); g_free(c);
}
// The same for the kind with a cable. Only worth looking up if the kernel says nobody drives it
void th_cable_card(void (*f)(const char *, gpointer), gpointer d) {
    struct cq *q = g_new(struct cq, 1); *q = (struct cq){ f, d }; th_do(NULL, carded, q, "/bin/sh", "-c", "grep -q '^pci .* 020000 .* -$' /sys/kernel/thunder/hardware && thunder hardware --raw 2>/dev/null | awk -F'\\t' '$1==\"Network\" && $4{print $2; exit}'", NULL);
}
int th_wifi_now(char **name) {
    char *t = th_kern("wifi"), *s = t ? th_val(t, "state") : NULL, *g = t ? th_val(t, "signal") : NULL, *n = t ? th_val(t, "ssid") : NULL; int r = !s || !strcmp(s, "off") ? 0 : !strcmp(s, "on") ? 3 + (g ? level(atoi(g)) : 3) : !strcmp(s, "joining") ? 2 : 1;
    if (name) *name = n ? plain(n) : NULL; g_free(t); g_free(s); g_free(g); g_free(n); return r;
}

static gboolean bars(GtkWidget *w, cairo_t *c, gpointer d) {
    (void)d; int n = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "n")); GdkRGBA k; gtk_style_context_get_color(gtk_widget_get_style_context(w), gtk_widget_get_state_flags(w), &k); double a = k.alpha;
    cairo_translate(c, gtk_widget_get_allocated_width(w) / 2., gtk_widget_get_allocated_height(w) / 2. + 5.5); cairo_set_line_width(c, 1.8);
    for (int i = 3; i >= 1; i--) { k.alpha = a * (n >= i ? 1 : .28); gdk_cairo_set_source_rgba(c, &k); cairo_arc(c, 0, 0, 1.2 + 3.4 * i, -M_PI * .75, -M_PI * .25); cairo_stroke(c); }
    k.alpha = a * (n < 0 ? .28 : 1); gdk_cairo_set_source_rgba(c, &k); cairo_arc(c, 0, -.6, 1.7, 0, 2 * M_PI); cairo_fill(c);
    if (n < 0) { k.alpha = a; gdk_cairo_set_source_rgba(c, &k); cairo_move_to(c, -6, -12); cairo_line_to(c, 6, 1); cairo_stroke(c); }
    return FALSE;
}
GtkWidget *th_bars(void) { GtkWidget *w = gtk_drawing_area_new(); gtk_widget_set_size_request(w, 20, 18); gtk_widget_set_valign(w, GTK_ALIGN_CENTER); g_signal_connect(w, "draw", G_CALLBACK(bars), NULL); return w; }
void th_bars_set(GtkWidget *w, int n) { if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "n")) == n) return; g_object_set_data(G_OBJECT(w), "n", GINT_TO_POINTER(n)); gtk_widget_queue_draw(w); }

// One of these per place it's shown in. open is the network whose drawer is out
struct wf { GtkWidget *box, *sw, *say, *list, *scr, *pw; char *open, *last, *err, *busy, *known; int ticks; guint t; };
static void fill(struct wf *w);
static void joined(int ok, char *out, gpointer d) {
    struct wf *w = d; if (!w->box) { g_free(w); return; }
    g_free(w->err); w->err = ok ? NULL : g_strdup(!strcmp(out, "password") ? _("That password isn't right.") : !strcmp(out, "gone") ? _("That network is out of reach.") : !strcmp(out, "refused") ? _("The network turned the connection down.") : _("The network didn't answer. Try again.")); if (ok) g_clear_pointer(&w->open, g_free);
    g_clear_pointer(&w->busy, g_free); g_clear_pointer(&w->last, g_free); g_clear_pointer(&w->known, g_free); fill(w);
}
static void join(struct wf *w, const char *raw, const char *key) {
    if (w->busy) return; char *in = key && *key ? g_strdup_printf("ssid=%s\nkey=%s\n", raw, key) : g_strdup_printf("ssid=%s\n", raw); w->busy = g_strdup(raw); g_clear_pointer(&w->err, g_free);
    th_admin(in, joined, w, "wifi", "join", NULL); memset(in, 0, strlen(in)); g_free(in); g_clear_pointer(&w->last, g_free); fill(w);
}
static void again(int ok, char *out, gpointer d) { (void)ok; (void)out; struct wf *w = d; if (!w->box) return; g_clear_pointer(&w->last, g_free); g_clear_pointer(&w->known, g_free); fill(w); }
static void flip(int on, gpointer d) { struct wf *w = d; g_clear_pointer(&w->err, g_free); th_admin(NULL, again, w, "wifi", on ? "on" : "off", NULL); }
static int knows(struct wf *w, const char *raw) { char *k = g_strdup_printf("\n%s\n", raw); int r = w->known && strstr(w->known, k); g_free(k); return r; }
static void row(GtkWidget *b, gpointer d) {
    struct wf *w = d; const char *raw = g_object_get_data(G_OBJECT(b), "raw"); int sec = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sec")), on = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "on"));
    g_clear_pointer(&w->err, g_free); if (w->open && !strcmp(w->open, raw)) { g_clear_pointer(&w->open, g_free); g_clear_pointer(&w->last, g_free); fill(w); return; }
    if (!on && (!sec || knows(w, raw))) { g_free(w->open); w->open = g_strdup(raw); join(w, raw, NULL); return; }
    g_free(w->open); w->open = g_strdup(raw); g_clear_pointer(&w->last, g_free); fill(w); if (w->pw) gtk_widget_grab_focus(w->pw);
}
static void enter(GtkWidget *b, gpointer d) { (void)b; struct wf *w = d; const char *k = gtk_entry_get_text(GTK_ENTRY(w->pw)); if (strlen(k) < 8) { g_free(w->err); w->err = g_strdup(_("Wi-Fi passwords have at least 8 characters.")); gtk_label_set_text(GTK_LABEL(w->say), w->err); th_class(w->say, "err", 1); gtk_widget_show(w->say); return; } join(w, w->open, k); }
static void peek(GtkEntry *e, GtkEntryIconPosition p, GdkEvent *v, gpointer d) { (void)p; (void)v; (void)d; int on = !gtk_entry_get_visibility(e); gtk_entry_set_visibility(e, on); gtk_entry_set_icon_from_icon_name(e, GTK_ENTRY_ICON_SECONDARY, on ? "view-conceal-symbolic" : "view-reveal-symbolic"); }
static void part(GtkWidget *b, gpointer d) { (void)b; struct wf *w = d; g_clear_pointer(&w->open, g_free); th_admin(NULL, again, w, "wifi", "leave", NULL); }
static void forget(GtkWidget *b, gpointer d) { (void)b; struct wf *w = d; char *o = w->open; w->open = NULL; if (o) th_admin(NULL, again, w, "wifi", "forget", o, NULL); g_free(o); }
static void knew(int ok, char *out, gpointer d) { struct wf *w = d; if (!w->box) return; g_free(w->known); w->known = g_strdup_printf("\n%s\n", ok ? out : ""); }
static void fill(struct wf *w) {
    char *t = th_kern("wifi"); if (!t) return; if (!w->known) th_admin(NULL, knew, w, "wifi", "known", NULL);
    char *k = g_strconcat(t, "|", w->open ? w->open : "", "|", w->busy ? w->busy : "", "|", w->err ? w->err : "", NULL); if (w->last && !strcmp(w->last, k)) { g_free(k); g_free(t); return; }
    // somebody's typing a password. The list can wait
    if (w->pw && w->last && !w->busy && gtk_widget_has_focus(w->pw) && *gtk_entry_get_text(GTK_ENTRY(w->pw))) { g_free(k); g_free(t); return; }
    g_free(w->last); w->last = k; char *s = th_val(t, "state"), *me = th_val(t, "ssid"), *kind = th_val(t, "kind"); int off = !s || !strcmp(s, "off"), on = s && !strcmp(s, "on"), n = 0; if (!w->busy) th_flip(w->sw, !off);
    w->pw = NULL; th_empty(w->list); char **l = g_strsplit(t, "\n", -1);
    for (int i = 0; l[i] && !off; i++) {
        char sec[8]; int db, at = 0; if (sscanf(l[i], "net=%d %7s %n", &db, sec, &at) < 2 || !at || !l[i][at]) continue;
        const char *raw = l[i] + at; int mine = on && me && !strcmp(me, raw) && (!kind || !strcmp(kind, sec)), busy = w->busy && !strcmp(w->busy, raw), locked = strcmp(sec, "open") != 0; char *nm = plain(raw);
        GtkWidget *b = gtk_button_new(), *h = th_box(0, 12, 0), *f = th_bars(), *x = th_label(nm, NULL); th_class(b, "flat", 1); th_class(b, "line", 1); gtk_label_set_ellipsize(GTK_LABEL(x), PANGO_ELLIPSIZE_END); th_bars_set(f, level(db)); th_add(h, f, 0); th_add(h, x, 1);
        // these three have to wait until the kernel learns them
        const char *cant = !strcmp(sec, "wpa3") ? _("WPA3 doesn't work yet") : !strcmp(sec, "old") ? _("Its security is too old") : !strcmp(sec, "work") ? _("Needs a company sign-in") : NULL; if (cant) { th_end(h, th_label(cant, "tiny")); gtk_widget_set_sensitive(b, FALSE); }
        if (locked) th_end(h, th_icon("changes-prevent-symbolic", 14)); if (mine || busy) th_end(h, th_label(busy ? _("Connecting") : _("Connected"), "dim"));
        gtk_container_add(GTK_CONTAINER(b), h); g_object_set_data_full(G_OBJECT(b), "raw", g_strdup(raw), g_free); g_object_set_data(G_OBJECT(b), "sec", GINT_TO_POINTER(locked)); g_object_set_data(G_OBJECT(b), "on", GINT_TO_POINTER(mine)); g_signal_connect(b, "clicked", G_CALLBACK(row), w); th_add(w->list, b, 0); n++; g_free(nm);
        if (!w->open || strcmp(w->open, raw) || busy) continue;
        GtkWidget *o = th_add(w->list, th_box(0, 8, 0), 0); g_object_set(o, "margin-start", 42, "margin-end", 10, "margin-top", 2, "margin-bottom", 8, NULL); th_class(b, "on", 1);
        if (mine) { th_add(o, th_button(_("Disconnect"), NULL, part, w), 0); th_add(o, th_button(_("Forget"), NULL, forget, w), 0); continue; }
        w->pw = th_add(o, gtk_entry_new(), 1); gtk_entry_set_visibility(GTK_ENTRY(w->pw), FALSE); gtk_entry_set_placeholder_text(GTK_ENTRY(w->pw), _("Password")); gtk_entry_set_icon_from_icon_name(GTK_ENTRY(w->pw), GTK_ENTRY_ICON_SECONDARY, "view-reveal-symbolic"); g_signal_connect(w->pw, "icon-press", G_CALLBACK(peek), NULL); g_signal_connect(w->pw, "activate", G_CALLBACK(enter), w); th_add(o, th_button(_("Connect"), "main", enter, w), 0);
    }
    g_strfreev(l); const char *m = w->err ? w->err : is(t, "why", "stuck") ? _("The Wi-Fi card stopped answering. Switch Wi-Fi off and on again.") : off ? NULL : !n ? _("Looking for networks") : NULL; gtk_label_set_text(GTK_LABEL(w->say), m ? m : ""); th_class(w->say, "err", w->err != NULL); gtk_widget_set_visible(w->say, m != NULL);
    gtk_widget_show_all(w->list); gtk_widget_set_visible(w->scr, n > 0); if (w->pw && w->open) gtk_widget_grab_focus(w->pw); g_free(s); g_free(me); g_free(kind); g_free(t);
}
static gboolean tick(gpointer d) { struct wf *w = d; if (!gtk_widget_get_mapped(w->box)) return TRUE; if (w->ticks++ % 12 == 0 && !w->busy && gtk_switch_get_active(GTK_SWITCH(w->sw))) th_admin(NULL, NULL, NULL, "wifi", "scan", NULL); fill(w); return TRUE; }
static void gone(GtkWidget *b, gpointer d) { (void)b; struct wf *w = d; g_source_remove(w->t); w->box = NULL; if (w->busy) return; g_free(w->open); g_free(w->last); g_free(w->err); g_free(w->known); }
GtkWidget *th_wifi(int rows) {
    struct wf *w = g_new0(struct wf, 1); w->box = th_box(1, 6, 0); char *t = th_kern("wifi"); w->sw = th_switch(t && !is(t, "state", "off"), flip, w); g_free(t); th_row(w->box, _("Wi-Fi"), NULL, w->sw);
    w->say = th_add(w->box, th_wrap("", "dim", 44), 0); gtk_widget_set_no_show_all(w->say, TRUE); w->list = th_box(1, 1, 0); w->scr = th_add(w->box, th_scroll(w->list), 0); gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(w->scr), TRUE); gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(w->scr), rows * 36); gtk_widget_set_no_show_all(w->scr, TRUE); gtk_widget_show(w->list);
    g_signal_connect(w->box, "destroy", G_CALLBACK(gone), w); w->t = g_timeout_add(700, tick, w); fill(w); return w->box;
}
