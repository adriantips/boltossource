// The right end of the panel: network, sound, sticks, the clock, and what each of them opens.
#include "desk.h"
#include <langinfo.h>
#include <math.h>
#include <sys/statvfs.h>

static GtkWidget *clk, *dot, *moon, *sys, *neti, *wire, *fan, *voli, *stk, *keyl, *keyb; static int online = -1, vol, mute, anysnd; static char *sticks;
static GtkWidget *flat(GtkWidget *in, void (*fn)(GtkWidget *, gpointer), const char *tip) { GtkWidget *b = gtk_button_new(); gtk_container_add(GTK_CONTAINER(b), in); g_signal_connect(b, "clicked", G_CALLBACK(fn), NULL); hint(b, tip); return b; }
static GtkWidget *foot(GtkWidget *b, const char *text, const char *cmd) { GtkWidget *f = th_box(0, 4, 0); th_class(f, "foot", 1); th_add(f, th_button(text, "flat", run1, (gpointer)cmd), 0); return th_end(b, f); }

// ---- network
// a little wired network: one box up top, two below
static gboolean draw(GtkWidget *w, cairo_t *c, gpointer d) {
    (void)d; GdkRGBA k; gtk_style_context_get_color(gtk_widget_get_style_context(w), 0, &k); if (online < 1) k.alpha = .35; gdk_cairo_set_source_rgba(c, &k); cairo_translate(c, (gtk_widget_get_allocated_width(w) - 16) / 2, (gtk_widget_get_allocated_height(w) - 16) / 2);
    cairo_rectangle(c, 5, 1, 6, 4); cairo_rectangle(c, 1, 11, 5, 4); cairo_rectangle(c, 10, 11, 5, 4); cairo_rectangle(c, 7.5, 5, 1, 3); cairo_rectangle(c, 3, 8, 10, 1); cairo_rectangle(c, 3, 9, 1, 2); cairo_rectangle(c, 12, 9, 1, 2); cairo_fill(c); return FALSE;
}
static void net(void) {
    char *n = NULL; int up = !access("/run/resolv.conf", F_OK), w = th_wifi_there() ? th_wifi_now(&n) : 0, air = w >= 3 || (!up && th_wifi_there()); if (up != online) { online = up; gtk_widget_queue_draw(wire); }
    th_bars_set(fan, w >= 3 ? w - 3 : w ? 0 : -1); gtk_widget_set_visible(fan, air); gtk_widget_set_visible(wire, !air); gtk_widget_set_opacity(fan, w == 2 ? .6 : 1); gtk_widget_set_tooltip_text(neti, w >= 3 && n ? n : up ? _("Connected") : _("Not connected")); g_free(n);
}
static void netpop(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *b = mkpop(NET, 1), *v; if (!b) return; gtk_widget_set_size_request(b, 340, -1); v = th_add(b, th_box(1, 10, 14), 0); int wifi = th_wifi_there(); if (wifi) th_add(v, th_wifi(8), 0);
    if (online > 0 || !wifi) { char *a = th_out("ip -4 -o addr show scope global | awk '{print $4}' | cut -d/ -f1 | paste -sd' '"); th_row(v, wifi ? _("Address") : _("Network cable"), wifi ? NULL : online > 0 ? _("Connected") : _("Not connected"), th_label(a, "mono")); g_free(a); }
    char *t = th_kern("vpn"), *s = t ? th_val(t, "state") : NULL, *h = t ? th_val(t, "server") : NULL; if (s && strcmp(s, "off")) th_row(v, _("VPN"), !strcmp(s, "on") ? _("Connected") : _("Waiting for the server to answer"), th_label(h, "mono")); g_free(t); g_free(s); g_free(h);
    foot(b, _("Network settings"), "thunder-settings net"); popshow();
}

