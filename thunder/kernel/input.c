// Keyboards and mice as /dev/input/event*, the way libinput wants them.
#include "k.h"
#include "keyboard.h"
#include "mouse.h"
#include "xhci.h"

// One device in /sys, /run/udev and /dev. Programs find hardware by walking these.
void sys_dev(const char *path, const char *sub, const char *name, u64 rdev, const char *node, const char *db) {
    char p[160], t[200];
    snprintf(p, 160, "%s/uevent", path);
    if (rdev) { snprintf(t, 200, "MAJOR=%lu\nMINOR=%lu\nDEVNAME=%s\n", rdev >> 8, rdev & 255, node); sys_add(p, t); snprintf(p, 160, "%s/dev", path); snprintf(t, 200, "%lu:%lu\n", rdev >> 8, rdev & 255); sys_add(p, t); snprintf(p, 160, "/sys/dev/char/%lu:%lu", rdev >> 8, rdev & 255); sys_link(p, path); }
    else sys_add(p, "\n");
    snprintf(p, 160, "%s/subsystem", path); snprintf(t, 200, "/sys/class/%s", sub); sys_link(p, t);
    snprintf(p, 160, "/sys/class/%s/%s", sub, name); sys_link(p, path);
    if (rdev) snprintf(p, 160, "/run/udev/data/c%lu:%lu", rdev >> 8, rdev & 255); else snprintf(p, 160, "/run/udev/data/+%s:%s", sub, name);
    snprintf(t, 200, "I:1\n%sQ:seat\nG:seat\n", db); sys_add(p, t);
}

