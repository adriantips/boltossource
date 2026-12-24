#include "wel.h"

GtkWidget *win, *next, *back; int live; static GtkWidget *room, *skip, *foot; static int way[PAGES], n, at;
static const struct page pages[PAGES] = {
    [LANG] = { N_("Welcome to ThunderOS"), N_("Which language would you like?"), N_("Next"), m_lang, NULL },
    [KEYS] = { N_("Your keyboard"), N_("Pick the one that's in front of you."), N_("Next"), m_keys, NULL },
    [AIR]  = { N_("Wi-Fi"), N_("Pick your network. With a cable you don't need one."), N_("Next"), m_air, NULL },
    [PICK] = { N_("What would you like to do?"), NULL, NULL, m_pick, NULL },
    [WHERE] = { N_("Where should it go?"), NULL, N_("Next"), m_where, NULL },
    [WHO]  = { N_("Who is it for?"), NULL, N_("Next"), m_who, l_who },
    [SURE] = { N_("Last look before it starts"), NULL, NULL, m_sure, NULL },
    [WORK] = { N_("Installing"), N_("A few minutes. You can keep using everything else."), NULL, m_work, NULL },
    [DONE] = { N_("ThunderOS is installed"), NULL, N_("Restart"), m_done, NULL },
    [YOU]  = { N_("Who is it for?"), N_("With a password nobody else gets in while you're away. It can wait, Settings has it too."), N_("Next"), m_you, l_you },
    [LOOK] = { N_("Make it yours"), N_("All of this can be changed later in Settings."), N_("Next"), m_look, NULL },
    [MORE] = { N_("Anything else you need?"), N_("Tick what you'd like. There's a lot more in Apps, any time."), N_("Next"), m_more, l_more },
    [GET]  = { N_("Getting your programs"), N_("You can close this and start using the computer. You'll hear when they're here."), N_("Next"), m_get, NULL },
    [FIN]  = { N_("That's it"), NULL, N_("Start"), m_fin, NULL } };

GtkWidget *heading(const char *t, const char *s) { GtkWidget *v = th_box(1, 6, 0); th_add(v, th_wrap(t, "h1", 40), 0); if (s) th_add(v, th_wrap(s, "dim", 70), 0); return v; }
GtkWidget *rows(GtkWidget *p, void (*f)(GtkListBox *, GtkListBoxRow *, gpointer), int grow) {
    GtkWidget *l = gtk_list_box_new(), *s = th_scroll(l), *c = th_box(1, 0, 0); th_class(c, "card", 1); th_class(c, "tight", 1); th_add(c, s, 1); th_add(p, c, grow); if (f) g_signal_connect(l, "row-activated", G_CALLBACK(f), NULL); return l;
}
void ready(int ok) { gtk_widget_set_sensitive(next, ok); }
void ring(const char *t, const char *x) {
    GDBusConnection *b = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!b) return; GVariantBuilder a, h; g_variant_builder_init(&a, G_VARIANT_TYPE("as")); g_variant_builder_init(&h, G_VARIANT_TYPE("a{sv}"));
    g_dbus_connection_call_sync(b, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify", g_variant_new("(susssasa{sv}i)", "ThunderOS", 0u, "thunder", t, x, &a, &h, -1), NULL, 0, 2000, NULL, NULL);
}
int wired(void) { char *o = th_out("awk 'NR>1 && $2==\"00000000\"{print $1}' /proc/net/route"); int r = *o && *o != 'w'; g_free(o); return r; }

