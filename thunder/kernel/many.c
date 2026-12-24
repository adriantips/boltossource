// One front door for up to four of each controller. A device knows which copy of the driver it lives in by where it is in memory.
#include "k.h"
#include "usb.h"
#include "many.h"
#define ALL(ret, n, args) ret c0_##n args; ret c1_##n args; ret c2_##n args; ret c3_##n args; static ret (*const t_##n[MANY]) args = { c0_##n, c1_##n, c2_##n, c3_##n };
#define EACH(n) ALL(void, n, (void)) void n(void) { for (int i = 0; i < MANY; i++) t_##n[i](); }
#define BY(key, ret, n, args, pass) ALL(ret, n, args) ret n args { return t_##n[who(key)] pass; }
ALL(int, owns, (const void *p))
static int who(const void *p) { for (int i = 1; i < MANY; i++) if (t_owns[i](p)) return i; return 0; }
EACH(xhci_init) EACH(xhci_poll) EACH(usb_service) EACH(usb_hotplug)
BY(d, int, usb_open, (struct usbdev *d, struct usb_ep *e, int n), (d, e, n))
BY(d, int, usb_control, (struct usbdev *d, uint8_t t, uint8_t r, uint16_t v, uint16_t i, void *b, uint16_t l), (d, t, r, v, i, b, l))
BY(d, int, usb_get_config, (struct usbdev *d, uint8_t i, uint8_t *b, uint16_t c), (d, i, b, c))
BY(d, int, usb_string, (struct usbdev *d, uint8_t i, char *o, int c), (d, i, o, c))
BY(d, int, usb_set_config, (struct usbdev *d, uint8_t v), (d, v))
BY(d, int, usb_set_interface, (struct usbdev *d, uint8_t n, uint8_t a), (d, n, a))
BY(d, int, usb_slot, (const struct usbdev *d), (d))
BY(d, void, usb_claim, (struct usbdev *d, uint8_t n, const char *w), (d, n, w))
BY(f->dev, const uint8_t *, usb_find_iface, (const struct usb_iface *f, uint8_t n, uint8_t a), (f, n, a))
BY(f->dev, int, usb_find_eps, (const struct usb_iface *f, uint8_t n, uint8_t a, struct usb_ep *e, int m), (f, n, a, e, m))
BY(0, struct usb_ep *, usb_pick_ep, (struct usb_ep *e, int n, uint8_t t, int in), (e, n, t, in))
BY(p, int, usb_submit, (struct usb_pipe *p, const void *b, uint32_t l), (p, b, l))
BY(p, uint8_t *, usb_txbuf, (struct usb_pipe *p), (p))
BY(p, int, usb_reap, (struct usb_pipe *p, uint8_t **b), (p, b))
BY(p, int, usb_inflight, (const struct usb_pipe *p), (p))
BY(p, int, usb_depth, (const struct usb_pipe *p), (p))
BY(p, uint16_t, usb_mps, (const struct usb_pipe *p), (p))
BY(p, int, usb_pipe_reset, (struct usb_pipe *p), (p))
BY(p, int, usb_wait, (struct usb_pipe *p, uint8_t **b, uint32_t ms, const volatile int *off), (p, b, ms, off))
BY(p, int, usb_why, (const struct usb_pipe *p), (p))
BY(d, int, usb_again, (struct usbdev *d), (d))
BY(p, int, usb_xfer, (struct usb_pipe *p, void *b, uint32_t l, uint32_t t), (p, b, l, t))

// Plugging something in shuffles tables everyone shares, so the controllers' threads take turns.
static int busy;
void usb_turn(void) { while (busy) sleep_on(0, now_ns() + 2000000); busy = 1; }
void usb_done(void) { busy = 0; }
int sd_letter(void) { static int n; return n++; }
