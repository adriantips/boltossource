// "Can I pull it out now?" /sys/kernel/thunder/eject lists the sticks, and writing the name of one makes the answer yes.
#include "k.h"
#include "block.h"
int mnt_of(u64 rdev, char *path, int cap), usbdisk_off(struct bdev *w), bd_ours(struct bdev *w); long do_umount(const char *t, u32 fl);

static int stick(struct bdev *b) { return b->whole == b && b->nsec && !b->gone && !strncmp(b->name, "usb", 3) && !bd_ours(b); }        // not the one we're running from, that's sawing off the branch
static long ej_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char *b = kmalloc(4096), at[200]; int n = 0; if (!b) return -ENOMEM;
    for (int i = 0; i < g_nbdev && n < 3600; i++) {
        struct bdev *w = g_bdev[i]; if (!stick(w)) continue;
        at[0] = 0; for (int k = 0; k < g_nbdev && !at[0]; k++) if (g_bdev[k]->whole == w && !g_bdev[k]->gone) mnt_of(g_bdev[k]->rdev, at, 200);
        n += snprintf(b + n, 4096 - (u64)n, "%s=%s|%lu%s%s\n", w->name, w->d->model, w->nsec * 512, at[0] ? "|" : "", at);
    }
    long r = *pos >= (u64)n ? 0 : uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; kfree(b); return r;
}
static long ej_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[24] = { 0 }, at[200]; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = MIN(u->left, 23ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; for (char *p = b; *p; p++) if (*p == '\n') *p = 0;
    struct bdev *w = 0; for (int i = 0; i < g_nbdev; i++) if (!strcmp(g_bdev[i]->name, b) && stick(g_bdev[i])) w = g_bdev[i];
    if (!w) return -ENODEV;
    for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == w && !g_bdev[i]->gone) for (int k = 0; k < 8 && mnt_of(g_bdev[i]->rdev, at, 200); k++) { long r = do_umount(at, 0); if (r) return r; }
    for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->whole == w && !g_bdev[i]->gone) { if (g_bdev[i]->excl) return -EBUSY; long r = cache_flush(g_bdev[i]->in); if (r < 0) return r; }
    if (usbdisk_off(w)) return -EIO;
    kprintf("[usb] %s can come out\n", b); return (long)n;
}
const struct fops eject_fops = { .read = ej_rd, .write = ej_wr };
