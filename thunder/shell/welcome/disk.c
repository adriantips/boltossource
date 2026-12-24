// Putting it on a disk. This half asks, /usr/lib/thunder/install does.
#include "wel.h"

int working; static char *disk, *how, *dname, *room; static char *full, *user, *pass, *host, *zone; static int hands;      // hands: they typed the username themselves
static const char *tx(GtkWidget *e) { return gtk_entry_get_text(GTK_ENTRY(e)); }
static char *js(const char *s) { GString *o = g_string_new("\""); for (; *s; s++) if (*s == '"' || *s == '\\') g_string_append_printf(o, "\\%c", *s); else if ((guchar)*s < 32) g_string_append_printf(o, "\\u%04x", *s); else g_string_append_c(o, *s); g_string_append_c(o, '"'); return g_string_free(o, FALSE); }
static char *gb(const char *n) { double g = g_ascii_strtod(n, NULL) / 1e9; return g < 1000 ? g_strdup_printf(g < 10 ? "%.1f %s" : "%.0f %s", g, _("GB")) : g_strdup_printf("%.1f %s", g / 1000, _("TB")); }

static void choose(GtkWidget *w, gpointer d) { (void)w; if (GPOINTER_TO_INT(d)) go(1); else bye(); }
static GtkWidget *big(GtkWidget *p, const char *icon, const char *t, const char *s, int on) {
    GtkWidget *b = gtk_button_new(), *h = th_box(0, 18, 10), *v = th_box(1, 4, 0); th_add(h, th_icon(icon, 48), 0); th_add(v, th_label(t, "h2"), 0); th_add(v, th_wrap(s, "dim", 54), 0); gtk_widget_set_valign(v, GTK_ALIGN_CENTER); th_add(h, v, 1); gtk_container_add(GTK_CONTAINER(b), h); th_class(b, "pick", 1); g_signal_connect(b, "clicked", G_CALLBACK(choose), GINT_TO_POINTER(on)); return th_add(p, b, 0);
}
void m_pick(GtkWidget *p) { big(p, "media-removable", _("Try it first"), _("It all runs from the stick. Nothing on this computer changes, and Install ThunderOS stays in the menu."), 0); big(p, "drive-harddisk", _("Install it"), _("Next to Windows or on its own. It takes a few minutes."), 1); }

