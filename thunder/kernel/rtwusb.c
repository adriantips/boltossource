// Wi-Fi sticks with Realtek's RTL8811CU or RTL8821CU: the same chip as the card in rtw.c, on the end of a USB plug. They come and go.
#define RTW_USB
#include "rtw.c"

static int probe(const struct usb_iface *f, const struct usb_id *id) {
    (void)id; if (f->cls != 0xFF) return -1; if (D) { kprintf("[wifi] one Wi-Fi stick is enough\n"); return -1; }       // the other half of some is Bluetooth
    struct usb_ep e[12], w[5]; int n = usb_find_eps(f, f->num, 0, e, 12), k = 1; struct usb_ep *bi = usb_pick_ep(e, n, 2, 1); for (int i = 0; i < n && k < 5; i++) if (e[i].type == 2 && !(e[i].addr & 0x80)) w[k++] = e[i];
    if (!bi || k < 3) { kprintf("[wifi] %04x:%04x has no doors I know\n", f->vendor, f->product); return -1; }
    w[0] = *bi; w[0].depth = 8; w[0].bufsz = 32768; for (int i = 1; i < k; i++) { w[i].depth = 5; w[i].bufsz = ROOM; } if (usb_open(f->dev, w, k)) { kprintf("[wifi] the stick's doors won't open\n"); return -1; }
    ear = w[0].pipe; nway = k - 1; for (int i = 0; i < nway; i++) { way[i].p = w[i + 1].pipe; way[i].w = way[i].r = 0; } bulk = w[1].mps ? w[1].mps : 512; known = 0; me.away = 0; D = f->dev;
    kprintf("[wifi] %04x:%04x, a stick with an RTL8821C, %d doors, packets of %u\n", f->vendor, f->product, nway, bulk); wifi_new(&me); return 0;
}
void rtwusb_gone(struct usbdev *d) {
    if (!D || D != d) return; gone = 1; live = 0; me.away = me.bad = 1; for (int i = 0; i < 1500 && (inside || polling); i++) nap(2); D = 0; ear = 0; kprintf("[wifi] the stick is gone\n"); wifi_new(&me);
}
struct wl *rtwusb_find(void) { return D ? &me : 0; }
#define R(p) { 0x0BDA, p, 0xFF, USB_ANY8, USB_ANY8, 0 }
static const struct usb_id ids[] = { R(0xC811), R(0x8811), R(0xC820), R(0xC821), R(0xB820), R(0xB82B), R(0xC82A), R(0xC82B), R(0xC80C), R(0x8731), R(0x2006), { 0x7392, 0xC811, 0xFF, USB_ANY8, USB_ANY8, 0 }, { 0x7392, 0xD811, 0xFF, USB_ANY8, USB_ANY8, 0 }, { 0x2001, 0x331D, 0xFF, USB_ANY8, USB_ANY8, 0 } };
const struct usb_driver usbserial_driver = { "rtwusb", ids, (int)ARRLEN(ids), probe };      // the seat was free
