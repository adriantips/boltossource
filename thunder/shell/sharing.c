// Screen sharing, the half that's always awake. Firefox asks if we can as soon as it starts, and this says yes and costs next to nothing.
// When a call really wants the screen it wakes pipewire and xdg-desktop-portal-wlr, hands them its name and the question, and gets the name back once they've been quiet.
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>

#define NAME "org.freedesktop.impl.portal.desktop.wlr"
#define PATH "/org/freedesktop/portal/desktop"
#define I    "org.freedesktop.impl.portal."
#define END  "<arg type='u' direction='out'/><arg type='a{sv}' direction='out'/></method>"
static const char xml[] = "<node><interface name='" I "ScreenCast'><method name='CreateSession'><arg type='o' direction='in'/><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/>" END
    "<method name='SelectSources'><arg type='o' direction='in'/><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/>" END
    "<method name='Start'><arg type='o' direction='in'/><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/>" END
    "<property name='AvailableSourceTypes' type='u' access='read'/><property name='AvailableCursorModes' type='u' access='read'/><property name='version' type='u' access='read'/></interface>"
    "<interface name='" I "Screenshot'><method name='Screenshot'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/>" END
    "<method name='PickColor'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/>" END "<property name='version' type='u' access='read'/></interface></node>";
struct job { GDBusMethodInvocation *r; char *in, *m; GVariant *a; };
static GDBusConnection *bus; static GSubprocess *kid[3]; static GList *queue; static char *who; static int waited, calm, up;

static void drop(struct job *j) { g_free(j->in); g_free(j->m); g_variant_unref(j->a); g_free(j); }
static void said(GObject *o, GAsyncResult *res, gpointer d) { struct job *j = d; GError *e = NULL; GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), res, &e); if (v) { g_dbus_method_invocation_return_value(j->r, v); g_variant_unref(v); } else g_dbus_method_invocation_take_error(j->r, e); drop(j); }
static void on(void) { GList *q = queue; queue = NULL; for (GList *l = q; l; l = l->next) { struct job *j = l->data; g_dbus_connection_call(bus, who, PATH, j->in, j->m, j->a, NULL, G_DBUS_CALL_FLAGS_NONE, G_MAXINT, NULL, said, j); } g_list_free(q); }
static void no(void) { GList *q = queue; queue = NULL; for (GList *l = q; l; l = l->next) { struct job *j = l->data; g_dbus_method_invocation_return_value(j->r, g_variant_new("(ua{sv})", 2, NULL)); drop(j); } g_list_free(q); }
static void quit(void) { for (int i = 2; i >= 0; i--) if (kid[i]) { g_subprocess_send_signal(kid[i], SIGTERM); g_clear_object(&kid[i]); } up = 0; }
static void child(gpointer d) { (void)d; prctl(PR_SET_PDEATHSIG, SIGTERM); }
static GSubprocess *start(const char *a, const char *b) { GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE); g_subprocess_launcher_set_child_setup(l, child, NULL, NULL); GSubprocess *p = g_subprocess_launcher_spawn(l, NULL, a, b, NULL); g_object_unref(l); return p; }
static gboolean look(gpointer d) {      // still something on the air?
    (void)d; if (!who) return FALSE; GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "pw-cli", "ls", "Node", NULL); char *o = NULL; if (p) g_subprocess_communicate_utf8(p, NULL, NULL, &o, NULL, NULL); g_clear_object(&p);
    calm = o && strstr(o, "Video/Source") ? 0 : calm + 1; g_free(o); if (calm < 5) return TRUE; quit(); return FALSE;
}
static gboolean wake(gpointer d) {
    (void)d; static char *s; if (!s) s = g_build_filename(g_get_user_runtime_dir(), "pipewire-0", NULL); waited++; if (who) return FALSE;
    if (!kid[0]) kid[0] = start("pipewire", NULL); else if (!kid[1] && g_file_test(s, G_FILE_TEST_EXISTS)) { kid[1] = start("wireplumber", NULL); kid[2] = start("/usr/libexec/xdg-desktop-portal-wlr", "-r"); }
    if (waited < 150) return TRUE; no(); quit(); return FALSE;
}
static void moved(GDBusConnection *c, const char *from, const char *path, const char *in, const char *sig, GVariant *v, gpointer d) {
    (void)from; (void)path; (void)in; (void)sig; (void)d; const char *now; g_variant_get(v, "(&s&s&s)", NULL, NULL, &now); g_clear_pointer(&who, g_free);
    if (*now && strcmp(now, g_dbus_connection_get_unique_name(c))) { who = g_strdup(now); calm = 0; g_timeout_add_seconds(60, look, NULL); on(); } else quit();
}
static void call(GDBusConnection *c, const char *from, const char *path, const char *in, const char *m, GVariant *a, GDBusMethodInvocation *r, gpointer d) {
    (void)c; (void)from; (void)path; (void)d; struct job *j = g_new(struct job, 1); j->r = r; j->in = g_strdup(in); j->m = g_strdup(m); j->a = g_variant_ref(a); queue = g_list_append(queue, j);
    if (who) on(); else if (!up) { up = 1; waited = 0; if (wake(NULL)) g_timeout_add(100, wake, NULL); }
}
static GVariant *get(GDBusConnection *c, const char *from, const char *path, const char *in, const char *p, GError **e, gpointer d) { (void)c; (void)from; (void)path; (void)e; (void)d; return g_variant_new_uint32(!strcmp(p, "AvailableSourceTypes") ? 1 : !strcmp(p, "AvailableCursorModes") ? 3 : strstr(in, "ScreenCast") ? 4 : 1); }
int main(void) {
    static const GDBusInterfaceVTable vt = { call, get, NULL, { 0 } }; GDBusNodeInfo *n = g_dbus_node_info_new_for_xml(xml, NULL); bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!n || !bus) return 1;
    for (int i = 0; n->interfaces[i]; i++) g_dbus_connection_register_object(bus, PATH, n->interfaces[i], &vt, NULL, NULL, NULL);
    g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", NAME, G_DBUS_SIGNAL_FLAGS_NONE, moved, NULL, NULL);
    g_bus_own_name_on_connection(bus, NAME, G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT, NULL, NULL, NULL, NULL); g_main_loop_run(g_main_loop_new(NULL, FALSE)); return 0;
}