// ---- sound
static GtkWidget *sl, *pct, *mb, *outs, *micr, *osd, *obar, *oicon; static int still; static guint oid;
static const char *vicon(void) { return !anysnd || mute || !vol ? "audio-volume-muted-symbolic" : vol < 34 ? "audio-volume-low-symbolic" : vol < 67 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic"; }
static void use(GtkWidget *w, gpointer d) { (void)d; th_snd_use(0, g_object_get_data(G_OBJECT(w), "id")); }
static void drag(GtkRange *r, gpointer d) { (void)d; if (still) return; vol = (int)gtk_range_get_value(r); if (mute) { mute = 0; th_snd_mute(0, 0); } th_snd_vol(0, vol); }
static void hush(GtkWidget *w, gpointer d) { (void)w; (void)d; th_snd_mute(0, mute = !mute); }
static void mic(int on, gpointer d) { (void)d; th_snd_mute(1, !on); }
static void heard(GPtrArray *l, gpointer d) {
    (void)d; struct snd *n = NULL; for (guint i = 0; i < l->len; i++) if (((struct snd *)l->pdata[i])->now) n = l->pdata[i]; anysnd = l->len > 0; if (!n && l->len) n = l->pdata[0]; if (n) { vol = n->vol; mute = n->mute; } gtk_image_set_from_icon_name(GTK_IMAGE(voli), vicon(), GTK_ICON_SIZE_MENU); gtk_image_set_pixel_size(GTK_IMAGE(voli), 16);
    if (!popped(SOUND) || !sl) return; still = 1; if (!(gtk_widget_get_state_flags(sl) & GTK_STATE_FLAG_ACTIVE)) gtk_range_set_value(GTK_RANGE(sl), vol); still = 0; char t[16]; g_snprintf(t, 16, "%d%%", vol); gtk_label_set_text(GTK_LABEL(pct), anysnd ? t : ""); gtk_widget_set_sensitive(sl, anysnd); gtk_button_set_image(GTK_BUTTON(mb), th_icon(vicon(), 16));
    th_empty(outs); if (!l->len) th_add(outs, th_label(_("No speakers or headphones found"), "dim"), 0); for (guint i = 0; i < l->len && l->len > 1; i++) { struct snd *s = l->pdata[i]; GtkWidget *r = line(s->now ? "object-select-symbolic" : NULL, s->name, NULL, use, NULL); if (!s->now) gtk_widget_set_margin_start(gtk_bin_get_child(GTK_BIN(r)), 29); g_object_set_data_full(G_OBJECT(r), "id", g_strdup(s->id), g_free); th_add(outs, r, 0); } gtk_widget_show_all(outs);
}
static void mics(GPtrArray *l, gpointer d) { (void)d; struct snd *n = l->len ? l->pdata[0] : NULL; for (guint i = 0; i < l->len; i++) if (((struct snd *)l->pdata[i])->now) n = l->pdata[i]; if (!popped(SOUND) || !micr || !n) return; th_empty(micr); th_row(micr, _("Microphone"), l->len > 1 ? n->name : NULL, th_switch(!n->mute, mic, NULL)); gtk_widget_show_all(micr); }
static void sound(gpointer d) { (void)d; th_snds(0, heard, NULL); if (popped(SOUND)) th_snds(1, mics, NULL); }
static void volpop(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *b = mkpop(SOUND, 1), *v, *h; if (!b) return; gtk_widget_set_size_request(b, 320, -1); v = th_add(b, th_box(1, 8, 12), 0); h = th_add(v, th_box(0, 8, 0), 0); mb = th_add(h, th_tool(vicon(), _("Mute"), hush, NULL), 0); gtk_button_set_image(GTK_BUTTON(mb), NULL);
    sl = th_add(h, gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1), 1); gtk_scale_set_draw_value(GTK_SCALE(sl), FALSE); g_signal_connect(sl, "value-changed", G_CALLBACK(drag), NULL); pct = th_add(h, th_label("", "mono"), 0); gtk_label_set_width_chars(GTK_LABEL(pct), 5); gtk_label_set_xalign(GTK_LABEL(pct), 1); outs = th_add(v, th_box(1, 0, 0), 0); micr = th_add(v, th_box(1, 0, 4), 0);
    GtkWidget **all[] = { &sl, &pct, &mb, &outs, &micr }; for (int i = 0; i < 5; i++) g_object_add_weak_pointer(G_OBJECT(*all[i]), (gpointer *)all[i]); foot(b, _("Sound settings"), "thunder-settings sound"); popshow(); sound(NULL);
}
static gboolean wheel(GtkWidget *w, GdkEventScroll *e, gpointer d) { (void)w; (void)d; double dx = 0, dy = 0; int up = e->direction == GDK_SCROLL_UP; if (gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy)) { if (dy == 0) return TRUE; up = dy < 0; } if (mute) th_snd_mute(0, mute = 0); vol = CLAMP(vol + (up ? 5 : -5), 0, 100); th_snd_vol(0, vol); return TRUE; }
// The keys on the keyboard. A small bar says what they did
static gboolean fade(gpointer d) { (void)d; oid = 0; gtk_widget_hide(osd); return FALSE; }
void volkey(const char *how) {
    if (*how == 'm') th_snd_mute(0, mute = !mute); else { if (mute) th_snd_mute(0, mute = 0); vol = CLAMP(vol + atoi(how), 0, 100); th_snd_vol(0, vol); }
    if (!osd) { osd = layer(GTK_LAYER_SHELL_LAYER_OVERLAY, 0, 0, 0, 0, 1); seethrough(osd); gtk_layer_set_margin(GTK_WINDOW(osd), GTK_LAYER_SHELL_EDGE_BOTTOM, 48); GtkWidget *b = th_box(0, 0, 0), *h = th_box(0, 14, 14); th_class(b, "pop", 1); gtk_container_add(GTK_CONTAINER(osd), b); th_add(b, h, 0); oicon = th_add(h, th_icon("audio-volume-high-symbolic", 18), 0); obar = th_add(h, gtk_progress_bar_new(), 1); gtk_widget_set_size_request(obar, 180, -1); gtk_widget_set_valign(obar, GTK_ALIGN_CENTER); gtk_widget_show_all(b); }
    gtk_image_set_from_icon_name(GTK_IMAGE(oicon), vicon(), GTK_ICON_SIZE_MENU); gtk_image_set_pixel_size(GTK_IMAGE(oicon), 18); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(obar), mute ? 0 : vol / 100.); gtk_widget_show(osd); if (oid) g_source_remove(oid); oid = g_timeout_add(1300, fade, NULL);
}

