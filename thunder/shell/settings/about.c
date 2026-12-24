// About: what this computer is, and what it's called.
#include "set.h"

static void rename_(GtkWidget *e, gpointer d) { (void)d; const char *t = gtk_entry_get_text(GTK_ENTRY(e)); if (*t) th_admin(NULL, NULL, NULL, "hostname", t, NULL); }
static gboolean renamef(GtkWidget *e, GdkEvent *v, gpointer d) { (void)v; rename_(e, d); return FALSE; }
static void run(GtkWidget *w, gpointer d) { (void)w; th_run(d); }
void p_about(GtkWidget *p) {
    GtkWidget *h = th_add(p, th_box(0, 16, 0), 0), *v = th_box(1, 0, 0), *c = th_card(p, NULL), *e = gtk_entry_new(); th_add(h, th_mark(48, "#f2b63c"), 0); th_add(h, v, 0); th_add(v, th_label("ThunderOS", "h2"), 0); char *os = th_file("/etc/os-release"), *n = th_val(os, "VERSION_ID"), *s; if (n) g_strdelimit(n, "\"", ' '); s = g_strdup_printf(_("Version %s"), n ? g_strstrip(n) : "?"); th_add(v, th_label(s, "dim"), 0); g_free(s); g_free(n); n = th_val(os, "BUILD_ID"); if (n) { g_strdelimit(n, "\"", ' '); s = g_strdup_printf(_("Build %s"), g_strstrip(n)); th_add(v, th_label(s, "tiny"), 0); g_free(s); g_free(n); } g_free(os);
    s = th_out("hostname"); gtk_entry_set_text(GTK_ENTRY(e), s); g_free(s); gtk_entry_set_width_chars(GTK_ENTRY(e), 22); g_signal_connect(e, "activate", G_CALLBACK(rename_), NULL); g_signal_connect(e, "focus-out-event", G_CALLBACK(renamef), NULL); th_row(c, _("Name of this computer"), _("How others see it on the network"), only(p, e));
    info(c, _("Processor"), "sed -n 's/^model name[^:]*: //p' /proc/cpuinfo | head -1"); info(c, _("Cores"), "nproc"); char m[400]; g_snprintf(m, 400, "awk '/MemTotal/{printf \"%%.1f %s\", $2/1048576}' /proc/meminfo", _("GB")); info(c, _("Memory"), m); g_snprintf(m, 400, "df -B1 / | awk 'NR==2{printf \"%%.1f %s\", $2/1e9}'", _("GB")); info(c, _("Disk"), m);
    // "NVIDIA Corporation TU106 [GeForce RTX 2060 SUPER]" is a mouthful
    info(c, _("Graphics"), "thunder hardware --raw | sed -n 's/^Graphics\t\\([^\t]*\\).*/\\1/p' | sed 's/^Advanced Micro.*ATI\\]/AMD/; s/ Corporation//; s/ [^[]*\\[\\(.*\\)\\]$/ \\1/; q'");
    g_snprintf(m, 400, "awk '{m = int($1 / 60); h = int(m / 60); d = int(h / 24); if (d) printf \"%s\", d, h %% 24; else if (h) printf \"%s\", h, m %% 60; else printf \"%s\", m}' /proc/uptime", _("%d d %d h"), _("%d h %d min"), _("%d min")); info(c, _("Running for"), m);
    c = th_card(p, _("Look closer")); th_row(c, _("Monitor"), _("Which programs run, and what they use"), th_button(_("Open"), NULL, run, "thunder-monitor")); th_row(c, _("Hardware"), _("Everything that's plugged in, and what drives it"), th_button(_("Show"), NULL, run, "foot -H thunder hardware"));
    if (!access("/usr/lib/thunder/check", X_OK) && th_boss()) th_row(c, _("Check this PC"), _("Three minutes of sound, network, disk and speed. It writes a report without names or addresses"), th_button(_("Start"), NULL, run, "foot -H /usr/lib/thunder/check"));
}