static void show(void) {
    const struct page *p = &pages[way[at]]; th_empty(room); gtk_window_set_title(GTK_WINDOW(win), n && (way[0] == WHERE || way[at] >= WHERE) && way[at] <= DONE ? _("Install ThunderOS") : _("Welcome"));
    gtk_button_set_label(GTK_BUTTON(next), p->next ? _(p->next) : ""); gtk_button_set_label(GTK_BUTTON(back), _("Back")); gtk_button_set_label(GTK_BUTTON(skip), _("Skip the rest")); th_class(next, "warn", 0); th_class(next, "main", 1); ready(1);
    gtk_widget_set_visible(next, p->next || way[at] == SURE); gtk_widget_set_visible(back, at > 0 && way[at] != WORK && way[at] != DONE && way[at] != GET && way[at] != FIN); gtk_widget_set_visible(skip, !live && way[at] < FIN && way[at] != GET); gtk_widget_set_visible(foot, way[at] != WORK); if (gtk_widget_get_visible(next)) gtk_window_set_default(GTK_WINDOW(win), next);        // hiding it made it forget
    th_add(room, heading(_(p->title), p->sub ? _(p->sub) : NULL), 0); GtkWidget *b = th_add(room, th_box(1, 14, 0), 1); p->make(b); gtk_widget_show_all(room);
}
void go(int s) {
    if (s > 0 && pages[way[at]].leave && !pages[way[at]].leave()) return;
    if (s > 0 && way[at] == DONE) { th_run("/sbin/reboot"); return; }
    if (s > 0 && at == n - 1) { bye(); return; }
    at = CLAMP(at + s, 0, n - 1); if (way[at] == GET && !wants()) at = CLAMP(at + (s ? s : 1), 0, n - 1);
    show();
}
void jump(int p) { for (int i = 0; i < n; i++) if (way[i] == p) { at = i; show(); } }
void forget(int p) { for (int i = 0; i < n; i++) if (way[i] == p) { memmove(way + i, way + i + 1, (size_t)(--n - i) * sizeof *way); if (at >= i) at--; return; } }
void bye(void) { if (!live) th_set("welcomed", "1"); if (busy()) gtk_widget_hide(win); else gtk_main_quit(); }
static void onnext(GtkWidget *w, gpointer d) { (void)w; (void)d; go(1); }
static void onback(GtkWidget *w, gpointer d) { (void)w; (void)d; go(-1); }
static void onskip(GtkWidget *w, gpointer d) { (void)w; (void)d; bye(); }
static gboolean closing(GtkWidget *w, GdkEvent *e, gpointer d) { (void)w; (void)e; (void)d; if (way[at] != WORK || !busy()) bye(); return TRUE; }
static void again(const char *page) { if (page && !strcmp(page, "install") && way[at] < WHERE) jump(WHERE); gtk_widget_show(win); gtk_window_present(GTK_WINDOW(win)); }

int main(int argc, char **argv) {
    const char *a = argc > 1 ? argv[1] : NULL; gtk_init(&argc, &argv); g_set_prgname("thunder-welcome"); th_only("thunder-welcome", a, again); th_style(); live = th_live(); int inst = a && !strcmp(a, "install"), boss = live || strstr(th_out("id -nG"), "sudo") != NULL; char *l = th_get("language", "");
    // What there is to ask. The installer already asked some of it, and passed the answers on
    if (!inst) { if (live || !*l || a) { way[n++] = LANG; way[n++] = KEYS; } if (boss && th_wifi_there() && !wired() && th_wifi_now(NULL) < 3) way[n++] = AIR; }
    if (live) { if (!inst) way[n++] = PICK; way[n++] = WHERE; way[n++] = WHO; way[n++] = SURE; way[n++] = WORK; way[n++] = DONE; } else { if (boss && th_usb() && th_bare()) way[n++] = YOU; way[n++] = LOOK; if (boss) { way[n++] = MORE; way[n++] = GET; } way[n++] = FIN; }
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); th_class(win, "th", 1); gtk_window_set_default_size(GTK_WINDOW(win), 720, 600); gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER); gtk_window_set_icon_name(GTK_WINDOW(win), "thunder"); g_signal_connect(win, "delete-event", G_CALLBACK(closing), NULL);
    GtkWidget *v = th_box(1, 0, 0); gtk_container_add(GTK_CONTAINER(win), v); room = th_box(1, 22, 36); gtk_widget_set_margin_bottom(room, 20); th_add(v, th_scroll(room), 1); foot = th_add(v, th_box(0, 8, 0), 0); th_class(foot, "under", 1);
    back = th_add(foot, th_button("", NULL, onback, NULL), 0); next = th_end(foot, th_button("", "main", onnext, NULL)); skip = th_end(foot, th_button("", "flat", onskip, NULL)); GtkWidget *b[] = { back, next, skip }; for (int i = 0; i < 3; i++) gtk_widget_set_no_show_all(b[i], TRUE);
    gtk_widget_set_can_default(next, TRUE); gtk_window_set_default(GTK_WINDOW(win), next); gtk_widget_show_all(win); show(); g_free(l); gtk_main(); return 0;
}