// ---- sticks: usb0=SanDisk Ultra|31914983424|/media/STICK
static void see(GtkWidget *w, gpointer d) { (void)w; char *q = g_shell_quote(d), *c = g_strdup_printf("xdg-open %s", q); run1(NULL, c); g_free(c); g_free(q); }
static void outed(int ok, char *o, gpointer name) { char *t = g_strdup_printf(ok ? _("%s can be pulled out now") : _("%s is still being used"), (char *)name); notify(t, ok ? "" : !strcmp(o, "busy") ? _("Something has files open on it. Close them and try again.") : _("That didn't work."), "media-removable", NULL); g_free(t); g_free(name); }
static void out(GtkWidget *w, gpointer d) { char *n = g_strdup(g_object_get_data(G_OBJECT(w), "name")), *id = g_strdup(d); unpop(); th_admin(NULL, outed, n, "eject", id, NULL); g_free(id); }
static void stkpop(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *b = mkpop(STICKS, 1), *v; if (!b) return; gtk_widget_set_size_request(b, 340, -1); v = th_add(b, th_box(1, 12, 14), 0); char **l = g_strsplit(sticks ? sticks : "", "\n", 0);
    for (int i = 0; l[i]; i++) {
        char *e = strchr(l[i], '='), **f = e ? g_strsplit(e + 1, "|", 3) : NULL; if (!e) continue; *e = 0; if (g_strv_length(f) < 2) { g_strfreev(f); continue; } char *s, *n = th_stick(f, &s); GtkWidget *h = th_box(0, 6, 0), *x;
        if (f[2] && *f[2]) { x = th_add(h, th_button(_("Open"), NULL, NULL, NULL), 0); g_signal_connect_data(x, "clicked", G_CALLBACK(see), g_strdup(f[2]), (GClosureNotify)(void (*)(void))g_free, 0); }
        x = th_add(h, th_button(_("Eject"), NULL, NULL, NULL), 0); g_signal_connect_data(x, "clicked", G_CALLBACK(out), g_strdup(l[i]), (GClosureNotify)(void (*)(void))g_free, 0); g_object_set_data_full(G_OBJECT(x), "name", n, g_free); th_row(v, n, s, h); g_free(s); g_strfreev(f);
    }
    g_strfreev(l); popshow();
}
// Plugged in for a few seconds and still nowhere to be seen: probably from Windows, and formatted in a way we can't read
static void odd(const char *t) {
    static int had[10]; char **l = g_strsplit(t, "\n", 0); int here[10] = { 0 };
    for (int i = 0; l[i]; i++) { int k = !strncmp(l[i], "usb", 3) ? l[i][3] - '0' : -1; char *e = strchr(l[i], '='), **f = e && k >= 0 && k < 10 ? g_strsplit(e + 1, "|", 3) : NULL; if (f && f[1] && f[2] && *f[2]) { here[k] = 1; had[k] = 99; } else if (f && f[1]) { here[k] = 1; if (++had[k] == 3) { char *y, *n = th_stick(f, &y); notify(n, _("ThunderOS can't read how it's formatted. FAT32 and exFAT work."), "media-removable", NULL); g_free(n); g_free(y); } } g_strfreev(f); }
    for (int k = 0; k < 10; k++) if (!here[k]) had[k] = 0; g_strfreev(l);
}
static void plugs(void) {
    char *t = th_kern("eject"); if (!t) t = g_strdup(""); odd(t); if (sticks && !strcmp(sticks, t)) { g_free(t); return; }
    char **l = g_strsplit(t, "\n", 0); for (int i = 0; l[i] && sticks; i++) {       // new here, and it has something to open
        char *e = strchr(l[i], '='), **f = e ? g_strsplit(e + 1, "|", 3) : NULL; if (f && g_strv_length(f) == 3 && *f[2]) { char *k = g_strdup_printf("|%s", f[2]); if (!strstr(sticks, k)) { char *q = g_shell_quote(f[2]), *c = g_strdup_printf("xdg-open %s", q); char *y, *n = th_stick(f, &y); struct statvfs v; int ro = !statvfs(f[2], &v) && (v.f_flag & ST_RDONLY); notify(n, ro ? _("Click to see what's on it. Nothing on it can be changed.") : _("Click to see what's on it."), "media-removable", c); g_free(q); g_free(c); g_free(n); g_free(y); } g_free(k); } g_strfreev(f);
    }
    g_strfreev(l); g_free(sticks); sticks = t; gtk_widget_set_visible(stk, *t != 0); if (popped(STICKS)) unpop();
}

