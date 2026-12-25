// The last few steps: shared memory, and telling whoever draws the desktop that there's a new picture in it.
#define _GNU_SOURCE
#include "window.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xcb/shm.h>
#include <xcb/xcb.h>
#define PICS 4

struct buf { struct wl_buffer *b; uint8_t *p; int busy; };
struct window { struct place at; uint32_t w, h; int kind, alpha; size_t size; uint8_t *mem;
    struct wl_event_queue *q; struct wl_display *dpy; struct wl_registry *reg; struct wl_shm *shm; struct wl_surface *sf; struct wl_callback *cb; struct buf b[PICS]; int bgr;
    xcb_connection_t *x; xcb_shm_seg_t seg; xcb_gcontext_t gc; uint8_t depth; int shared; uint32_t most; struct timespec next; };

static uint8_t *memory(size_t n, int *fd) { *fd = memfd_create("picture", MFD_CLOEXEC); if (*fd < 0) return 0; uint8_t *p = ftruncate(*fd, (off_t)n) ? MAP_FAILED : mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0); if (p == MAP_FAILED) { close(*fd); return 0; } return p; }
static void copy(uint8_t *restrict d, const uint8_t *restrict s, size_t n, int kind) {
    if (!kind) { memcpy(d, s, n); return; } const uint32_t *restrict a = (const void *)s; uint32_t *restrict b = (void *)d; n /= 4;
    if (kind == 1) for (size_t i = 0; i < n; i++) b[i] = (a[i] & 0xFF00FF00) | (a[i] & 255) << 16 | (a[i] >> 16 & 255);      // red and blue the other way round
    else if (kind == 2) for (size_t i = 0; i < n; i++) b[i] = 0xFF000000 | (a[i] >> 22 & 255) << 16 | (a[i] >> 12 & 255) << 8 | (a[i] >> 2 & 255); else for (size_t i = 0; i < n; i++) b[i] = 0xFF000000 | (a[i] >> 2 & 255) << 16 | (a[i] >> 12 & 255) << 8 | (a[i] >> 22 & 255);
}