struct iev { u64 sec, usec; u16 type, code; i32 val; };
struct idev { const char *name; u16 bus, ven, pro; u64 bits[8], keys[12]; struct inf *open; struct inf *grab; int amax; u64 down[12]; i32 ax, ay; };
struct inf { struct idev *d; struct inf *next; struct iev q[256]; u32 h, t; struct waitq w; int clk, dead; };
static struct idev dv[3] = { { .name = "Thunder Keyboard", .bus = 0x11, .ven = 1, .pro = 1 }, { .name = "Thunder Mouse", .bus = 0x11, .ven = 2, .pro = 1 }, { .name = "Thunder Tablet", .bus = 3, .ven = 0x627, .pro = 1, .amax = 32767 } };
#define KB (&dv[0])
#define MS (&dv[1])
#define TBL (&dv[2])
static void emit(struct idev *d, u16 ty, u16 co, i32 v) {
    if (ty == 1) { if (v) d->down[co / 64] |= 1ull << (co & 63); else d->down[co / 64] &= ~(1ull << (co & 63)); }
    u64 a = now_ns(), b = wall_ns();
    for (struct inf *f = d->open; f; f = f->next) {
        if (d->grab && d->grab != f) continue;
        u64 n = f->clk == 1 || f->clk == 7 ? a : b;
        if (f->h - f->t >= 255) { f->t = f->h; f->q[f->h++ & 255] = (struct iev){ n / 1000000000, n / 1000 % 1000000, 0, 3, 0 }; }
        f->q[f->h++ & 255] = (struct iev){ n / 1000000000, n / 1000 % 1000000, ty, co, v };
        if (!ty) wq_wake(&f->w, POLLIN);
    }
}
static const u8 ext[128] = { [0x1C] = 96, [0x1D] = 97, [0x35] = 98, [0x37] = 99, [0x45] = 119, [0x38] = 100, [0x47] = 102, [0x48] = 103, [0x49] = 104, [0x4B] = 105, [0x4D] = 106, [0x4F] = 107, [0x50] = 108, [0x51] = 109, [0x52] = 110, [0x53] = 111, [0x5B] = 125, [0x5C] = 126, [0x5D] = 127, [0x20] = 113, [0x2E] = 114, [0x30] = 115, [0x22] = 164, [0x19] = 163, [0x10] = 165, [0x24] = 166, [0x5E] = 116, [0x5F] = 142, [0x63] = 143, [0x32] = 172, [0x65] = 217, [0x6A] = 158, [0x69] = 159, [0x67] = 173 };
// Before there's a desktop, keys go to the text console.
static void con_key(int sc, int up, int e) {
    extern void con_input(u8); static int sh, ct;
    static const char lo[] = "\0\0331234567890-=\177\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ", hi[] = "\0\033!@#$%^&*()_+\177\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    if (sc == 0x2A || sc == 0x36) { sh = !up; return; }
    if (sc == 0x1D) { ct = !up; return; }
    if (up) return;
    if (e) { const char *s = sc == 0x48 ? "\033[A" : sc == 0x50 ? "\033[B" : sc == 0x4D ? "\033[C" : sc == 0x4B ? "\033[D" : ""; while (*s) con_input((u8)*s++); return; }
    if (sc >= (int)sizeof lo - 1) return;
    u8 c = (u8)(sh ? hi[sc] : lo[sc]); if (!c) return;
    if (ct && c >= '@') c &= 31;
    con_input(c);
}
// The drivers add everything up into one pointer. They only ask where it is when they're about to put it somewhere exact, so that's how to tell a tablet from a mouse.
static int asked, anew, ax, ay, adx, ady;
int th_mouse_x(void) { asked = 1; return mouse_x(); }
static int ml; static void mlock(void) { while (__atomic_exchange_n(&ml, 1, __ATOMIC_ACQUIRE)) cpu_pause(); } static void munlock(void) { __atomic_store_n(&ml, 0, __ATOMIC_RELEASE); }      // a disk read can deliver a mouse move without the big lock
void th_mouse_inject(int dx, int dy, u8 b, int w) { mlock(); if (asked) { asked = 0; anew = 1; ax = mouse_x() + dx; ay = mouse_y() + dy; adx += dx; ady += dy; } mouse_inject(dx, dy, b, w); munlock(); }
static int g_input_up;
void input_poll(void) {
    int k;
    if (!g_input_up) return;
    while ((k = kbd_raw_get()) >= 0) {
        int sc = k & 0x7F, rel = k >> 8 & 1, e = k >> 9 & 1, co = e ? ext[sc] : sc;
        if (!KB->open) { con_key(sc, rel, e); continue; }
        if (!co) continue;
        int was = KB->down[co / 64] >> (co & 63) & 1;
        if (rel && !was) continue;
        emit(KB, 4, 4, co); emit(KB, 1, (u16)co, rel ? 0 : was ? 2 : 1); emit(KB, 0, 0, 0);
    }
    mlock(); if (!mouse_poll_event()) { munlock(); return; }
    int dx, dy, w = mouse_wheel(); mouse_take_delta(&dx, &dy); u8 b = mouse_buttons();
    dx -= adx; dy -= ady; adx = ady = 0; int isabs = anew, nx = ax, ny = ay; anew = 0; munlock();      // the rest really was somebody pushing a mouse
    static u8 held[2]; struct idev *d = isabs ? TBL : MS; int a = isabs, nt = 0, nm = 0;
    if (isabs) { if (nx != TBL->ax) { TBL->ax = nx; emit(TBL, 3, 0, nx); nt = 1; } if (ny != TBL->ay) { TBL->ay = ny; emit(TBL, 3, 1, ny); nt = 1; } }
    if (dx) emit(MS, 2, 0, dx), nm = 1;
    if (dy) emit(MS, 2, 1, dy), nm = 1;
    for (int i = 0; i < 3; i++) {
        u8 m = (u8)(1 << i), was = (held[0] | held[1]) & m;
        if (b & m && !was) { held[a] |= m; emit(d, 1, (u16)(0x110 + i), 1); a ? (nt = 1) : (nm = 1); }
        if (!(b & m) && was) for (int k = 0; k < 2; k++) if (held[k] & m) { held[k] &= (u8)~m; emit(k ? TBL : MS, 1, (u16)(0x110 + i), 0); k ? (nt = 1) : (nm = 1); }      // let go where it was pressed
    }
    if (w) { emit(d, 2, 8, -w); emit(d, 2, 11, -w * 120); a ? (nt = 1) : (nm = 1); }
    if (nt) emit(TBL, 0, 0, 0);
    if (nm) emit(MS, 0, 0, 0);
}