// ---- two keyboards: DE or RU, whichever is on
static void kbd(void) {
    char *a, *b; th_kbd(&a, &b); const char *n = th_num("keynow", 0) && *b ? b : a; size_t k = strcspn(n, "("); int same = k == strcspn(b, "(") && !strncmp(a, b, k); if (same && n[k]) n += k + 1; char *s = g_ascii_strup(n, (gssize)MIN(strcspn(n, "()"), 3));
    gtk_label_set_text(GTK_LABEL(keyl), s); gtk_widget_set_tooltip_text(keyb, th_keyname(th_num("keynow", 0) && *b ? b : a)); gtk_widget_set_visible(keyb, *b != 0); g_free(s); g_free(a); g_free(b);
}
void otherkeys(void) { th_swapkeys(); kbd(); }
static void keyclick(GtkWidget *w, gpointer d) { (void)w; (void)d; otherkeys(); }

// ---- clock
static gboolean tick(gpointer d);
static void clockset(void) {
    static int last = -1; GDateTime *t = g_date_time_new_now_local(); int m = g_date_time_get_minute(t); if (m != last) { if (last >= 0) due(t); last = m; } char *a = th_when(t, 1), *b = th_when(t, 0), *s = g_strconcat(a, "  ", b, NULL); g_free(a); g_free(b);
    if (strcmp(s, gtk_label_get_text(GTK_LABEL(clk)))) gtk_label_set_text(GTK_LABEL(clk), s); g_free(s); g_date_time_unref(t);
}
static gboolean tick(gpointer d) { (void)d; clockset(); gint64 us = g_get_real_time() % 60000000; g_timeout_add((guint)MIN((60000000 - us) / 1000 + 15, 20000), tick, NULL); return FALSE; }
static gboolean unreadd(GtkWidget *w, cairo_t *c, gpointer d) { (void)d; GdkRGBA k; gtk_style_context_lookup_color(gtk_widget_get_style_context(w), "ac", &k); gdk_cairo_set_source_rgba(c, &k); cairo_arc(c, 4, gtk_widget_get_allocated_height(w) / 2., 3.5, 0, 6.2832); cairo_fill(c); return FALSE; }
void marked(void) { gtk_widget_set_visible(dot, unread() > 0 && !popped(CLOCK)); gtk_widget_set_visible(moon, th_num("quiet", 0)); }
// A month at a glance. GTK's own calendar packs its rows like sardines
static GDate mth; static GtkWidget *mon, *dn[42];
static int monday(void) { return *nl_langinfo(_NL_TIME_FIRST_WEEKDAY) != 1; }
static void month(void) {
    char b[64]; GDate d = mth, now; g_date_set_time_t(&now, time(NULL)); g_date_strftime(b, 64, _("%OB %Y"), &mth); gtk_label_set_text(GTK_LABEL(mon), b); g_date_subtract_days(&d, ((int)g_date_get_weekday(&mth) - (monday() ? 1 : 7) + 7) % 7);
    for (int i = 0; i < 42; i++) { g_snprintf(b, 8, "%d", g_date_get_day(&d)); gtk_label_set_text(GTK_LABEL(dn[i]), b); th_class(dn[i], "dim", g_date_get_month(&d) != g_date_get_month(&mth)); th_class(dn[i], "today", !g_date_compare(&d, &now)); g_date_add_days(&d, 1); }
}
static void flip(GtkWidget *w, gpointer by) { (void)w; if (by) g_date_add_months(&mth, 1); else g_date_subtract_months(&mth, 1); month(); }
static void days(GtkWidget *p) {
    GtkWidget *b = th_add(p, th_box(1, 6, 14), 0), *h = th_add(b, th_box(0, 2, 0), 0), *g = th_add(b, gtk_grid_new(), 0); mon = th_add(h, th_label("", "h2"), 1); th_add(h, th_tool("go-previous-symbolic", _("Last month"), flip, NULL), 0); th_add(h, th_tool("go-next-symbolic", _("Next month"), flip, mon), 0);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE); g_date_set_time_t(&mth, time(NULL)); g_date_set_day(&mth, 1); GDate d; g_date_set_dmy(&d, monday() ? 1 : 7, 1, 2024); char t[32];
    for (int i = 0; i < 49; i++) { GtkWidget *l = th_label("", i < 7 ? "tiny" : NULL); gtk_label_set_xalign(GTK_LABEL(l), .5); gtk_widget_set_size_request(l, 40, 27); if (i < 7) { g_date_strftime(t, 32, "%a", &d); gtk_label_set_text(GTK_LABEL(l), t); g_date_add_days(&d, 1); } else dn[i - 7] = l; gtk_grid_attach(GTK_GRID(g), l, i % 7, i / 7, 1, 1); }
    month();
}
static void clkpop(GtkWidget *w, gpointer d) {
    (void)w; (void)d; GtkWidget *b = mkpop(CLOCK, 1); if (!b) return; gtk_widget_set_size_request(b, 340, -1); notelist(b); th_add(b, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0); days(b);
    char *a = g_strdup(!access("/usr/bin/thunder-calendar", X_OK) ? _("Open Calendar") : ""); if (*a) foot(b, a, "thunder-calendar"); g_free(a); popshow(); marked();
}