// ---- where. One line per disk: name model size why-not what's-on-it parts free beside old-one
static GtkWidget *group, *place;
static void picked(GtkToggleButton *b, gpointer d) {
    (void)d; if (!gtk_toggle_button_get_active(b)) return; g_free(disk); g_free(how); g_free(dname); g_free(room); disk = g_strdup(g_object_get_data(G_OBJECT(b), "disk")); how = g_strdup(g_object_get_data(G_OBJECT(b), "how")); dname = g_strdup(g_object_get_data(G_OBJECT(b), "name")); room = g_strdup(g_object_get_data(G_OBJECT(b), "room")); ready(1);
}
static void choice(GtkWidget *c, char **f, const char *name, const char *h, const char *t, const char *s) {
    GtkWidget *b = gtk_radio_button_new_from_widget(group ? GTK_RADIO_BUTTON(group) : NULL), *v = th_box(1, 1, 0); if (!group) { group = b; gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE); }
    th_add(v, th_label(t, NULL), 0); th_add(v, th_wrap(s, "dim", 62), 0); gtk_widget_set_margin_start(v, 8); gtk_container_add(GTK_CONTAINER(b), v); gtk_widget_set_margin_start(b, 4); th_add(c, b, 0);
    g_object_set_data_full(G_OBJECT(b), "disk", g_strdup(f[0]), g_free); g_object_set_data_full(G_OBJECT(b), "how", g_strdup(h), g_free); g_object_set_data_full(G_OBJECT(b), "name", g_strdup(name), g_free); g_object_set_data_full(G_OBJECT(b), "room", g_strdup(f[6]), g_free);
    g_signal_connect(b, "toggled", G_CALLBACK(picked), NULL); if (disk && !strcmp(disk, f[0]) && !strcmp(how, h)) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE); ready(1); }
}
static void listed(int ok, char *o, gpointer d) {
    (void)ok; (void)d; if (!place) return; th_empty(place); group = NULL; char **l = g_strsplit(o, "\n", 0); int n = 0; GtkWidget *none = gtk_radio_button_new(NULL); group = none; g_object_ref_sink(none);     // a hidden one, so nothing is picked until they pick
    for (int i = 0; l[i]; i++) {
        char **f = g_strsplit(l[i], "\t", 0); if (g_strv_length(f) < 9) { g_strfreev(f); continue; } n++; char *sz = gb(f[2]), *t = g_strdup_printf("%s, %s", f[1], sz), *fr = gb(f[6]); int win = strstr(f[4], "Windows") != NULL, parts = atoi(f[5]);
        const char *no = !strcmp(f[3], "self") ? _("ThunderOS is running from this one") : !strcmp(f[3], "small") ? _("Too small. ThunderOS needs 6 GB") : NULL; char *is = no ? g_strdup(no) : *f[4] ? g_strdup_printf(_("%s is on it"), f[4]) : parts ? g_strdup_printf(ngettext("%d partition on it", "%d partitions on it", parts), parts) : g_strdup(_("Nothing on it"));
        GtkWidget *c = th_card(place, NULL), *h = th_add(c, th_box(0, 14, 0), 0), *v = th_box(1, 1, 0); th_add(h, th_icon(f[0][0] == 'u' ? "drive-removable-media" : "drive-harddisk", 32), 0); th_add(v, th_label(t, NULL), 0); th_add(v, th_label(is, "dim"), 0); th_add(h, v, 1);
        if (!no) {
            if (*f[8]) choice(c, f, t, "replace", _("Replace the ThunderOS on it"), _("Your files in that ThunderOS go. Everything else on the disk stays."));
            if (!strcmp(f[7], "ok")) { char *s = g_strdup_printf(win ? _("Uses the %s nobody has claimed yet. Windows and everything in it stay as they are.") : _("Uses the %s nobody has claimed yet. The rest stays as it is."), fr); choice(c, f, t, "beside", win ? _("Next to Windows") : _("In the free space"), s); g_free(s); }
            choice(c, f, t, "whole", _("The whole disk"), !parts ? _("There's nothing on it to lose.") : win ? _("Everything on it gets erased, Windows and all its files too.") : _("Everything on it gets erased."));
            if (win && strcmp(f[7], "ok")) th_add(c, th_wrap(!strcmp(f[7], "bios") ? _("To put it next to Windows, start the stick the newer way: in the boot menu, pick the entry for it that says UEFI.") : !strcmp(f[7], "mbr") ? _("It can't go next to this Windows. The disk is laid out the old way, from before 2012 or so.") : !strcmp(f[7], "esp") ? _("It can't go next to this Windows. The small partition the computer starts from is full or missing.") :
                _("To put it next to Windows, make some room first. In Windows, right-click the Start button, open Disk Management, right-click C: and choose Shrink Volume. 30 GB is a good start. Then come back here."), "dim", 66), 0);
        }
        g_free(sz); g_free(t); g_free(fr); g_free(is); g_strfreev(f);
    }
    g_strfreev(l); if (!n) th_add(th_card(place, NULL), th_wrap(_("There's no disk in this computer that ThunderOS can see. It knows SATA, NVMe, USB and virtual ones."), "dim", 66), 0); gtk_widget_show_all(place);
}
static void lost(GtkWidget *w, gpointer d) { (void)w; (void)d; place = NULL; }
void m_where(GtkWidget *p) { place = th_add(p, th_box(1, 14, 0), 0); g_signal_connect(place, "destroy", G_CALLBACK(lost), NULL); th_add(place, th_label(_("Looking at the disks"), "dim"), 0); ready(0); th_do(NULL, listed, NULL, "sudo", "-n", "/usr/lib/thunder/install", "disks", NULL); }

