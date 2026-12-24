// Nobody has touched anything for a while: go dark, then lock. The compositor counts, and it knows when a film is playing.
#include "desk.h"
#include "idle.h"

struct wl_seat *seat; static struct ext_idle_notifier_v1 *mgr; static struct ext_idle_notification_v1 *a, *b; static int da, db;
static void idled(void *d, struct ext_idle_notification_v1 *n) { (void)n; if (d) th_run("exec /usr/lib/thunder/lock"); else dark(1); }
static void back(void *d, struct ext_idle_notification_v1 *n) { (void)n; if (!d) dark(0); }
static const struct ext_idle_notification_v1_listener l = { idled, back };
static struct ext_idle_notification_v1 *ask(int min, void *d) { if (min <= 0) return NULL; struct ext_idle_notification_v1 *n = ext_idle_notifier_v1_get_idle_notification(mgr, (uint32_t)min * 60000, seat); ext_idle_notification_v1_add_listener(n, &l, d); return n; }
void stillagain(void) {
    if (!mgr) return; int x = th_num("dark", 10), y = th_num("lock", access("/etc/thunder/autologin", F_OK) && !th_live() ? 15 : 0);
    if (x != da || !a) { if (a) ext_idle_notification_v1_destroy(a); a = ask(da = x, NULL); }
    if (y != db || !b) { if (b) ext_idle_notification_v1_destroy(b); b = ask(db = y, &db); }
}
void idles(struct wl_registry *r, uint32_t n, uint32_t v) { (void)v; mgr = wl_registry_bind(r, n, &ext_idle_notifier_v1_interface, 1); }