// ---- Wayland. All of it on a queue of its own, so the game never sees any of this
static void format(void *a, struct wl_shm *s, uint32_t f) { (void)s; struct window *w = a; if (f == (w->alpha ? WL_SHM_FORMAT_ABGR8888 : WL_SHM_FORMAT_XBGR8888)) w->bgr = 1; }
static const struct wl_shm_listener onshm = { .format = format };
static void global(void *a, struct wl_registry *r, uint32_t id, const char *n, uint32_t v) { (void)v; struct window *w = a; if (!strcmp(n, "wl_shm") && !w->shm) { w->shm = wl_registry_bind(r, id, &wl_shm_interface, 1); wl_shm_add_listener(w->shm, &onshm, w); } }
static void ungone(void *a, struct wl_registry *r, uint32_t id) { (void)a; (void)r; (void)id; }
static const struct wl_registry_listener onreg = { global, ungone };
static void freed(void *a, struct wl_buffer *b) { (void)b; ((struct buf *)a)->busy = 0; } static const struct wl_buffer_listener onbuf = { freed };
static void frame(void *a, struct wl_callback *c, uint32_t t) { (void)t; struct window *w = a; wl_callback_destroy(c); w->cb = 0; } static const struct wl_callback_listener onframe = { frame };
static int hear(struct window *w, int ms) {      // whatever came in for us, waiting up to ms for it
    while (wl_display_prepare_read_queue(w->dpy, w->q)) if (wl_display_dispatch_queue_pending(w->dpy, w->q) < 0) return -1; wl_display_flush(w->dpy);
    struct pollfd f = { wl_display_get_fd(w->dpy), POLLIN, 0 }; int r = poll(&f, 1, ms); if (r > 0) { if (wl_display_read_events(w->dpy)) return -1; } else wl_display_cancel_read(w->dpy); return wl_display_dispatch_queue_pending(w->dpy, w->q) < 0 ? -1 : r;
}
static long left(const struct timespec *t) { struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n); return (t->tv_sec - n.tv_sec) * 1000 + (t->tv_nsec - n.tv_nsec) / 1000000; }
static void ahead(struct timespec *t, long ns) { clock_gettime(CLOCK_MONOTONIC, t); t->tv_nsec += ns; t->tv_sec += t->tv_nsec / 1000000000; t->tv_nsec %= 1000000000; }
static int wl_open(struct window *w) {
    w->dpy = w->at.dpy; if (!(w->q = wl_display_create_queue(w->dpy))) return 0; struct wl_display *d = wl_proxy_create_wrapper(w->dpy); wl_proxy_set_queue((struct wl_proxy *)d, w->q); w->reg = wl_display_get_registry(d); wl_proxy_wrapper_destroy(d);
    wl_registry_add_listener(w->reg, &onreg, w); if (wl_display_roundtrip_queue(w->dpy, w->q) < 0 || !w->shm || wl_display_roundtrip_queue(w->dpy, w->q) < 0) return 0;
    w->sf = wl_proxy_create_wrapper(w->at.sf); wl_proxy_set_queue((struct wl_proxy *)w->sf, w->q); int fd; if (!(w->mem = memory(w->size * PICS, &fd))) return 0; struct wl_shm_pool *pool = wl_shm_create_pool(w->shm, fd, (int32_t)(w->size * PICS)); close(fd); int same = w->kind == 1 && w->bgr;
    uint32_t f = same ? w->alpha ? WL_SHM_FORMAT_ABGR8888 : WL_SHM_FORMAT_XBGR8888 : w->alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
    for (int i = 0; i < PICS; i++) { struct buf *b = &w->b[i]; b->p = w->mem + w->size * (size_t)i; b->b = wl_shm_pool_create_buffer(pool, (int32_t)(w->size * (size_t)i), (int32_t)w->w, (int32_t)w->h, (int32_t)w->w * 4, f); wl_buffer_add_listener(b->b, &onbuf, b); } if (same) w->kind = 0; wl_shm_pool_destroy(pool); return 1;
}
static int wl_show(struct window *w, const void *px, int wait) {
    struct timespec t; struct buf *b = 0; if (hear(w, 0) < 0) return -1;
    if (wait) { ahead(&t, 100000000); while (w->cb && left(&t) > 0) if (hear(w, (int)left(&t)) < 0) return -1; }      // nobody looks at a hidden window, so don't wait for long
    ahead(&t, 1000000000); for (;;) { for (int i = 0; i < PICS && !b; i++) if (!w->b[i].busy) b = &w->b[i]; if (b) break; long ms = left(&t); if (ms <= 0) return 0; if (hear(w, (int)ms) < 0) return -1; }
    copy(b->p, px, w->size, w->kind); if (w->cb) wl_callback_destroy(w->cb); w->cb = wl_surface_frame(w->sf); wl_callback_add_listener(w->cb, &onframe, w); b->busy = 1; wl_surface_attach(w->sf, b->b, 0, 0);
    if (wl_surface_get_version(w->sf) >= 4) wl_surface_damage_buffer(w->sf, 0, 0, INT32_MAX, INT32_MAX); else wl_surface_damage(w->sf, 0, 0, INT32_MAX, INT32_MAX); wl_surface_commit(w->sf); wl_display_flush(w->dpy); return wl_display_get_error(w->dpy) ? -1 : 0;
}