// ---- who
static GtkWidget *eN, *eU, *eP, *eQ, *eH, *cA, *why; static int autoin, own;       // own: the account is there already, it only needs a name and a password
static const char *guess(void) { static const char *const z[] = { "de_DE", "Europe/Berlin", "en_GB", "Europe/London", "es_ES", "Europe/Madrid", "fr_FR", "Europe/Paris", "it_IT", "Europe/Rome", "nl_NL", "Europe/Amsterdam", "pl_PL", "Europe/Warsaw", "pt_BR", "America/Sao_Paulo", "ja_JP", "Asia/Tokyo", "ko_KR", "Asia/Seoul", "zh_CN", "Asia/Shanghai", NULL }; for (int i = 0; z[i]; i += 2) if (!strcmp(z[i], th_lang())) return z[i + 1]; return "America/New_York"; }
static GtkWidget *entry(const char *v, int secret) { GtkWidget *e = gtk_entry_new(); gtk_entry_set_visibility(GTK_ENTRY(e), !secret); gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE); gtk_entry_set_width_chars(GTK_ENTRY(e), 30); if (v) gtk_entry_set_text(GTK_ENTRY(e), v); return e; }
static void field(GtkWidget *g, int y, const char *n, GtkWidget *w) { gtk_grid_attach(GTK_GRID(g), th_label(n, NULL), 0, y, 1, 1); gtk_grid_attach(GTK_GRID(g), w, 1, y, 1, 1); }
static int fine(int say) {
    const char *u = own ? "you" : tx(eU), *e = ""; if (*u && !g_regex_match_simple("^[a-z_][a-z0-9_-]{0,30}$", u, 0, 0)) e = _("Usernames are small letters from a to z, numbers, - and _"); else if (!own && *u && th_taken(u)) e = _("That username is taken."); else if (*tx(eQ) && strcmp(tx(eP), tx(eQ))) e = _("The two passwords don't match.");
    if (say) gtk_label_set_text(GTK_LABEL(why), e); return !*e && *u && (own || *tx(eP)) && !strcmp(tx(eP), tx(eQ));
}
static void word(void) { if (own) { int no = !*tx(eP) && !*tx(eQ); gtk_button_set_label(GTK_BUTTON(next), no ? _("Go on without a password") : _("Next")); gtk_widget_set_sensitive(cA, !no); } }
static void check(GtkWidget *w, gpointer d) { (void)d; if (w == eU && hands >= 0) hands = 1; ready(fine(1)); word(); }
static void named(GtkWidget *w, gpointer d) { (void)d; if (hands || own) return; char *u = th_login(tx(w)); hands = -1; gtk_entry_set_text(GTK_ENTRY(eU), u); hands = 0; g_free(u); }
static void moved(const char *z, gpointer d) { (void)d; g_free(zone); zone = g_strdup(z); }
static void form(GtkWidget *p) {
    GtkWidget *g = gtk_grid_new(); gtk_grid_set_row_spacing(GTK_GRID(g), 10); gtk_grid_set_column_spacing(GTK_GRID(g), 24); if (!zone) { zone = th_out("readlink /etc/localtime | sed 's|.*/zoneinfo/||'"); if (!strchr(zone, '/') || g_str_has_prefix(zone, "Etc/")) { g_free(zone); zone = g_strdup(guess()); } }
    eN = entry(full, 0); eU = entry(user, 0); eP = entry(pass, 1); eQ = entry(pass, 1); eH = entry(host ? host : "thunder", 0); field(g, 0, _("Your name"), eN); if (own) g_object_ref_sink(eU); else field(g, 1, _("Username"), eU); field(g, 2, _("Password"), eP); field(g, 3, _("Password again"), eQ); field(g, 4, _("Computer name"), eH); field(g, 5, _("Time zone"), th_zone(zone, moved, NULL));
    cA = gtk_check_button_new_with_label(_("Sign in without asking for the password")); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cA), autoin); gtk_grid_attach(GTK_GRID(g), cA, 1, 6, 1, 1); why = th_label("", "err"); gtk_grid_attach(GTK_GRID(g), why, 1, 7, 1, 1); th_add(p, g, 0);
    g_signal_connect(eN, "changed", G_CALLBACK(named), NULL); GtkWidget *e[] = { eU, eP, eQ }; for (int i = 0; i < 3; i++) g_signal_connect(e[i], "changed", G_CALLBACK(check), NULL); ready(fine(0)); word(); gtk_widget_grab_focus(eN);
}
void m_who(GtkWidget *p) { own = 0; form(p); }
void m_you(GtkWidget *p) {
    own = 1; if (!full) { const char *r = g_get_real_name(); full = g_strdup(strcmp(r, "Unknown") && strcmp(r, g_get_user_name()) ? r : ""); } if (!host) host = g_strdup(g_get_host_name()); form(p);
    th_add(p, th_wrap(_("A password doesn't encrypt the stick. Whoever finds it can still read your files on another computer."), "dim", 66), 0);
}
static void take(char **to, const char *v) { if (*to && to == &pass) memset(*to, 0, strlen(*to)); g_free(*to); *to = g_strdup(v); }
int l_who(void) { if (!fine(1)) return 0; take(&full, *tx(eN) ? tx(eN) : tx(eU)); take(&user, tx(eU)); take(&pass, tx(eP)); take(&host, *tx(eH) ? tx(eH) : "thunder"); autoin = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(cA)); return 1; }

