// The sign-in screen. It never learns whether a password was right: init, on the other end of descriptor 9, decides.
#include "th.h"
#include <gdk/gdkwayland.h>
#include "backdrop.h"
#include <gtk-layer-shell/gtk-layer-shell.h>
#include <pwd.h>
#include <sys/stat.h>
#include <time.h>

static GtkWidget *people, *pw, *in, *msg, *clk, *day; static time_t bad0; static cairo_surface_t *bg; static int bw, bh, bk; static char *only; static int wrong;
static time_t badat(void) { struct stat s; return stat("/run/thunder/badlogin", &s) ? 0 : s.st_mtime * 1000 + s.st_mtim.tv_nsec / 1000000; }
static const char *lang(void);
static void tell(void) { th_class(msg, "err", wrong); th_class(msg, "dim", !wrong); gtk_label_set_text(GTK_LABEL(msg), wrong ? _("That password isn't right") : gdk_keymap_get_caps_lock_state(gdk_keymap_get_for_display(gdk_display_get_default())) ? _("Caps Lock is on") : lang()); }
// Two keyboards. GTK keeps to itself which one is on, so ask the compositor
static char **kbs; static guint on;
static const char *lang(void) { return kbs && kbs[0] && kbs[1] && on < g_strv_length(kbs) ? th_keyname(kbs[on]) : ""; }
static void kmap(void *d, struct wl_keyboard *k, uint32_t f, int fd, uint32_t n) { (void)d; (void)k; (void)f; (void)n; close(fd); }
static void kin(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *w, struct wl_array *a) { (void)d; (void)k; (void)s; (void)w; (void)a; }
static void kout(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *w) { (void)d; (void)k; (void)s; (void)w; }
static void kkey(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t c, uint32_t u) { (void)d; (void)k; (void)s; (void)t; (void)c; (void)u; }
static void kmod(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)s; (void)a; (void)b; (void)c; if (g != on) { on = g; tell(); } }
static void krep(void *d, struct wl_keyboard *k, int a, int b) { (void)d; (void)k; (void)a; (void)b; }
static const struct wl_keyboard_listener kl = { kmap, kin, kout, kkey, kmod, krep };
static void caps(GdkKeymap *k, gpointer d) { (void)k; (void)d; tell(); }
static const char *who(void) { GtkListBoxRow *r = people ? gtk_list_box_get_selected_row(GTK_LIST_BOX(people)) : NULL; return r ? g_object_get_data(G_OBJECT(r), "id") : only; }
// Some people have no password. init knows who, and tells us in OPEN. They get a button instead
static int bare(const char *u) { const char *s = g_getenv("OPEN"); if (!s || !u) return 0; char **v = g_strsplit(s, " ", 0); int r = g_strv_contains((const char *const *)v, u); g_strfreev(v); return r; }
static void face(void) { int b = bare(who()); gtk_widget_set_visible(in, b); gtk_widget_set_visible(pw, !b); gtk_widget_set_sensitive(pw, TRUE); gtk_widget_set_sensitive(in, TRUE); gtk_widget_grab_focus(b ? in : pw); }
static int tries; static guint eye;
static gboolean look(gpointer d) { (void)d; time_t b = badat(); if (b && b != bad0) { bad0 = b; wrong = 1; tell(); face(); eye = 0; return FALSE; } if (++tries > 160) { face(); eye = 0; return FALSE; } return TRUE; }
static void enter(GtkWidget *w, gpointer d) {
    (void)w; (void)d; const char *u = who(), *p = gtk_entry_get_text(GTK_ENTRY(pw)); if (!u || (!*p && !bare(u))) return; char b[400]; int n = snprintf(b, sizeof b, "%s%c%s", u, 0, p) + 1; if (n > (int)sizeof b) return;
    bad0 = badat(); (void)!write(9, b, (size_t)n); memset(b, 0, sizeof b); wrong = 0; gtk_entry_set_text(GTK_ENTRY(pw), ""); tell(); gtk_widget_set_sensitive(pw, FALSE); gtk_widget_set_sensitive(in, FALSE); tries = 0; if (!eye) eye = g_timeout_add(50, look, NULL);
}
static void picked(void) { wrong = 0; tell(); gtk_entry_set_text(GTK_ENTRY(pw), ""); face(); }
// the arrow keys walk through the names without leaving the password
static gboolean walk(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)w; (void)d; int k = e->keyval == GDK_KEY_Down ? 1 : e->keyval == GDK_KEY_Up ? -1 : 0; if (!k || !people) return FALSE;
    GtkListBox *l = GTK_LIST_BOX(people); GtkListBoxRow *r = gtk_list_box_get_row_at_index(l, MAX(gtk_list_box_row_get_index(gtk_list_box_get_selected_row(l)) + k, 0)); if (r) { gtk_list_box_select_row(l, r); gtk_widget_grab_focus(GTK_WIDGET(r)); picked(); } return TRUE;
}
static gboolean show(gpointer r) { gtk_widget_grab_focus(r); face(); return FALSE; }
static void arrow(GtkEntry *e, GtkEntryIconPosition p, GdkEvent *v, gpointer d) { (void)p; (void)v; enter(GTK_WIDGET(e), d); }
static void typed(GtkEditable *e, gpointer d) { (void)d; if (wrong && *gtk_entry_get_text(GTK_ENTRY(e))) { wrong = 0; tell(); } }
static gboolean tick(gpointer d) { (void)d; GDateTime *t = g_date_time_new_now_local(); char *s = g_date_time_format(t, th_24() ? "%H:%M" : "%-I:%M"), *q = th_when(t, 2); gtk_label_set_text(GTK_LABEL(clk), s); gtk_label_set_text(GTK_LABEL(day), q); g_free(s); g_free(q); g_date_time_unref(t); return TRUE; }
static void sh1(GtkWidget *w, gpointer c) { (void)w; th_run(c); }
static gboolean draw(GtkWidget *w, cairo_t *c, gpointer d) {
    (void)d; int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), k = gtk_widget_get_scale_factor(w), b;
    if (!bg || bw != W || bh != H || bk != k) { if (bg) cairo_surface_destroy(bg); bg = backdrop("/usr/share/backgrounds/thunder/ridge.png", (bw = W) * k, (bh = H) * k, &b); bk = k; cairo_surface_set_device_scale(bg, k, k); } cairo_set_source_surface(c, bg, 0, 0); cairo_paint(c); return FALSE;
}
static GtkWidget *mid(GtkWidget *l) { gtk_label_set_xalign(GTK_LABEL(l), .5); return l; }
int main(int argc, char **argv) {
    gtk_init(&argc, &argv); th_style(); GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL), *o = gtk_overlay_new(), *b = th_box(1, 0, 0), *f = th_box(0, 6, 0); gtk_style_context_add_class(gtk_widget_get_style_context(w), "th"); gtk_widget_set_app_paintable(w, TRUE); g_signal_connect(w, "draw", G_CALLBACK(draw), NULL);
    gtk_layer_init_for_window(GTK_WINDOW(w)); gtk_layer_set_layer(GTK_WINDOW(w), GTK_LAYER_SHELL_LAYER_TOP); for (int i = 0; i < 4; i++) gtk_layer_set_anchor(GTK_WINDOW(w), i, TRUE); gtk_layer_set_keyboard_mode(GTK_WINDOW(w), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE); gtk_layer_set_exclusive_zone(GTK_WINDOW(w), -1);
    gtk_container_add(GTK_CONTAINER(w), o); gtk_container_add(GTK_CONTAINER(o), b); gtk_widget_set_halign(b, GTK_ALIGN_CENTER); gtk_widget_set_valign(b, GTK_ALIGN_CENTER); gtk_widget_set_size_request(b, 280, 360);
    clk = th_add(b, mid(th_label("", "face")), 0); day = th_add(b, mid(th_label("", "date")), 0); GPtrArray *u = g_ptr_array_new(); struct passwd *p; struct stat h; time_t t = 0; int last = 0; while ((p = getpwent())) if (p->pw_uid >= 1000 && p->pw_uid < 60000) { if (!stat(p->pw_dir, &h) && h.st_mtime > t) { t = h.st_mtime; last = (int)u->len / 2; } char *n = g_strndup(p->pw_gecos, strcspn(p->pw_gecos, ",")); g_ptr_array_add(u, g_strdup(p->pw_name)); g_ptr_array_add(u, *n ? n : g_strdup(p->pw_name)); }
    // One person needs no list. With more, whoever was here last is lit
    GtkWidget *user; if (u->len <= 2) { only = u->len ? u->pdata[0] : NULL; user = mid(th_label(u->len ? u->pdata[1] : "", "who")); } else {
        people = gtk_list_box_new(); th_class(people, "people", 1); user = th_scroll(people); gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(user), TRUE); gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(user), 200);
        for (guint i = 0; i < u->len; i += 2) { gtk_container_add(GTK_CONTAINER(people), mid(th_label(u->pdata[i + 1], "who"))); GtkListBoxRow *r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(people), (int)i / 2); g_object_set_data(G_OBJECT(r), "id", u->pdata[i]); if ((int)i / 2 == last) { gtk_list_box_select_row(GTK_LIST_BOX(people), r); g_idle_add(show, r); } }
        g_signal_connect_swapped(people, "row-activated", G_CALLBACK(picked), NULL);
    }
    th_add(b, user, 0); gtk_widget_set_margin_top(user, people ? 32 : 44); pw = th_add(b, gtk_entry_new(), 0); gtk_widget_set_margin_top(pw, 10); gtk_entry_set_visibility(GTK_ENTRY(pw), FALSE); gtk_entry_set_placeholder_text(GTK_ENTRY(pw), _("Password")); g_object_set(pw, "caps-lock-warning", FALSE, NULL); gtk_entry_set_icon_from_icon_name(GTK_ENTRY(pw), GTK_ENTRY_ICON_SECONDARY, "go-next-symbolic"); gtk_entry_set_icon_tooltip_text(GTK_ENTRY(pw), GTK_ENTRY_ICON_SECONDARY, _("Sign in"));
    g_signal_connect(pw, "activate", G_CALLBACK(enter), NULL); g_signal_connect(pw, "key-press-event", G_CALLBACK(walk), NULL); char *kf = th_file("/etc/thunder/keyboard"); kbs = g_strsplit(g_strstrip(kf), ",", 0); g_free(kf); if (kbs[0] && kbs[1]) wl_keyboard_add_listener(wl_seat_get_keyboard(gdk_wayland_seat_get_wl_seat(gdk_display_get_default_seat(gdk_display_get_default()))), &kl, NULL); g_signal_connect(pw, "icon-release", G_CALLBACK(arrow), NULL); g_signal_connect(pw, "changed", G_CALLBACK(typed), NULL); in = th_add(b, th_button(_("Sign in"), "main", enter, NULL), 0); gtk_widget_set_margin_top(in, 10); g_signal_connect(in, "key-press-event", G_CALLBACK(walk), NULL); msg = th_add(b, mid(th_label("", "err")), 0); gtk_widget_set_margin_top(msg, 12); g_signal_connect(gdk_keymap_get_for_display(gdk_display_get_default()), "state-changed", G_CALLBACK(caps), NULL); tell();
    gtk_widget_set_halign(f, GTK_ALIGN_END); gtk_widget_set_valign(f, GTK_ALIGN_END); g_object_set(f, "margin", 14, NULL); th_add(f, th_button(_("Restart"), "flat", sh1, "/sbin/reboot"), 0); th_add(f, th_button(_("Shut down"), "flat", sh1, "/sbin/poweroff"), 0); gtk_overlay_add_overlay(GTK_OVERLAY(o), f);
    tick(NULL); g_timeout_add_seconds(5, tick, NULL); gtk_widget_set_no_show_all(in, TRUE); gtk_widget_set_no_show_all(pw, TRUE); gtk_widget_show_all(w); face(); gtk_main(); return 0;
}
