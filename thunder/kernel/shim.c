// Small things the BoltOS drivers and libc expect to find.
#include "k.h"
#include "driver.h"
int  keymap_tap(int a, int b) { (void)a; (void)b; return 0; }
int  keymap_lookup(int a, int b) { (void)a; (void)b; return 0; }
void keymap_reset(void) {}
int  kbd_layout_char(int a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
int  kbd_dead_compose(int a, int b) { (void)a; (void)b; return 0; }
int  kbd_is_dead(int a) { (void)a; return 0; }
int  kbd_layout_set(int a) { (void)a; return 0; }
__attribute__((weak)) void virtio_input_poll(void) {}
void usbserial_poll(void) {}
u32  fb_width(void) { return 1 << 15; }
u32  fb_height(void) { return 1 << 15; }
void *malloc(u64 n) { return kmalloc(n); }
void *realloc(void *p, u64 n) { return krealloc(p, n); }
void *calloc(u64 a, u64 b) { return kzalloc(a * b); }
void free(void *p) { kfree(p); }

struct fo { char *b; u64 n, cap; };
static void o(struct fo *f, char c) { if (f->n + 1 < f->cap) f->b[f->n] = c; f->n++; }
int vsnprintf(char *b, size_t cap, const char *s, va_list ap) {
    struct fo f = { b, 0, cap };
    for (; *s; s++) {
        if (*s != '%') { o(&f, *s); continue; }
        int left = 0, zero = 0, plus = 0, w = 0, pr = -1, l = 0; s++;
        for (;; s++) { if (*s == '-') left = 1; else if (*s == '0') zero = 1; else if (*s == '+') plus = 1; else if (*s != '#' && *s != ' ') break; }
        if (*s == '*') { w = va_arg(ap, int); if (w < 0) { left = 1; w = -w; } s++; } else while (*s >= '0' && *s <= '9') w = w * 10 + *s++ - '0';
        if (*s == '.') { pr = 0; s++; if (*s == '*') { pr = va_arg(ap, int); s++; } else while (*s >= '0' && *s <= '9') pr = pr * 10 + *s++ - '0'; }
        while (*s == 'l' || *s == 'z' || *s == 'j' || *s == 't' || *s == 'h') { if (*s != 'h') l = 1; s++; }
        char t[72]; const char *p = t; int n = 0, neg = 0; u64 v = 0; u32 base = 10; const char *dg = "0123456789abcdef";
        switch (*s) {
        case 'c': t[0] = (char)va_arg(ap, int); n = 1; zero = 0; break;
        case 's': p = va_arg(ap, const char *); if (!p) p = "(null)"; while ((pr < 0 || n < pr) && p[n]) n++; zero = 0; break;
        case 'd': case 'i': { i64 x = l ? va_arg(ap, long) : va_arg(ap, int); neg = x < 0; v = neg ? -(u64)x : (u64)x; goto num; }
        case 'p': v = (u64)va_arg(ap, void *); base = 16; goto num;
        case 'X': dg = "0123456789ABCDEF"; __attribute__((fallthrough));
        case 'x': base = 16; goto un;
        case 'o': base = 8; goto un;
        case 'u': un: v = l ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
        num: { int i = 71; do { t[i--] = dg[v % base]; v /= base; } while (v || (pr > 71 - i && i > 0)); p = t + i + 1; n = 71 - i; if (pr >= 0) zero = 0; break; }
        case '%': t[0] = '%'; n = 1; break;
        case 0: goto end;
        default: t[0] = '%'; t[1] = *s; n = 2; break;
        }
        int sg = neg || plus, pad = w - n - sg;
        if (!left && !zero) while (pad-- > 0) o(&f, ' ');
        if (sg) o(&f, neg ? '-' : '+');
        if (!left && zero) while (pad-- > 0) o(&f, '0');
        for (int i = 0; i < n; i++) o(&f, p[i]);
        if (left) while (pad-- > 0) o(&f, ' ');
    }
end:
    if (cap) b[f.n < cap ? f.n : cap - 1] = 0;
    return (int)f.n;
}
int snprintf(char *b, size_t n, const char *f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, n, f, ap); va_end(ap); return r; }
#include "usb.h"
const struct usb_driver usbserial_driver = { .name = "none" };
#include "devids.h"
u64 pit_ticks(void) { return now_ns() / 1000000; }
void devid_usb_name(uint16_t v, uint16_t p, char *o, int c) { snprintf(o, (u64)c, "USB %04x:%04x", v, p); }
