// What you copied outlives the program you copied it from. Wayland forgets it as soon as that one closes, so a second copy waits here.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <gio/gunixinputstream.h>
#include "desk.h"
#define MOST (32 << 20)                     // whatever is bigger than this goes with its program
#define OURS "application/x-thunder-kept"

// The part of wlr-data-control we speak, by hand: names, and what's in each message
static const struct wl_interface src_i, dev_i, off_i; static const struct wl_interface *none[2], *a_src[] = { &src_i }, *a_dev[] = { &dev_i, &wl_seat_interface }, *a_off[] = { &off_i };
static const struct wl_message mgr_q[] = { { "create_data_source", "n", a_src }, { "get_data_device", "no", a_dev }, { "destroy", "", none } }, dev_q[] = { { "set_selection", "?o", a_src }, { "destroy", "", none } }, dev_e[] = { { "data_offer", "n", a_off }, { "selection", "?o", a_off }, { "finished", "", none } };
static const struct wl_message src_q[] = { { "offer", "s", none }, { "destroy", "", none } }, src_e[] = { { "send", "sh", none }, { "cancelled", "", none } }, off_q[] = { { "receive", "sh", none }, { "destroy", "", none } }, off_e[] = { { "offer", "s", none } };
static const struct wl_interface mgr_i = { "zwlr_data_control_manager_v1", 1, 3, mgr_q, 0, NULL }, dev_i = { "zwlr_data_control_device_v1", 1, 2, dev_q, 3, dev_e }, src_i = { "zwlr_data_control_source_v1", 1, 2, src_q, 2, src_e }, off_i = { "zwlr_data_control_offer_v1", 1, 2, off_q, 1, off_e };
#define ASK(p, n, ...) wl_proxy_marshal_flags(p, n, NULL, 1, 0, __VA_ARGS__)
#define BYE(p) wl_proxy_marshal_flags(p, 1, NULL, 1, WL_MARSHAL_FLAG_DESTROY)
#define HEAR(p, l, d) wl_proxy_add_listener(p, (void (**)(void))(l), d)

struct bit { char *mime; GByteArray *in; GBytes *all; };          // one way of putting it: as text, as a web page, as a list of files
static struct wl_proxy *mgr, *dev, *ours; static GPtrArray *kept; static GCancellable *stop; static gsize size; static int empty, busy;
static const char *const text[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "STRING", "TEXT", NULL }, *const more[] = { "text/html", "text/uri-list", "x-special/gnome-copied-files", "text/rtf", "image/png", NULL };
static void bfree(gpointer p) { struct bit *b = p; g_free(b->mime); if (b->in) g_byte_array_unref(b->in); if (b->all) g_bytes_unref(b->all); g_free(b); }
static int has(GPtrArray *m, const char *s) { return g_ptr_array_find_with_equal_func(m, s, g_str_equal, NULL); }
static void give(void);
static void forget(void) { g_cancellable_cancel(stop); g_object_unref(stop); stop = g_cancellable_new(); g_ptr_array_set_size(kept, 0); size = 0; }

// ---- a copy of the copy, read while its program is still there
static void got(GObject *s, GAsyncResult *r, gpointer d) {
    struct bit *b = d; GError *e = NULL; busy--; GBytes *x = g_input_stream_read_bytes_finish(G_INPUT_STREAM(s), r, &e);
    if (!x) { if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) g_ptr_array_remove(kept, b); g_error_free(e); g_object_unref(s); return; }          // cancelled: b is gone already
    gsize n; const void *p = g_bytes_get_data(x, &n); if (n) g_byte_array_append(b->in, p, (guint)n); size += n; g_bytes_unref(x);
    if (size > MOST) forget(); else if (n) { g_input_stream_read_bytes_async(G_INPUT_STREAM(s), 1 << 16, G_PRIORITY_LOW, stop, got, b); busy++; return; } else if (b->in->len) { b->all = g_byte_array_free_to_bytes(b->in); b->in = NULL; } else g_ptr_array_remove(kept, b);
    g_object_unref(s); if (empty && !busy && !ours) give();          // copied and gone, quicker than we read
}
static void want(struct wl_proxy *o, const char *mime) {
    int p[2]; if (pipe2(p, O_CLOEXEC)) return; struct bit *b = g_new0(struct bit, 1); b->mime = g_strdup(mime); b->in = g_byte_array_new(); g_ptr_array_add(kept, b);
    ASK(o, 0, mime, p[1]); close(p[1]); g_input_stream_read_bytes_async(g_unix_input_stream_new(p[0], TRUE), 1 << 16, G_PRIORITY_LOW, stop, got, b); busy++;
}

