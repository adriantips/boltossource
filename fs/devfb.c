// '#f': the screen as files. Bound after /dev at boot, so they show up there.
//   fbctl       "1920 1080 32 x8r8g8b8"
//   fb          raw pixels, 4 bytes each, row after row; writes land on screen
//   screen.png  a PNG of whatever is showing right now
#include <stdint.h>
#include "ns.h"
#include "vfs.h"
#include "framebuffer.h"
#include "png_enc.h"
#include "kheap.h"
#include "string.h"
#include <stdio.h>

enum { FB_CTL = 1, FB_RAW, FB_PNG };

static ns_tree *g_tree;
static const fs_srv fbsrv;

static void set_bytes(fs_node *n, uint8_t *d, uint32_t len) {
    if (n->data) kfree(n->data);
    n->data = d; n->size = len; n->cap = len;
}

static int fb_load(fs_node *n) {
    int k = (int)(uintptr_t)n->aux;
    if (k == FB_CTL) {
        char t[64];
        snprintf(t, sizeof t, "%u %u 32 x8r8g8b8\n", fb_present() ? fb_width() : 0,
                 fb_present() ? fb_height() : 0);
        uint8_t *d = (uint8_t *)kmalloc(strlen(t) + 1);
        if (d) { memcpy(d, t, strlen(t)); set_bytes(n, d, (uint32_t)strlen(t)); }
        return 0;
    }
    if (!fb_present()) { set_bytes(n, 0, 0); return 0; }
    uint32_t w = fb_width(), h = fb_height();
    uint32_t *px = (uint32_t *)kmalloc((uint64_t)w * h * 4);
    if (!px) return -1;
    fb_capture(px);
    if (k == FB_RAW) { set_bytes(n, (uint8_t *)px, w * h * 4); return 0; }
    uint8_t *png = 0; uint32_t len = 0;
    int rc = png_encode(px, (int)w, (int)h, &png, &len);
    kfree(px);
    if (rc || !png) return -1;
    set_bytes(n, png, len);
    return 0;
}

static void paint(const uint8_t *px, uint64_t off, uint64_t len) {
    uint32_t w = fb_width(), h = fb_height();
    uint64_t first = off / 4, last = (off + len + 3) / 4;
    for (uint64_t i = first; i < last && i < (uint64_t)w * h; i++)
        fb_pixel((uint32_t)(i % w), (uint32_t)(i / w), ((const uint32_t *)px)[i]);
}

static int fb_store(fs_node *n) {
    if ((int)(uintptr_t)n->aux != FB_RAW || !fb_present()) return -1;
    paint(n->data, 0, n->size);
    return 0;
}

typedef struct { int kind; uint8_t *snap; uint64_t len; } fbfile;

static int64_t ff_read(file *f, void *buf, uint64_t len) {
    fbfile *ff = (fbfile *)f->priv;
    if (f->pos >= ff->len) return 0;
    uint64_t n = ff->len - f->pos < len ? ff->len - f->pos : len;
    memcpy(buf, ff->snap + f->pos, n);
    f->pos += n;
    return (int64_t)n;
}

static int64_t ff_write(file *f, const void *buf, uint64_t len) {
    fbfile *ff = (fbfile *)f->priv;
    if (ff->kind != FB_RAW || f->pos >= ff->len) return -1;
    if (len > ff->len - f->pos) len = ff->len - f->pos;
    memcpy(ff->snap + f->pos, buf, len);
    paint(ff->snap, f->pos, len);
    f->pos += len;
    return (int64_t)len;
}

static int64_t ff_seek(file *f, int64_t off, int whence) {
    fbfile *ff = (fbfile *)f->priv;
    int64_t base = whence == SEEK_CUR ? (int64_t)f->pos : whence == SEEK_END ? (int64_t)ff->len : 0;
    if (base + off < 0) return -1;
    f->pos = (uint64_t)(base + off);
    return (int64_t)f->pos;
}

static void ff_close(file *f) {
    fbfile *ff = (fbfile *)f->priv;
    kfree(ff->snap);
    kfree(ff);
}

static const file_ops ff_ops = { ff_read, ff_write, ff_seek, ff_close };

// An open file reads a snapshot taken at open, so a slow reader sees one frame.
static file *fb_open(fs_node *n, int flags) {
    if (!n->aux) return 0;
    fbfile *ff = (fbfile *)kmalloc(sizeof(fbfile));
    file *f = (file *)kmalloc(sizeof(file));
    if (!ff || !f) { kfree(ff); kfree(f); return 0; }
    ff->kind = (int)(uintptr_t)n->aux;
    fb_load(n);
    ff->snap = n->data; ff->len = n->size;
    n->data = 0; n->size = n->cap = 0;
    f->ops = &ff_ops; f->priv = ff; f->pos = 0; f->flags = flags;
    return f;
}

static const fs_srv fbsrv = { "#f", 0, fb_load, fb_store, 0, 0, fb_open, 0 };

ns_tree *devfb_tree(void) {
    if (g_tree) return g_tree;
    fs_node *r = fs_new_child(0, "fb", 1);
    if (!r) return 0;
    r->srv = &fbsrv;
    const char *names[] = { "fbctl", "fb", "screen.png" };
    for (int i = 0; i < 3; i++) {
        fs_node *n = fs_new_child(r, names[i], 0);
        if (n) n->aux = (void *)(uintptr_t)(i + 1);
    }
    g_tree = ns_tree_new(r, "#f");
    return g_tree;
}
