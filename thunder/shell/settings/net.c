// Network: the cable, the air, and the tunnel through both.
#include "set.h"

static GtkWidget *says[5], *air, *not; static int there;
static void card(const char *name, gpointer b);
static void seen(GtkWidget *w, int on) { gtk_widget_set_no_show_all(w, FALSE); if (on) gtk_widget_show_all(w); else gtk_widget_hide(w); gtk_widget_set_no_show_all(w, TRUE); }
// A Wi-Fi stick can turn up, or walk off, while somebody is looking
static void sticks(void) {
    static int asked; int t = th_wifi_there(); if (t == there) return; if (there < 0) asked = 0; there = t; GList *l = gtk_container_get_children(GTK_CONTAINER(air)); if (t && !l) th_add(th_card(air, NULL), th_wifi(7), 0); g_list_free(l);
    seen(air, t); if (!t && !asked) { asked = 1; th_wifi_card(card, not); } l = gtk_container_get_children(GTK_CONTAINER(not)); if (l) seen(not, !t); g_list_free(l);
}
// Another network, another address. Nobody should have to open the page again for that
static gboolean look(gpointer d) {
    (void)d; static char *was; if (!gtk_widget_get_mapped(says[0])) return TRUE; sticks(); GStatBuf st = { 0 }; g_stat("/run/resolv.conf", &st); char *n = NULL, *s; int w = th_wifi_now(&n);
    GString *e = g_string_new(NULL); for (int i = 0; i < 6; i++) { char p[48], *v = NULL; g_snprintf(p, 48, "/sys/class/net/eth%d/speed", i); if (g_file_get_contents(p, &v, NULL, NULL)) g_string_append_printf(e, "%d%s", i, v); g_free(v); }
    s = g_strdup_printf("%d %s %ld.%ld %s", w > 3 ? 3 : w, n ? n : "", (long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec, e->str); g_free(n); g_string_free(e, TRUE); if (was && strcmp(was, s)) for (int i = 0; i < 5; i++) askagain(says[i]); g_free(was); was = s; return TRUE;
}
static void odd(const char *title, const char *what, const char *name, gpointer b) {
    GtkWidget *l = th_wrap(name, "mono", 34); gtk_label_set_selectable(GTK_LABEL(l), TRUE); gtk_widget_set_can_focus(l, FALSE); th_row(th_card(b, NULL), title, what, l); gtk_widget_set_no_show_all(b, FALSE); gtk_widget_show_all(b);
}
static void card(const char *name, gpointer b) { if (there) return; odd(_("Wi-Fi card"), _("ThunderOS can't use this one yet. A network cable works, and so does a phone with USB tethering."), name, b); }
static void plain(const char *name, gpointer b) { odd(_("Network cable"), _("ThunderOS can't use this one yet. A USB network adapter works, and so does a phone with USB tethering."), name, b); }
// What the cable goes into, and how fast that is. The ones with nothing in them only if there's nothing better to say
static char *cable(void) {
    char *no = g_shell_quote(_("not plugged in")), *r = g_strdup_printf("no=%s; for i in /sys/class/net/eth*; do [ -e $i/chip ] || continue; c=$(cat $i/chip); s=$(cat $i/speed); case $s in -1) o=${o:-\"$c, $no\"};; 2500) y=\"$y; $c, 2.5 Gbit/s\";; *000) y=\"$y; $c, ${s%%000} Gbit/s\";; *) y=\"$y; $c, $s Mbit/s\";; esac; done; y=${y#; }; echo \"${y:-$o}\"", no); g_free(no); return r;
}
void p_net(GtkWidget *p) {
    air = th_add(p, th_box(1, 0, 0), 0); not = th_add(p, th_box(1, 0, 0), 0); gtk_widget_set_no_show_all(air, TRUE); gtk_widget_set_no_show_all(not, TRUE); there = -1; sticks();
    GtkWidget *w = th_add(p, th_box(1, 0, 0), 0); gtk_widget_set_no_show_all(w, TRUE); th_cable_card(plain, w);
    GtkWidget *c = th_card(p, _("Connection"));
    char *q = cable(); says[4] = info(c, _("Network cable"), q); g_free(q);
    says[0] = info(c, _("Address"), "ip -4 -o addr show scope global | awk '{print $4}' | cut -d/ -f1 | paste -sd' '"); says[1] = info(c, _("Router"), "ip route | awk '/^default/{print $3; exit}'"); says[2] = info(c, _("Name servers"), "awk '/^nameserver/{printf \"%s \", $2}' /etc/resolv.conf");
    says[3] = info(c, _("Hardware address"), "for i in $(ip route | sed -n 's/^default.* dev \\([^ ]*\\).*/\\1/p') eth0 wlan0; do cat /sys/class/net/$i/address 2>/dev/null && break; done"); g_timeout_add_seconds(1, look, NULL);
    vpncard(p);
}