// ---- every three seconds, cheap things only
static void stats(void) {
    static unsigned long lb; static gint64 lt; unsigned long v[8] = { 0 }, mt = 0, ma = 0; char b[256] = ""; FILE *f = fopen("/proc/stat", "r"); if (f) { if (fscanf(f, "cpu %lu %lu %lu %lu %lu %lu %lu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) < 4) v[0] = 0; fclose(f); }
    unsigned long busy = v[0] + v[1] + v[2] + v[5] + v[6]; gint64 at = g_get_monotonic_time(); double dt = MAX((at - lt) / 1e6 * sysconf(_SC_CLK_TCK) * g_get_num_processors(), 1); int p = lt && busy > lb ? (int)((busy - lb) * 100 / dt) : 0; lb = busy; lt = at; f = fopen("/proc/meminfo", "r"); if (f) { while (fgets(b, sizeof b, f)) { sscanf(b, "MemTotal: %lu", &mt); sscanf(b, "MemAvailable: %lu", &ma); } fclose(f); }
    g_snprintf(b, sizeof b, "%d%%  %.1f %s", MIN(p, 100), (double)(mt - ma) / 1048576, _("GB")); if (strcmp(b, gtk_label_get_text(GTK_LABEL(sys)))) gtk_label_set_text(GTK_LABEL(sys), b);
}
static gboolean slow(gpointer d) { (void)d; net(); plugs(); if (gtk_widget_get_visible(sys)) stats(); return TRUE; }
void trayagain(void) { gtk_widget_set_visible(sys, th_num("stats", 0)); clockset(); kbd(); slow(NULL); marked(); }
GtkWidget *mktray(void) {
    GtkWidget *h = th_box(0, 0, 0), *n = th_box(0, 0, 0), *c = th_box(0, 7, 0), *v; clk = th_label("", "mono"); th_add(h, mkguests(), 0); sys = th_add(h, th_label("", "mono"), 0); th_class(sys, "dim", 1); stk = th_add(h, flat(th_icon("media-removable-symbolic", 16), stkpop, _("USB sticks")), 0); keyl = th_label("", "mono"); keyb = th_add(h, flat(keyl, keyclick, NULL), 0); wire = th_add(n, gtk_drawing_area_new(), 0); gtk_widget_set_size_request(wire, 18, 18); g_signal_connect(wire, "draw", G_CALLBACK(draw), NULL); fan = th_add(n, th_bars(), 0); neti = th_add(h, flat(n, netpop, NULL), 0);
    voli = th_icon("audio-volume-muted-symbolic", 16); v = th_add(h, flat(voli, volpop, _("Volume")), 0); gtk_widget_add_events(v, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK); g_signal_connect(v, "scroll-event", G_CALLBACK(wheel), NULL); moon = th_add(c, th_icon("notifications-disabled-symbolic", 14), 0); dot = th_add(c, gtk_drawing_area_new(), 0); gtk_widget_set_size_request(dot, 8, 8); g_signal_connect(dot, "draw", G_CALLBACK(unreadd), NULL); th_add(c, clk, 0); th_add(h, flat(c, clkpop, NULL), 0);
    GtkWidget *shy[] = { sys, stk, keyb, moon, dot, wire, fan }; for (int i = 0; i < 7; i++) { gtk_widget_show_all(shy[i]); gtk_widget_set_no_show_all(shy[i], TRUE); gtk_widget_hide(shy[i]); } trayagain(); tick(NULL); g_timeout_add_seconds(3, slow, NULL); th_snd_watch(sound, NULL); return h;
}
