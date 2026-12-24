// The lock screen. The compositor hides everything else until this says the word, and goes on hiding it if this falls over.
// No toolkit, just cairo and a few pages of memory, so it's there before you've let go of the key.
#define _GNU_SOURCE
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <langinfo.h>
#include <libintl.h>
#include <locale.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <pwd.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon-compose.h>
#include "backdrop.h"
#define _(s) gettext(s)

// ---- ext-session-lock-v1, by hand. It's three small things
extern const struct wl_interface wl_surface_interface, wl_output_interface; static const struct wl_interface lock_if, face_if;
static const struct wl_interface *ty[] = { NULL, NULL, NULL, &lock_if, &face_if, &wl_surface_interface, &wl_output_interface };
static const struct wl_message mgr_r[] = { { "destroy", "", ty }, { "lock", "n", ty + 3 } }, lock_r[] = { { "destroy", "", ty }, { "get_lock_surface", "noo", ty + 4 }, { "unlock_and_destroy", "", ty } }, lock_e[] = { { "locked", "", ty }, { "finished", "", ty } },
    face_r[] = { { "destroy", "", ty }, { "ack_configure", "u", ty } }, face_e[] = { { "configure", "uuu", ty } };
static const struct wl_interface mgr_if = { "ext_session_lock_manager_v1", 1, 2, mgr_r, 0, NULL }, lock_if = { "ext_session_lock_v1", 1, 3, lock_r, 2, lock_e }, face_if = { "ext_session_lock_surface_v1", 1, 2, face_r, 1, face_e };

struct buf { struct wl_buffer *b; cairo_surface_t *c; void *p; size_t n; int busy, all; };
struct out { struct out *next; uint32_t name; struct wl_output *o; struct wl_surface *s; struct wl_proxy *face; int w, h, k, dirty, bw, bh, bk; cairo_surface_t *bg; struct buf b[2]; };
static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct wl_seat *seat; static struct wl_pointer *mouse; static struct wl_proxy *mgr, *lock; static struct out *outs;
static struct xkb_context *xc; static struct xkb_keymap *map; static struct xkb_state *xs; static struct xkb_compose_state *cs;
static char pw[256], name[128], wall[512], user[64]; static int two, len, wrong, checking, bare, gone, bright, lightmode, h24 = 1, darkmin = 10, night, caps; static double ac[3] = { .949, .714, .235 }; static const char *say = "";
static long long touched, rep, until; static pid_t kid; static int kidfd = -1;
static long long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
#define BOXW 420
#define BOXH 420

