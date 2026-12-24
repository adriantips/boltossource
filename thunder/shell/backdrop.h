#include <math.h>
// A picture big enough to fill W by H. Phones save theirs lying down with a note on it: this side up
static inline GdkPixbuf *cover(const char *f, int W, int H) {
    int w, h; if (!gdk_pixbuf_get_file_info(f, &w, &h) || w < 1 || h < 1) return NULL; GdkPixbuf *p = NULL, *o; for (int side = 0; side < 2; side++) {
        double k = side ? MAX((double)W / h, (double)H / w) : MAX((double)W / w, (double)H / h); g_clear_object(&p); if (!(p = gdk_pixbuf_new_from_file_at_scale(f, (int)ceil(w * k), (int)ceil(h * k), FALSE, NULL))) return NULL; const char *n = gdk_pixbuf_get_option(p, "orientation"); if (!n || atoi(n) < 5) break;
    }
    o = gdk_pixbuf_apply_embedded_orientation(p); g_object_unref(p); return o;
}
// A wallpaper with something written on it. A bright picture gets dark words, a dark one bright ones, and both step back a little.
static inline cairo_surface_t *backdrop(const char *file, int W, int H, int *bright) {
    cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H); cairo_t *c = cairo_create(o); cairo_set_source_rgb(c, .086, .094, .11); cairo_paint(c); cairo_destroy(c); GdkPixbuf *p = cover(file, W, H); *bright = 0; if (!p) return o;
    cairo_surface_flush(o); int pw = gdk_pixbuf_get_width(p), ph = gdk_pixbuf_get_height(p), ch = gdk_pixbuf_get_n_channels(p), rs = gdk_pixbuf_get_rowstride(p), st = cairo_image_surface_get_stride(o), dx = MAX(pw - W, 0) / 2, dy = MAX(ph - H, 0) / 2; const guint8 *s = gdk_pixbuf_read_pixels(p); guint8 *d = cairo_image_surface_get_data(o);
    long sum = 0, n = 0; for (int y = H / 4; y < H * 3 / 4 && y + dy < ph; y += 7) for (int x = W / 4; x < W * 3 / 4 && x + dx < pw; x += 7) { const guint8 *q = s + (y + dy) * rs + (x + dx) * ch; sum += q[0] * 3 + q[1] * 6 + q[2]; n++; }
    *bright = n && sum / n > 1300; int m = 130, to[3] = { *bright ? 245 : 22, *bright ? 245 : 24, *bright ? 243 : 29 };
    for (int y = 0; y < H && y + dy < ph; y++) for (int x = 0; x < W && x + dx < pw; x++) { const guint8 *q = s + (y + dy) * rs + (x + dx) * ch; guint32 v = 0; for (int i = 0; i < 3; i++) v = v << 8 | (guint32)((q[i] * m + to[i] * (256 - m)) >> 8); ((guint32 *)(void *)(d + y * st))[x] = v; }
    cairo_surface_mark_dirty(o); g_object_unref(p); return o;
}