// ---- X11, over a connection of our own
static int x_size(xcb_connection_t *x, uint32_t win, uint32_t *w, uint32_t *h, uint8_t *depth) { xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(x, xcb_get_geometry(x, win), 0); if (!g) return 0; *w = g->width; *h = g->height; if (depth) *depth = g->depth; free(g); return 1; }
int place_size(struct place *p, uint32_t *w, uint32_t *h) { static __thread xcb_connection_t *x; static __thread char on[64]; if (x && (strcmp(on, p->name) || xcb_connection_has_error(x))) { xcb_disconnect(x); x = 0; } if (!x) { x = xcb_connect(*p->name ? p->name : 0, 0); strcpy(on, p->name); if (xcb_connection_has_error(x)) return 0; } return x_size(x, p->win, w, h, 0); }
static int x_open(struct window *w) {
    uint32_t a, b; w->x = xcb_connect(*w->at.name ? w->at.name : 0, 0); if (xcb_connection_has_error(w->x) || !x_size(w->x, w->at.win, &a, &b, &w->depth) || w->depth < 24 || w->depth > 32) return 0; w->gc = xcb_generate_id(w->x); xcb_create_gc(w->x, w->gc, w->at.win, 0, 0);
    xcb_prefetch_maximum_request_length(w->x); w->most = xcb_get_maximum_request_length(w->x) * 4; int fd; const xcb_query_extension_reply_t *e = xcb_get_extension_data(w->x, &xcb_shm_id); xcb_shm_query_version_reply_t *v = e && e->present ? xcb_shm_query_version_reply(w->x, xcb_shm_query_version(w->x), 0) : 0;
    if (v && (v->major_version > 1 || v->minor_version >= 2) && (w->mem = memory(w->size, &fd))) { w->seg = xcb_generate_id(w->x); xcb_generic_error_t *r = xcb_request_check(w->x, xcb_shm_attach_fd_checked(w->x, w->seg, fd, 0)); w->shared = !r; free(r); if (!w->shared) { munmap(w->mem, w->size); w->mem = 0; } } free(v);
    if (!w->mem && !(w->mem = mmap(0, w->size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0))) return 0; return w->mem != MAP_FAILED;
}
static int x_show(struct window *w, const void *px, int wait) {
    copy(w->mem, px, w->size, w->kind); if (wait) { struct timespec n; clock_gettime(CLOCK_MONOTONIC, &n); if (left(&w->next) > 0) clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &w->next, 0); else w->next = n; w->next.tv_nsec += 16666667; if (w->next.tv_nsec >= 1000000000) { w->next.tv_nsec -= 1000000000; w->next.tv_sec++; } }
    if (w->shared) xcb_shm_put_image(w->x, w->at.win, w->gc, (uint16_t)w->w, (uint16_t)w->h, 0, 0, (uint16_t)w->w, (uint16_t)w->h, 0, 0, w->depth, XCB_IMAGE_FORMAT_Z_PIXMAP, 0, w->seg, 0);
    else { uint32_t row = w->w * 4, k = (w->most - 64) / row; if (!k) return -1; for (uint32_t y = 0; y < w->h; y += k) { uint32_t n = w->h - y < k ? w->h - y : k; xcb_put_image(w->x, XCB_IMAGE_FORMAT_Z_PIXMAP, w->at.win, w->gc, (uint16_t)w->w, (uint16_t)n, 0, (int16_t)y, 0, w->depth, n * row, w->mem + (size_t)y * row); } }
    uint32_t a, b; if (!x_size(w->x, w->at.win, &a, &b, 0)) return -1; return a != w->w || b != w->h;      // the answer also means it's done with our memory
}

struct window *window_new(struct place *p, uint32_t w, uint32_t h, int kind, int alpha) { struct window *n = calloc(1, sizeof *n); if (!n) return 0; n->at = *p; n->w = w; n->h = h; n->kind = kind; n->alpha = alpha; n->size = (size_t)w * h * 4; if (p->sf ? wl_open(n) : x_open(n)) return n; window_drop(n); return 0; }
int window_show(struct window *w, const void *px, int wait) { return w->at.sf ? wl_show(w, px, wait) : x_show(w, px, wait); }
void window_drop(struct window *w) {
    if (!w) return; if (w->cb) wl_callback_destroy(w->cb); for (int i = 0; i < PICS; i++) if (w->b[i].b) wl_buffer_destroy(w->b[i].b); if (w->sf) wl_proxy_wrapper_destroy(w->sf); if (w->shm) wl_shm_destroy(w->shm); if (w->reg) wl_registry_destroy(w->reg); if (w->q) { wl_display_flush(w->dpy); wl_event_queue_destroy(w->q); }
    if (w->x) xcb_disconnect(w->x); if (w->mem && w->mem != MAP_FAILED) munmap(w->mem, w->at.sf ? w->size * PICS : w->size); free(w);
}