// ---- pictures
static void sheet(struct out *o) { if (o->bg && o->bw == o->w && o->bh == o->h && o->bk == o->k) return; if (o->bg) cairo_surface_destroy(o->bg); o->bw = o->w; o->bh = o->h; o->bk = o->k; o->bg = backdrop(wall, o->w * o->k, o->h * o->k, &bright); }
static void ink(cairo_t *c, int dim) { if (bright) dim ? cairo_set_source_rgb(c, .33, .36, .42) : cairo_set_source_rgb(c, .118, .13, .153); else dim ? cairo_set_source_rgb(c, .66, .69, .75) : cairo_set_source_rgb(c, .894, .906, .925); }
static double words(cairo_t *c, const char *font, const char *s, double x, double y) { PangoLayout *l = pango_cairo_create_layout(c); PangoFontDescription *f = pango_font_description_from_string(font); pango_layout_set_font_description(l, f); pango_layout_set_text(l, s, -1); int w, h; pango_layout_get_pixel_size(l, &w, &h); cairo_move_to(c, x < 0 ? -x - w / 2. : x, y); pango_cairo_show_layout(c, l); pango_font_description_free(f); g_object_unref(l); return y + h; }
// with two keyboards it had better say which one is typing
static uint32_t held[4]; static const char *keys(void) { if (!map || xkb_keymap_num_layouts(map) < 2) return ""; const char *n = xkb_keymap_layout_get_name(map, (held[3] + (uint32_t)two) % xkb_keymap_num_layouts(map)); return n ? _(n) : ""; }
static void freed(void *d, struct wl_buffer *b) { (void)b; ((struct buf *)d)->busy = 0; }
static const struct wl_buffer_listener bl = { freed };
static void drop(struct buf *b) { if (!b->b) return; wl_buffer_destroy(b->b); cairo_surface_destroy(b->c); munmap(b->p, b->n); memset(b, 0, sizeof *b); }
static struct buf *page(struct out *o) {
    int W = o->w * o->k, H = o->h * o->k;
    for (int i = 0; i < 2; i++) {
        struct buf *b = &o->b[i]; if (b->busy) continue; if (b->b && (cairo_image_surface_get_width(b->c) != W || cairo_image_surface_get_height(b->c) != H)) drop(b);
        if (!b->b) { b->n = (size_t)W * 4 * (size_t)H; int f = memfd_create("lock", MFD_CLOEXEC); if (f < 0 || ftruncate(f, (off_t)b->n)) return NULL; b->p = mmap(0, b->n, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); struct wl_shm_pool *p = wl_shm_create_pool(shm, f, (int)b->n); b->b = wl_shm_pool_create_buffer(p, 0, W, H, W * 4, WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(p); close(f); wl_buffer_add_listener(b->b, &bl, b); b->c = cairo_image_surface_create_for_data(b->p, CAIRO_FORMAT_RGB24, W, H, W * 4); b->all = 1; }
        return b;
    }
    return NULL;
}
static void paint(struct out *o) {
    if (!o->w || !o->face) return; struct buf *b = page(o); if (!b) { o->dirty = 1; return; } o->dirty = 0; cairo_t *c = cairo_create(b->c); double x = (o->w - BOXW) / 2., y = (o->h - BOXH) / 2., m = o->w / 2.; char s[128]; time_t t = time(0); struct tm *l = localtime(&t);
    static int wasnight; int all = b->all || night || wasnight; if (all) { x = y = 0; } b->all = night; if (o == outs && !night) wasnight = 0; if (night) wasnight = 1;
    if (night) { cairo_set_source_rgb(c, 0, 0, 0); cairo_paint(c); }
    else {
        sheet(o); cairo_save(c); if (!all) { cairo_rectangle(c, floor(x) * o->k, floor(y) * o->k, BOXW * o->k, BOXH * o->k); cairo_clip(c); } cairo_set_source_surface(c, o->bg, 0, 0); cairo_paint(c); cairo_restore(c); cairo_scale(c, o->k, o->k); y = (o->h - BOXH) / 2. + 30;
        strftime(s, sizeof s, h24 ? "%H:%M" : "%-I:%M", l); ink(c, 0); y = words(c, "Inter Semi-Bold 44", s, -m, y); strftime(s, sizeof s, _("%A %-d %B"), l); ink(c, 1); y = words(c, "Inter 12", s, -m, y + 2) + 46;
        ink(c, 0); y = words(c, "Inter Medium 12", name, -m, y) + 12; if (bare) { ink(c, 1); words(c, "Inter 10.5", _("Press any key"), -m, y + 9); goto put; } double bx = m - 140, r = 5, w = 280, h = 36; cairo_new_path(c); for (int i = 0; i < 4; i++) cairo_arc(c, i == 0 || i == 3 ? bx + r + .5 : bx + w - r - .5, i < 2 ? y + r + .5 : y + h - r - .5, r, G_PI * (i + 2) / 2, G_PI * (i + 3) / 2); cairo_close_path(c);
        if (bright) cairo_set_source_rgb(c, 1, 1, 1); else cairo_set_source_rgb(c, .114, .125, .149); cairo_fill_preserve(c); cairo_set_source_rgb(c, ac[0], ac[1], ac[2]); cairo_set_line_width(c, 1); cairo_stroke(c);
        int n = (int)g_utf8_strlen(pw, len), fit = MIN(n, 18); cairo_push_group(c); ink(c, 0); for (int i = 0; i < fit; i++) { cairo_arc(c, bx + 17 + i * 14, y + h / 2, 4, 0, 2 * G_PI); cairo_fill(c); } if (!checking) { cairo_rectangle(c, bx + 11 + fit * 14, y + 10, 1, h - 20); cairo_fill(c); } cairo_pop_group_to_source(c); cairo_paint_with_alpha(c, checking ? .5 : 1);
        if (!n && !checking) { ink(c, 1); words(c, "Inter 10.5", _("Password"), bx + 18, y + 9); }
        const char *q = *say ? say : caps ? _("Caps Lock is on") : keys(); if (*q) { if (*say) cairo_set_source_rgb(c, bright ? .7 : .898, bright ? .25 : .404, bright ? .22 : .373); else ink(c, 1); words(c, "Inter 10.5", q, -m, y + h + 12); }
    }
put:
    cairo_destroy(c); cairo_surface_flush(b->c); wl_surface_set_buffer_scale(o->s, o->k); wl_surface_attach(o->s, b->b, 0, 0); if (all) wl_surface_damage_buffer(o->s, 0, 0, INT32_MAX, INT32_MAX); else wl_surface_damage_buffer(o->s, (int)floor(x) * o->k, (int)floor((o->h - BOXH) / 2.) * o->k, BOXW * o->k, BOXH * o->k); b->busy = 1; wl_surface_commit(o->s);
}
static void again(void) { for (struct out *o = outs; o; o = o->next) paint(o); }

// ---- displays
static void shaped(void *d, struct wl_proxy *f, uint32_t serial, uint32_t w, uint32_t h) { struct out *o = d; wl_proxy_marshal_flags(f, 1, NULL, 1, 0, serial); o->w = (int)w; o->h = (int)h; paint(o); }
static void (*const face_l[])(void) = { (void (*)(void))shaped };
static void geo(void *d, struct wl_output *o, int32_t a, int32_t b, int32_t c, int32_t e, int32_t f, const char *g, const char *h, int32_t i) { (void)d; (void)o; (void)a; (void)b; (void)c; (void)e; (void)f; (void)g; (void)h; (void)i; }
static void mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void done(void *d, struct wl_output *o) { (void)o; paint(d); }
static void scale(void *d, struct wl_output *o, int32_t k) { (void)o; ((struct out *)d)->k = k; }
static const struct wl_output_listener ol = { .geometry = geo, .mode = mode, .done = done, .scale = scale };
static void hideall(struct out *o) { if (!lock || o->s) return; o->s = wl_compositor_create_surface(comp); o->face = wl_proxy_marshal_flags(lock, 1, &face_if, 1, 0, NULL, o->s, o->o); wl_proxy_add_listener(o->face, (void (**)(void))(uintptr_t)face_l, o); }

// ---- the password. A program that may read the list of passwords says yes or no, it's the one sudo asks too
static void check(void) {
    if (checking || ms() < until) return; int in[2], out[2]; if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC)) return; say = "";
    if (!(kid = fork())) { dup2(in[0], 0); dup2(out[1], 3); execl("/usr/sbin/unix_chkpwd", "unix_chkpwd", user, "nullok", (char *)0); _exit(1); }
    (void)!write(in[1], pw, (size_t)len + 1); close(in[0]); close(in[1]); close(out[1]); kidfd = out[0]; checking = 1; again();
}
static void checked(void) {
    int st = 1; waitpid(kid, &st, 0); close(kidfd); kidfd = -1; checking = 0; int p[2];
    if (!st) {
        // The saved sign-ins open with the same password, if they aren't open yet
        if (!pipe2(p, O_CLOEXEC)) { if (!fork()) { if (fork()) _exit(0); dup2(p[0], 0); int n = open("/dev/null", O_WRONLY); dup2(n, 1); dup2(n, 2); execlp("thunder-secrets", "thunder-secrets", "open", (char *)0); _exit(1); } (void)!write(p[1], pw, (size_t)len + 1); close(p[0]); close(p[1]); wait(0); }
        gone = 1;
    } else { say = _("That password isn't right"); until = ms() + (++wrong < 3 ? 700 : MIN(wrong, 10) * 1000); }
    explicit_bzero(pw, sizeof pw); len = 0; again();
}
static void rub(void) { while (len && (pw[--len] & 0xC0) == 0x80) pw[len] = 0; pw[len] = 0; again(); }
static void wake(void) { touched = ms(); if (night) { night = 0; again(); } }