static int e_open(struct file *f) { struct inf *x = kzalloc(sizeof *x); x->d = f->priv; x->next = x->d->open; x->d->open = x; f->priv = x; return 0; }
static struct inf *EF(struct file *f) { if ((struct idev *)f->priv >= dv && (struct idev *)f->priv < dv + 3) e_open(f); return f->priv; }
static long e_rd(struct file *f, struct uio *u, u64 *p) { struct inf *x = EF(f); (void)p; long d = 0; if (x->dead) return -ENODEV; if (u->left < 24) return -EINVAL; while (x->h == x->t) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&x->w, FOREVER); if (r) return r; if (x->dead) return -ENODEV; } while (x->t != x->h && u->left >= 24) { if (uio_put(u, &x->q[x->t & 255], 24) != 24) return d ? d : -EFAULT; x->t++; d += 24; } return d; }
static long e_wr(struct file *f, struct uio *u, u64 *p) { (void)f; (void)p; return (long)u->left; }
static u32 e_poll(struct file *f, struct waitq **q) { struct inf *x = EF(f); q[0] = &x->w; return x->dead ? POLLHUP | POLLERR : x->h != x->t ? POLLIN : 0; }
static void e_close(struct file *f) { struct inf *x = EF(f); if (x->d->grab == x) x->d->grab = 0; struct inf **q = &x->d->open; while (*q && *q != x) q = &(*q)->next; if (*q) *q = x->next; kfree(x); }
static long outn(u64 a, const void *b, u64 have, u32 len) { u8 z[96] = { 0 }; memcpy(z, b, MIN(have, 96ull)); u64 n = MIN((u64)len, MIN(have, 96ull)); return copy_out(a, z, n) ? -EFAULT : (long)n; }
static long e_ioctl(struct file *f, u32 c, u64 a) {
    struct inf *x = EF(f); struct idev *d = x->d; u32 nr = c & 0xFF, len = c >> 16 & 0x3FFF; static const u64 z[12];
    if ((c >> 8 & 0xFF) != 'E') return -ENOTTY;
    if (x->dead) return -ENODEV;
    if (nr == 1) { u32 v = 0x10001; return PUT(a, v); }
    if (nr == 2) { u16 v[4] = { d->bus, d->ven, d->pro, 1 }; return copy_out(a, v, 8); }
    if (nr == 3 && len == 8) { u32 v[2] = { 250, 33 }; return c >> 30 & 1 ? 0 : copy_out(a, v, 8); }
    if (nr == 6) return outn(a, d->name, strlen(d->name) + 1, len);
    if (nr == 7) { char b[24]; snprintf(b, 24, "thunder/input%d", (int)(d - dv)); return outn(a, b, strlen(b) + 1, len); }
    if (nr == 8) return -ENOENT;
    if (nr == 9) { u64 v = d == TBL ? 2 : 0; return outn(a, &v, 8, len); }
    if (nr == 0x18) return outn(a, d->down, 96, len);
    if (nr >= 0x19 && nr <= 0x1B) return outn(a, z, 8, len);
    if (nr >= 0x20 && nr < 0x40) { u32 t = nr - 0x20; return t == 0 ? outn(a, &d->bits[0], 8, len) : t == 1 ? outn(a, d->keys, 96, len) : t < 8 ? outn(a, &d->bits[t], 8, len) : outn(a, z, 8, len); }
    if (nr >= 0x40 && nr < 0x80) { i32 v[6] = { nr == 0x40 ? d->ax : d->ay, 0, d->amax, 0, 0, 0 }; if (!d->amax || nr > 0x41) return -EINVAL; return copy_out(a, v, 24); }
    if (nr == 0x90) { if (a) { if (d->grab && d->grab != x) return -EBUSY; d->grab = x; } else if (d->grab == x) d->grab = 0; return 0; }
    if (nr == 0x91) { x->dead = 1; wq_wake(&x->w, POLLHUP); return 0; }
    if (nr == 0xA0) { int v; if (GET(v, a)) return -EFAULT; x->clk = v; return 0; }
    return -EINVAL;
}
static const struct fops ev_f = { .read = e_rd, .write = e_wr, .poll = e_poll, .ioctl = e_ioctl, .close = e_close };
void input_opened(struct file *f) { if (f->op == &ev_f) EF(f); }
static void caps(const char *p, const char *n, const u64 *b, int w) { char q[128], t[256]; int o = 0; snprintf(q, 128, "%s/capabilities/%s", p, n); while (w > 1 && !b[w - 1]) w--; while (w--) o += snprintf(t + o, (u64)(256 - o), "%lx%s", b[w], w ? " " : "\n"); sys_add(q, t); }
void input_init(void) {
    KB->bits[0] = 1 | 1 << 1 | 1 << 4 | 1 << 20; KB->bits[4] = 1 << 4; for (int i = 1; i < 128; i++) if (i <= 88 || i >= 96) KB->keys[i / 64] |= 1ull << (i & 63);
    for (int i = 0; i < 128; i++) if (ext[i]) KB->keys[ext[i] / 64] |= 1ull << (ext[i] & 63);
    MS->bits[0] = 1 | 1 << 1 | 1 << 2; MS->bits[2] = 3 | 1 << 8 | 1 << 11; MS->keys[0x110 / 64] = 7ull << (0x110 & 63);
    TBL->bits[0] = 1 | 1 << 1 | 1 << 2 | 1 << 3; TBL->bits[2] = 1 << 8 | 1 << 11; TBL->bits[3] = 3; TBL->keys[0x110 / 64] = 7ull << (0x110 & 63);
    for (int i = 0; i < 3; i++) {
        char p[96], q[128], n[16], t[64], nd[24]; struct idev *d = &dv[i];
        snprintf(p, 96, "/sys/devices/virtual/input/input%d", i); snprintf(q, 128, "%s/name", p); snprintf(t, 64, "%s\n", d->name); sys_add(q, t);
        static const char *const idn[4] = { "bustype", "vendor", "product", "version" }; u16 iv[4] = { d->bus, d->ven, d->pro, 1 }; for (int k = 0; k < 4; k++) { snprintf(q, 128, "%s/id/%s", p, idn[k]); snprintf(t, 64, "%04x\n", iv[k]); sys_add(q, t); }
        caps(p, "ev", &d->bits[0], 1); caps(p, "key", d->keys, 12); caps(p, "rel", &d->bits[2], 1); caps(p, "abs", &d->bits[3], 1); snprintf(q, 128, "%s/properties", p); sys_add(q, i == 2 ? "2\n" : "0\n");
        const char *db = i == 0 ? "E:ID_INPUT=1\nE:ID_INPUT_KEY=1\nE:ID_INPUT_KEYBOARD=1\n" : "E:ID_INPUT=1\nE:ID_INPUT_MOUSE=1\n";
        snprintf(n, 16, "input%d", i); sys_dev(p, "input", n, 0, 0, db);
        snprintf(q, 128, "%s/event%d", p, i); snprintf(n, 16, "event%d", i); snprintf(nd, 24, "input/event%d", i); sys_dev(q, "input", n, MKDEV(13, 64 + i), nd, db);
        char r[128]; snprintf(r, 128, "%s/device", q); sys_link(r, p);
        snprintf(q, 128, "/dev/%s", nd); dev_add(q, S_IFCHR | 0660, MKDEV(13, 64 + i), &ev_f, d);
    }
    kbd_raw_enable(1); g_input_up = 1;
}
