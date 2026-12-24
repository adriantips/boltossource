// Network: the cable, the air, and the tunnel through both.
#include "set.h"

static GtkWidget *says[4];
// Another network, another address. Nobody should have to open the page again for that
static gboolean look(gpointer d) {
    (void)d; static char *was; if (!gtk_widget_get_mapped(says[0])) return TRUE; GStatBuf st = { 0 }; g_stat("/run/resolv.conf", &st); char *n = NULL, *s; int w = th_wifi_now(&n);
    s = g_strdup_printf("%d %s %ld.%ld", w > 3 ? 3 : w, n ? n : "", (long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec); g_free(n); if (was && strcmp(was, s)) for (int i = 0; i < 4; i++) askagain(says[i]); g_free(was); was = s; return TRUE;
}
static void card(const char *name, gpointer b) {
    GtkWidget *l = th_wrap(name, "mono", 34); gtk_label_set_selectable(GTK_LABEL(l), TRUE); gtk_widget_set_can_focus(l, FALSE); th_row(th_card(b, NULL), _("Wi-Fi card"), _("ThunderOS can't use this one yet. A network cable works, and so does a phone with USB tethering."), l); gtk_widget_set_no_show_all(b, FALSE); gtk_widget_show_all(b);
}
void p_net(GtkWidget *p) {
    if (th_wifi_there()) th_add(th_card(p, NULL), th_wifi(7), 0);
    else { GtkWidget *b = th_add(p, th_box(1, 0, 0), 0); gtk_widget_set_no_show_all(b, TRUE); th_wifi_card(card, b); }
    GtkWidget *c = th_card(p, _("Connection"));
    says[0] = info(c, _("Address"), "ip -4 -o addr show scope global | awk '{print $4}' | cut -d/ -f1 | paste -sd' '"); says[1] = info(c, _("Router"), "ip route | awk '/^default/{print $3; exit}'"); says[2] = info(c, _("Name servers"), "awk '/^nameserver/{printf \"%s \", $2}' /etc/resolv.conf");
    says[3] = info(c, _("Hardware address"), "for i in $(ip route | sed -n 's/^default.* dev \\([^ ]*\\).*/\\1/p') eth0 wlan0; do cat /sys/class/net/$i/address 2>/dev/null && break; done"); g_timeout_add_seconds(1, look, NULL);
    vpncard(p);
}