// ---- the keyboard
static void keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd, uint32_t n) {
    (void)d; (void)k; char *s = f == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 ? mmap(0, n, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED; close(fd); if (s == MAP_FAILED) return;
    struct xkb_keymap *m = xkb_keymap_new_from_string(xc, s, XKB_KEYMAP_FORMAT_TEXT_V1, 0); munmap(s, n); if (!m) return; xkb_state_unref(xs); xkb_keymap_unref(map); map = m; xs = xkb_state_new(m);
}
static void in(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f, struct wl_array *a) { (void)d; (void)k; (void)s; (void)f; (void)a; }
static void left(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f) { (void)d; (void)k; (void)s; (void)f; rep = 0; }
static void key(void *d, struct wl_keyboard *kb, uint32_t s, uint32_t t, uint32_t c, uint32_t st) {
    (void)d; (void)kb; (void)s; (void)t; if (!xs) return; rep = 0; if (st != WL_KEYBOARD_KEY_STATE_PRESSED) return; if (bare) { gone = 1; return; } if (night) { wake(); return; } wake(); if (checking) return;       // the key that wakes it up isn't part of the password
    xkb_keysym_t y = xkb_state_key_get_one_sym(xs, c + 8); char u[16] = ""; int ctrl = xkb_state_mod_name_is_active(xs, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
    if (xkb_state_mod_name_is_active(xs, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) { if (y == XKB_KEY_space) { two = !two; xkb_state_update_mask(xs, held[0], held[1], held[2], 0, 0, held[3] + (uint32_t)two); again(); } return; }
    if (y == XKB_KEY_Return || y == XKB_KEY_KP_Enter) { check(); return; } if (y == XKB_KEY_BackSpace && !ctrl) { rub(); rep = ms() + 450; return; }
    if (y == XKB_KEY_Escape || (ctrl && (y == XKB_KEY_u || y == XKB_KEY_BackSpace || y == XKB_KEY_a))) { explicit_bzero(pw, sizeof pw); len = 0; say = ""; again(); return; } if (ctrl) return;
    if (cs && xkb_compose_state_feed(cs, y) == XKB_COMPOSE_FEED_ACCEPTED) { enum xkb_compose_status q = xkb_compose_state_get_status(cs); if (q == XKB_COMPOSE_COMPOSING) return; if (q == XKB_COMPOSE_COMPOSED) xkb_compose_state_get_utf8(cs, u, sizeof u); if (q != XKB_COMPOSE_NOTHING) xkb_compose_state_reset(cs); }
    if (!*u) xkb_state_key_get_utf8(xs, c + 8, u, sizeof u); int n = (int)strlen(u); if (!n || (guint8)u[0] < 32 || u[0] == 127 || len + n > 250) return; memcpy(pw + len, u, (size_t)n + 1); len += n; say = ""; again();
}
static void mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)s; if (!xs) return; held[0] = a; held[1] = b; held[2] = c; held[3] = g; xkb_state_update_mask(xs, a, b, c, 0, 0, g + (uint32_t)two); int l = xkb_state_mod_name_is_active(xs, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_LOCKED) > 0; if (l != caps) { caps = l; again(); } }
static void rate(void *d, struct wl_keyboard *k, int32_t r, int32_t w) { (void)d; (void)k; (void)r; (void)w; }
static const struct wl_keyboard_listener kl = { keymap, in, left, key, mods, rate };
// the mouse only wakes it up, and isn't in the way
static void penter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)f; (void)x; (void)y; wl_pointer_set_cursor(p, s, NULL, 0, 0); }
static void pleave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f) { (void)d; (void)p; (void)s; (void)f; }
static void pmove(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; wake(); }
static void pbtn(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d; (void)p; (void)s; (void)t; (void)b; (void)st; wake(); if (bare) gone = 1; }
static void paxis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; wake(); }
static const struct wl_pointer_listener pl = { .enter = penter, .leave = pleave, .motion = pmove, .button = pbtn, .axis = paxis };
static void can(void *d, struct wl_seat *s, uint32_t c) { (void)d; static struct wl_keyboard *k; if (c & WL_SEAT_CAPABILITY_KEYBOARD && !k) { k = wl_seat_get_keyboard(s); wl_keyboard_add_listener(k, &kl, NULL); } if (c & WL_SEAT_CAPABILITY_POINTER && !mouse) { mouse = wl_seat_get_pointer(s); wl_pointer_add_listener(mouse, &pl, NULL); } }
static void sname(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener sl = { can, sname };

// An account without a password opens like a curtain
static void ask(void) { char s[200] = ""; FILE *f = popen("LC_ALL=C passwd -S 2>/dev/null", "re"); if (!f) return; if (fgets(s, sizeof s, f)) bare = strstr(s, " NP ") != NULL; pclose(f); }

static int state; static void locked(void *d, struct wl_proxy *p) { (void)d; (void)p; state = 1; } static void finished(void *d, struct wl_proxy *p) { (void)d; (void)p; state = 2; }
static void (*const lock_l[])(void) = { (void (*)(void))locked, (void (*)(void))finished };
static void global(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
    (void)d; if (!strcmp(i, "wl_compositor")) comp = wl_registry_bind(r, n, &wl_compositor_interface, 4); else if (!strcmp(i, "wl_shm")) shm = wl_registry_bind(r, n, &wl_shm_interface, 1); else if (!strcmp(i, "ext_session_lock_manager_v1")) mgr = wl_registry_bind(r, n, &mgr_if, 1);
    else if (!strcmp(i, "wl_seat") && !seat) { seat = wl_registry_bind(r, n, &wl_seat_interface, 4); wl_seat_add_listener(seat, &sl, NULL); }
    else if (!strcmp(i, "wl_output")) { struct out *o = g_new0(struct out, 1); o->name = n; o->k = 1; o->o = wl_registry_bind(r, n, &wl_output_interface, MIN(v, 3)); o->next = outs; outs = o; wl_output_add_listener(o->o, &ol, o); hideall(o); }
}
static void removed(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; for (struct out **p = &outs, *o; (o = *p); p = &o->next) if (o->name == n) { *p = o->next; if (o->face) { wl_proxy_marshal_flags(o->face, 0, NULL, 1, WL_MARSHAL_FLAG_DESTROY); wl_surface_destroy(o->s); } drop(&o->b[0]); drop(&o->b[1]); if (o->bg) cairo_surface_destroy(o->bg); wl_output_destroy(o->o); g_free(o); return; } }
static const struct wl_registry_listener rl = { global, removed };

static void settings(void) {
    const char *f24 = nl_langinfo(T_FMT); h24 = !strstr(f24, "%r") && !strstr(f24, "%I");
    static const struct { const char *n; int d, l; } col[] = { { "amber", 0xf2b63c, 0xb87900 }, { "blue", 0x6aa5f0, 0x2467b8 }, { "green", 0x7dbd7c, 0x3a7d3c }, { "red", 0xe8776b, 0xbd4338 }, { "grey", 0xb9c0cc, 0x525b69 } };
    GKeyFile *k = g_key_file_new(); char *f = g_build_filename(g_get_user_config_dir(), "thunder", "settings", NULL), *s; g_key_file_load_from_file(k, f, 0, NULL); g_free(f);
#define GET(n) (s = g_key_file_get_string(k, "thunder", n, NULL))
    if (GET("mode")) lightmode = !strcmp(s, "light"); g_strlcpy(wall, GET("wallpaper") && *s ? s : "/usr/share/backgrounds/thunder/ridge.png", sizeof wall); if (GET("clock24")) h24 = atoi(s); if (GET("dark")) darkmin = atoi(s);
    if (GET("accent")) for (unsigned i = 0; i < G_N_ELEMENTS(col); i++) if (!strcmp(s, col[i].n)) { int c = lightmode ? col[i].l : col[i].d; for (int j = 0; j < 3; j++) ac[j] = (c >> (16 - j * 8) & 255) / 255.; }
    struct passwd *p = getpwuid(getuid()); if (p) { g_strlcpy(user, p->pw_name, sizeof user); g_strlcpy(name, p->pw_gecos, sizeof name); name[strcspn(name, ",")] = 0; if (!*name) g_strlcpy(name, user, sizeof name); } g_key_file_unref(k);
}
int main(void) {
    setlocale(LC_ALL, ""); bindtextdomain("thunder", "/usr/share/locale"); bind_textdomain_codeset("thunder", "UTF-8"); textdomain("thunder"); settings(); mlock(pw, sizeof pw);
    if (!(dpy = wl_display_connect(NULL))) return 3; xc = xkb_context_new(0); const char *lc = setlocale(LC_CTYPE, NULL); struct xkb_compose_table *t = xkb_compose_table_new_from_locale(xc, lc ? lc : "C", 0); if (t) cs = xkb_compose_state_new(t, 0);
    struct wl_registry *r = wl_display_get_registry(dpy); wl_registry_add_listener(r, &rl, NULL); wl_display_roundtrip(dpy); if (!mgr || !comp || !shm) return 4;
    lock = wl_proxy_marshal_flags(mgr, 1, &lock_if, 1, 0, NULL); wl_proxy_add_listener(lock, (void (**)(void))(uintptr_t)lock_l, NULL); wl_display_roundtrip(dpy); if (state == 2) return 2; for (struct out *o = outs; o; o = o->next) hideall(o);
    ask(); touched = ms(); int minute = -1;
    while (!gone) {
        while (wl_display_prepare_read(dpy)) wl_display_dispatch_pending(dpy);
        wl_display_flush(dpy); struct pollfd p[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { kidfd, POLLIN, 0 } }; long long n = ms(), w = 1000; if (rep) w = MAX(0, MIN(w, rep - n));
        int got = poll(p, 2, (int)w); if (got > 0 && p[0].revents) { if (wl_display_read_events(dpy) < 0) return 5; } else wl_display_cancel_read(dpy);
        if (wl_display_dispatch_pending(dpy) < 0) return 5; if (state == 2) return 2; if (kidfd >= 0 && p[1].fd == kidfd && p[1].revents) checked();
        n = ms(); if (rep && n >= rep) { rub(); rep = len ? n + 35 : 0; } time_t now = time(0); if (now / 60 != minute) { minute = (int)(now / 60); if (!night) again(); }
        if (!night && darkmin > 0 && n - touched > 60000 && !checking) { night = 1; explicit_bzero(pw, sizeof pw); len = 0; say = ""; again(); }
        for (struct out *o = outs; o; o = o->next) if (o->dirty) paint(o);
    }
    wl_proxy_marshal_flags(lock, 2, NULL, 1, WL_MARSHAL_FLAG_DESTROY); wl_display_roundtrip(dpy); return 0;
}