// ---- and handing it out once it's gone
struct pour { int fd; GBytes *b; };
static gpointer pour(gpointer d) {
    struct pour *p = d; gsize n; const char *s = g_bytes_get_data(p->b, &n); sigset_t q; sigemptyset(&q); sigaddset(&q, SIGPIPE); pthread_sigmask(SIG_BLOCK, &q, NULL);
    while (n) { ssize_t w = write(p->fd, s, n); if (w > 0) { s += w; n -= (gsize)w; } else if (errno == EAGAIN) { struct pollfd f = { p->fd, POLLOUT, 0 }; if (poll(&f, 1, 10000) < 1) break; } else if (errno != EINTR) break; }
    close(p->fd); g_bytes_unref(p->b); g_free(p); return NULL;
}
static void sent(void *d, struct wl_proxy *s, const char *mime, int fd) {
    (void)d; (void)s; struct bit *b = NULL; int t = g_strv_contains(text, mime); for (guint i = 0; i < kept->len && !b; i++) { struct bit *k = kept->pdata[i]; if (k->all && (!strcmp(k->mime, mime) || (t && g_strv_contains(text, k->mime)))) b = k; }
    if (!b) { close(fd); return; } struct pour *p = g_new(struct pour, 1); p->fd = fd; p->b = g_bytes_ref(b->all); g_thread_unref(g_thread_new("clip", pour, p));
}
static void over(void *d, struct wl_proxy *s) { (void)d; if (s == ours) ours = NULL; BYE(s); }
static const struct { void (*send)(void *, struct wl_proxy *, const char *, int); void (*cancelled)(void *, struct wl_proxy *); } sl = { sent, over };
static void give(void) {
    int n = 0; for (guint i = 0; i < kept->len; i++) n += ((struct bit *)kept->pdata[i])->all != NULL; if (!n) return;
    ours = wl_proxy_marshal_flags(mgr, 0, &src_i, 1, 0, NULL); HEAR(ours, &sl, NULL); ASK(ours, 0, OURS);
    for (guint i = 0; i < kept->len; i++) { struct bit *b = kept->pdata[i]; if (!b->all) continue; if (g_strv_contains(text, b->mime)) for (int k = 0; text[k]; k++) ASK(ours, 0, text[k]); else ASK(ours, 0, b->mime); }
    ASK(dev, 0, ours);
}

// ---- somebody copied something, or somebody who did has left
static void named(void *d, struct wl_proxy *o, const char *mime) { (void)o; g_ptr_array_add(d, g_strdup(mime)); }
static const struct { void (*offer)(void *, struct wl_proxy *, const char *); } ol = { named };
static void offered(void *d, struct wl_proxy *p, struct wl_proxy *o) { (void)d; (void)p; HEAR(o, &ol, g_ptr_array_new_with_free_func(g_free)); }
static void chosen(void *d, struct wl_proxy *p, struct wl_proxy *o) {
    (void)d; (void)p; empty = !o; if (!o) { if (!ours && !busy) give(); return; } GPtrArray *m = wl_proxy_get_user_data(o);
    if (!has(m, OURS)) { forget(); if (!has(m, "x-kde-passwordManagerHint")) { int w = 0; for (int i = 0; text[i] && !w; i++) if (has(m, text[i])) { want(o, text[i]); w = 1; } for (int i = 0; more[i]; i++) if (has(m, more[i]) && !(w && g_str_has_prefix(more[i], "image"))) want(o, more[i]); } }         // passwords are nobody's to keep, and nobody needs a photo of a table
    g_ptr_array_unref(m); BYE(o);
}
static void finished(void *d, struct wl_proxy *p) { (void)d; if (p == dev) dev = NULL; BYE(p); }
static const struct { void (*data_offer)(void *, struct wl_proxy *, struct wl_proxy *), (*selection)(void *, struct wl_proxy *, struct wl_proxy *), (*finished)(void *, struct wl_proxy *); } dl = { offered, chosen, finished };
void clips(struct wl_registry *r, uint32_t n) { mgr = wl_registry_bind(r, n, &mgr_i, 1); kept = g_ptr_array_new_with_free_func(bfree); stop = g_cancellable_new(); dev = wl_proxy_marshal_flags(mgr, 1, &dev_i, 1, 0, NULL, seat); HEAR(dev, &dl, NULL); }