// One after the other, they all write to the same few files
static void claimed(int ok, char *o, gpointer d) { (void)o; (void)d; if (!ok) th_say(win, _("The password wasn't set. Settings can do it too, under Users.")); }
int l_you(void) {
    static const char go[] = "a='sudo -n /usr/lib/thunder/admin'; IFS= read -r p; [ -z \"$1\" ] || $a people name \"$1\"; $a hostname \"$2\"; $a timezone \"$3\"; [ -n \"$p\" ] || exit 0; printf '\\n%s\\n%s\\n' \"$p\" \"$p\" | /usr/lib/thunder/password || exit 1; [ \"$4\" != on ] || { $a autologin on; thunder-secrets open < /dev/null; }; exit 0";
    if (!fine(1)) return 0; take(&full, tx(eN)); take(&pass, tx(eP)); take(&host, *tx(eH) ? tx(eH) : "thunder"); autoin = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(cA)); char *in = g_strdup_printf("%s\n", pass); th_do(in, claimed, NULL, "/bin/sh", "-c", go, "sh", full, host, zone, autoin ? "on" : "off", NULL);
    memset(in, 0, strlen(in)); g_free(in); if (*pass) forget(YOU); return 1;
}

void m_sure(GtkWidget *p) {
    int all = !strcmp(how, "whole"); char *f = gb(room), *t = all ? g_strdup_printf(_("Everything on %s gets erased, and ThunderOS goes on it."), dname) : !strcmp(how, "replace") ? g_strdup_printf(_("The ThunderOS on %s gets replaced by a new one. The rest of the disk stays as it is."), dname) : g_strdup_printf(_("ThunderOS goes into the %s of free space on %s. Everything else on it stays as it is."), f, dname);
    GtkWidget *c = th_card(p, NULL); th_add(c, th_wrap(t, NULL, 66), 0); g_free(t); t = g_strdup_printf(_("You sign in as %s, and the computer is called %s."), full, host); th_add(c, th_wrap(t, NULL, 66), 0); if (!all) th_add(c, th_wrap(_("From then on the computer asks which system you want when it starts."), NULL, 66), 0);
    gtk_button_set_label(GTK_BUTTON(next), all ? _("Erase and install") : _("Install")); th_class(next, "main", !all); th_class(next, "warn", all); g_free(t); g_free(f);
}

// ---- doing it
static GtkWidget *bar, *what;
static void ended(int ok, const char *last, gpointer d) {
    (void)d; working = 0; if (ok) { if (!gtk_window_is_active(GTK_WINDOW(win))) ring(_("ThunderOS is installed"), _("Restart whenever you like.")); go(1); return; }
    char *t = g_strdup_printf(_("It didn't work: %s"), last); if (what) { gtk_label_set_text(GTK_LABEL(what), t); th_class(what, "dim", 0); th_class(what, "err", 1); } g_free(t); gtk_widget_show(gtk_widget_get_parent(back)); gtk_widget_show(back);
}
static void nowhat(GtkWidget *w, gpointer d) { (void)w; (void)d; what = NULL; }
void m_work(GtkWidget *p) {
    bar = th_add(p, gtk_progress_bar_new(), 0); what = th_add(p, th_wrap(_("Starting"), "dim", 70), 0); g_signal_connect(what, "destroy", G_CALLBACK(nowhat), NULL);
    const char *k[] = { "disk", disk, "how", how, "name", full, "user", user, "host", host, "password", pass, "zone", zone, "language", th_lang(), NULL }; char *kb, *k2; th_kbd(&kb, &k2); if (*k2 && th_num("keynow", 0)) { char *s = kb; kb = k2; k2 = s; }       // the one the password was typed on goes first
    GString *q = g_string_new("{"); for (int i = 0; k[i]; i += 2) { char *v = js(k[i + 1]); g_string_append_printf(q, "\"%s\": %s, ", k[i], v); g_free(v); } g_string_append_printf(q, "\"keyboard\": \"%s%s%s\", \"auto\": %s}\n", kb, *k2 ? "," : "", k2, autoin ? "true" : "false"); g_free(kb); g_free(k2);
    const char *a[] = { "sudo", "-n", "/usr/lib/thunder/install", "run", NULL }; struct th_job *j = th_job(a, bar, what, ended, NULL); working = j != NULL; if (j) th_send(j, q->str); else ended(0, _("That didn't work."), NULL); memset(q->str, 0, q->len); g_string_free(q, TRUE);
}
void m_done(GtkWidget *p) { th_add(p, th_wrap(_("Restart, and pull the stick out while the screen is dark."), NULL, 66), 0); th_add(p, th_wrap(_("If it starts from the stick again anyway, pull it out and restart once more."), "dim", 66), 0); }
