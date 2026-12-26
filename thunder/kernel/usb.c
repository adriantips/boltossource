// boltkernel's xHCI driver, plus plugging things in and out while running.
#include <stdint.h>
#include "dma.h"
#include "many.h"
#define xhci_init MINE(xhci_init)
#define xhci_poll MINE(xhci_poll)
#define xhci_irq_driven MINE(xhci_irq_driven)
#define xhci_hid_counts MINE(xhci_hid_counts)
#define xhci_report MINE(xhci_report)
#define xhci_dev_get MINE(xhci_dev_get)
#define xhci_hid_get MINE(xhci_hid_get)
#define usb_hotplug MINE(usb_hotplug)
#define usb_open MINE(usb_open)
#define usb_submit MINE(usb_submit)
#define usb_txbuf MINE(usb_txbuf)
#define usb_reap MINE(usb_reap)
#define usb_inflight MINE(usb_inflight)
#define usb_depth MINE(usb_depth)
#define usb_mps MINE(usb_mps)
#define usb_slot MINE(usb_slot)
#define usb_service MINE(usb_service)
#define usb_pipe_reset MINE(usb_pipe_reset)
#define usb_xfer MINE(usb_xfer)
#define usb_control MINE(usb_control)
#define usb_get_config MINE(usb_get_config)
#define usb_string MINE(usb_string)
#define usb_set_config MINE(usb_set_config)
#define usb_set_interface MINE(usb_set_interface)
#define usb_claim MINE(usb_claim)
#define usb_find_iface MINE(usb_find_iface)
#define usb_find_eps MINE(usb_find_eps)
#define usb_pick_ep MINE(usb_pick_ep)
#define pci_scan pci_list
static int th_dma_alloc(uint64_t n, struct dma_buf *b); static void th_dma_free(struct dma_buf *b);
#define mouse_x th_mouse_x
#define mouse_inject th_mouse_inject
#define delay_us th_delay
#define dma_alloc th_dma_alloc    // disk reads run without the big lock, and memory needs it
#define dma_free th_dma_free
static void th_open(void), th_close(void), th_delay(uint64_t us), th_rest(uint64_t us), th_rang(void), th_knock(void); static volatile int th_news;
struct hidkbd; static void heard(struct hidkbd *h, const uint8_t *r, int n);
#include "xhci.c"          // the copy build.sh makes, with a full keyboard
#undef delay_us
#undef dma_alloc
#undef dma_free
#undef mouse_x
#undef mouse_inject
#undef MIN
#include "k.h"
#include "report.h"
void delay_us(uint64_t us);
int dma_alloc(uint64_t n, struct dma_buf *b); void dma_free(struct dma_buf *b);
static int th_dma_alloc(uint64_t n, struct dma_buf *b) { int had = bkl_mine(); if (!had) IO_CLOSE(); int r = dma_alloc(n, b); if (!had) IO_OPEN(); return r; }
static void th_dma_free(struct dma_buf *b) { int had = bkl_mine(); if (!had) IO_CLOSE(); dma_free(b); if (!had) IO_OPEN(); }
static void th_open(void) { IO_OPEN(); }
static void th_close(void) { IO_CLOSE(); }
void bd_scan(void), usb_turn(void), usb_done(void); int usbdisk_gone(struct usbdev *d, int pulled); void usbeth_gone(struct usbdev *d), rtwusb_gone(struct usbdev *d); static int soft;      // soft: we're only starting over with it, and it had power all along
int MINE(owns)(const void *p) { const char *c = p; return (c >= (char *)&xh && c < (char *)(&xh + 1)) || (c >= (char *)pipes && c < (char *)(pipes + MAX_PIPE)); }
static uint8_t last[MAX_HID][8][16], lastn[MAX_HID][8];     // what the mouse said lately, only when a button or the wheel was in it. Never a keyboard: what people type is nobody's business
static void heard(struct hidkbd *h, const uint8_t *r, int n) { int i = (int)(h - hidk); static uint8_t at[MAX_HID]; if (h->map.keys || n < 1) return; memcpy(last[i][at[i] & 7], r, (u64)(n > 16 ? 16 : n)); lastn[i][at[i]++ & 7] = (uint8_t)(n > 16 ? 16 : n); }
static int hot;                            // the thread is up, so waiting can mean sleeping
static void th_delay(uint64_t us) { if (hot && us >= 1000) sleep_on(0, now_ns() + us * 1000); else delay_us(us); }
static void th_rest(uint64_t us) { if (hot && us > 60 && bkl_mine()) sleep_for(100000); else cpu_pause(); }

// ---- waiting for a transfer without standing at the door
static struct waitq bell, door; static volatile int napping, knocked;
static void th_knock(void) { knocked = 1; th_news = 1; }
static void th_rang(void) {                // something's back, or somebody's at a port. Does anyone need waking?
    if (!th_news || !__atomic_exchange_n(&th_news, 0, __ATOMIC_SEQ_CST) || !(napping || knocked)) return;
    int had = bkl_mine(); if (!had) IO_CLOSE();
    napping = 0; wq_wake(&bell, 1); if (knocked) wq_wake(&door, 1);
    if (!had) IO_OPEN();
}
// The oldest transfer on a pipe. USB_EAGAIN: not back after ms, or it's off and nobody will ever answer
int MINE(usb_wait)(struct usb_pipe *p, uint8_t **data, u32 ms, const volatile int *off) {
    for (u64 t0 = now_ns();;) {
        int r = usb_reap(p, data); if (r != USB_EAGAIN || p->head == p->sub) return r;
        u64 t = now_ns() - t0; if (*off || t > ms * 1000000ull) return USB_EAGAIN;
        if (t < 15000) { cpu_pause(); continue; }
        int had = bkl_mine(); if (!had) IO_CLOSE();
        __atomic_store_n(&napping, 1, __ATOMIC_SEQ_CST); if (!p->done[p->head % p->depth]) sleep_till(&bell, now_ns() + (xh.irq_ok ? 20000000 : t < 3000000 ? 200000 : 1000000));
        if (!had) IO_OPEN();
    }
}
int MINE(usb_why)(const struct usb_pipe *p) { return (int)p->halted; }      // 6: it said no, the rest is trouble

static struct { struct usbdev *d; u8 slot; int n; struct usbpath path; } hubs[8];
static u8 par[256], pport[256];            // by slot: which hub it hangs off, and where
static void th_hub(struct usbdev *d, const struct usbpath *path, int n) { for (int i = 0; i < 8; i++) if (!hubs[i].slot) { hubs[i].d = d; hubs[i].slot = d->slot; hubs[i].n = n; hubs[i].path = *path; return; } }
static int th_below(struct usbdev *h, int port, const struct usbpath *below) {
    int ok = enumerate_device(below);
    for (int i = 0; i < xh.ndev; i++) { struct usbdev *d = &xh.dev[i]; if (d->slot && d != h && d->port == h->port && !par[d->slot] && d->slot != h->slot) { par[d->slot] = h->slot; pport[d->slot] = (u8)port; } }
    return ok;
}
static void drop(struct usbdev *d) {
    u8 s = d->slot; if (!s) return;
    for (int i = 0; i < 8; i++) if (hubs[i].slot == s) hubs[i].slot = 0;
    for (int i = 0; i < xh.ndev; i++) if (xh.dev[i].slot && par[xh.dev[i].slot] == s) drop(&xh.dev[i]);
    usbdisk_gone(d, !soft); usbeth_gone(d); rtwusb_gone(d); int hid = 0;
    for (int k = 0; k < nhid; k++) if (hidk[k].used && hidk[k].dev == d) hidk[k].used = 0, hid++;
    cmd_exec(0, 0, 0, 10u << 10 | (u32)s << 24, 0); xh.dcbaa[s] = 0;
    for (int k = 0; k < MAX_PIPE; k++) if (pipes[k].used && pipes[k].dev == d) { pipes[k].used = 0; pipe_free(&pipes[k]); }
    for (int k = 0; hid && k < nhid; k++) if (!hidk[k].used && hidk[k].dev == d) { struct hidkbd *h = &hidk[k]; struct hid_move mv; hid_let_go(&h->map, hid_key, &mv); if (mv.any) th_mouse_inject(0, 0, mv.buttons, 0); dma_free(&h->rpt); dma_free(&h->tr.buf); h->dev = 0; }
    dma_free(&d->ep0.buf); dma_free(&d->ctx); d->used = 0; d->slot = 0; par[s] = 0;
}
static void trim(void) { while (nhid && !hidk[nhid - 1].used) nhid--; while (xh.ndev && !xh.dev[xh.ndev - 1].slot) xh.ndev--; }
static void gone(u32 port) {
    kprintf("[usb] port %u: unplugged\n", port + 1);
    for (int i = 0; i < xh.ndev; i++) if (xh.dev[i].slot && xh.dev[i].port == port + 1) drop(&xh.dev[i]);
    trim();
}
static void hub_look(int i) {
    struct usbdev *d = hubs[i].d; const struct usbpath *path = &hubs[i].path;
    for (int port = 1; port <= hubs[i].n && hubs[i].slot; port++) {
        u16 st = 0, ch = 0; th_open(); int e = hub_port_status(d, (u16)port, &st, &ch); th_close();
        if (e) return;
        if (!(ch & 1)) continue;
        hub_clear_port_feature(d, HUB_C_PORT_CONNECTION, (u16)port);
        for (int k = 0; k < xh.ndev; k++) if (xh.dev[k].slot && par[xh.dev[k].slot] == d->slot && pport[xh.dev[k].slot] == port) { kprintf("[usb] hub on port %u, port %d: unplugged\n", d->port, port); drop(&xh.dev[k]); }
        trim(); if (!(st & 1)) continue;
        th_delay(150000);
        hub_child(d, path, (u16)port); bd_scan();
    }
}
// Something on a port lost the thread. Reset that plug and get to know each other again. 0: we've been through that too often, -1: not yet.
static u8 redo[256], redon[256]; static u64 redoat[256];
int MINE(usb_again)(struct usbdev *d) {
    u8 p = d->port; u64 n = now_ns(); if (!d->slot) return 0; if (!hot) return -1; if (redo[d->slot]) return 1;
    if (n - redoat[p] > 60000000000ull) redon[p] = 0; if (redon[p] >= 5) return 0;
    redon[p]++; redoat[p] = n; redo[d->slot] = 1; knocked = 1; wq_wake(&door, 1); return 1;
}
static void again(struct usbdev *d) {
    u8 s = d->slot, h = par[s], pp = pport[s]; u32 p = (u32)d->port - 1; redo[s] = 0; kprintf("[usb] port %u: starting over with it\n", p + 1); u16 st = 0, ch = 0; struct usbdev *hub = 0; if (h) for (int i = 0; i < 8; i++) if (hubs[i].slot == h) hub = hubs[i].d;
    if (hub) soft = !hub_port_status(hub, pp, &st, &ch) && st & 1 && !(ch & 1); else soft = (op_rd(OP_PORTSC(p)) & (PORTSC_CCS | 1u << 17)) == PORTSC_CCS; drop(d); soft = 0; trim();
    if (h) { for (int i = 0; i < 8; i++) if (hubs[i].slot == h) { hub_child(hubs[i].d, &hubs[i].path, pp); break; } return; }
    for (int go = 1; go < 5 && op_rd(OP_PORTSC(p)) & PORTSC_CCS; go++) {
        if (port_reset(p, 1)) { struct usbpath path; memset(&path, 0, sizeof path); path.root_port = (u8)(p + 1); path.speed = (u8)(op_rd(OP_PORTSC(p)) >> 10 & 15); if (enumerate_device(&path)) break; }
        th_delay(100000);
    }
}
static void usb_thread(void *a) {
    (void)a; u8 *on = kzalloc(256); for (u32 p = 0; p < xh.maxports && p < 256; p++) { u32 s = op_rd(OP_PORTSC(p)); for (int i = 0; i < xh.ndev; i++) if (xh.dev[i].slot && xh.dev[i].port == p + 1) on[p] = 1; if (s >> 17 & 1) op_wr(OP_PORTSC(p), (s & ~PORTSC_RW1CS & ~2u) | 1u << 17); }      // what already works isn't news. Anything else gets another chance
    hot = 1; u64 look = 0;
    for (u32 n = 0;; n++) {
        // Some controllers never manage an interrupt. Then somebody has to go and ask, or the keyboard is dead.
        int ask = !xh.irq_ok && nhid; if (!knocked) sleep_on(&door, now_ns() + (ask ? 8000000 : 400000000));
        int came = knocked; knocked = 0; xhci_poll(); if (ask && !came) { input_poll(); if (n % 50) continue; }
        for (int i = 0; i < xh.ndev; i++) if (xh.dev[i].slot && redo[xh.dev[i].slot]) { u32 p = (u32)xh.dev[i].port - 1; usb_turn(); again(&xh.dev[i]); usb_done(); op_wr(OP_PORTSC(p), (op_rd(OP_PORTSC(p)) & ~PORTSC_RW1CS & ~2u) | 1u << 17); }
        for (u32 p = 0; p < xh.maxports && p < 256; p++) {
            u32 s = op_rd(OP_PORTSC(p)); int now = !!(s & PORTSC_CCS), csc = s >> 17 & 1; if (now == on[p] && !csc) continue;
            usb_turn(); op_wr(OP_PORTSC(p), (s & ~PORTSC_RW1CS & ~2u) | 1u << 17);          // yes, we saw it. Bit 1 must stay 0, writing 1 turns the port off
            if (on[p]) gone(p);
            on[p] = (u8)now; if (!now) { usb_done(); continue; }
            sleep_on(0, now_ns() + 150000000);                                 // let the plug settle
            enumerate_port(p); bd_scan(); usb_done();
        }
        if (now_ns() > look) { look = now_ns() + 1000000000; for (int i = 0; i < 8; i++) if (hubs[i].slot) { usb_turn(); hub_look(i); usb_done(); } }
    }
}
void usb_hotplug(void) { if (xh.present) task_new_kernel(usb_thread, 0, "usb"); }

// who's plugged in, a line each, for /sys/kernel/thunder/hardware
int MINE(usb_who)(char *b, int cap) {
    int n = 0;
    for (int i = 0; i < xh.ndev && n < cap - 100; i++) { struct usbdev *d = &xh.dev[i]; if (d->slot) n += snprintf(b + n, 100, "usb %d.%u.%u %04x:%04x %02x %s\n", NTH, d->port, par[d->slot] ? pport[d->slot] : 0, d->vendor, d->product, d->dev_class ? d->dev_class : d->if_class, d->driver ? d->driver : "-"); }
    return n;
}
// The long version: ports, and what each device says about itself. Its serial number stays out of it.
void MINE(usb_tell)(void) {
    if (!xh.present) { if (xh.why) say("controller %d (%04x:%04x): %s\n", NTH, xh.pci_vendor, xh.pci_device, xh.why); return; }
    say("controller %d: %04x:%04x, version %x, %u ports, %u slots, hcs %08x %08x %08x, hcc %08x %08x, status %x, %s, gave up %u/%u/%u/%u\n", NTH, xh.pci_vendor, xh.pci_device, cap_rd(0) >> 16, xh.maxports, xh.maxslots, cap_rd(4), cap_rd(8), cap_rd(12), cap_rd(16), cap_rd(28), op_rd(4), xh.irq_ok ? "interrupts work" : "no interrupts, polled", xh.fail_reset, xh.fail_slot, xh.fail_addr, xh.fail_desc);
    for (u32 at = (cap_rd(16) >> 16) * 4, n = 0; at && n < 32; n++) { u32 v = cap_rd(at); if ((v & 255) == 2) say("  ports %u to %u are USB %x.%x\n", cap_rd(at + 8) & 255, (cap_rd(at + 8) & 255) + (cap_rd(at + 8) >> 8 & 255) - 1, v >> 24, v >> 16 & 255); at = v >> 8 & 255 ? at + (v >> 8 & 255) * 4 : 0; }
    for (u32 p = 0; p < xh.maxports; p++) { u32 s = op_rd(OP_PORTSC(p)); if (s & PORTSC_CCS) say("  port %u: %08x, speed %u, link %u%s\n", p + 1, s, s >> 10 & 15, s >> 5 & 15, s & 2 ? "" : ", not enabled"); }
    static u8 b[1024]; char nm[64];
    for (int i = 0; i < xh.ndev; i++) {
        struct usbdev *d = &xh.dev[i]; if (!d->slot || !d->used) continue;
        say("  %04x:%04x on port %u.%u, speed %u, driver %s\n", d->vendor, d->product, d->port, par[d->slot] ? pport[d->slot] : 0, d->speed, d->driver ? d->driver : "none");
        int k = usb_control(d, 0x80, 6, 0x100, 0, b, 18); if (k >= 0) { say_hex("    device", b, 16); u8 mk = b[14], pr = b[15]; if (mk && usb_string(d, mk, nm, 64) > 0) say("    made by %s\n", nm); if (pr && usb_string(d, pr, nm, 64) > 0) say("    called %s\n", nm); }
        k = usb_get_config(d, 0, b, sizeof b); if (k <= 0) continue;
        int len = MIN((int)(b[2] | b[3] << 8), (int)sizeof b); say_hex("    config", b, len); static u8 r[1024];
        for (int at = 0, ifn = -1; at + 2 <= len && b[at]; at += b[at]) { if (b[at + 1] == 4) ifn = b[at + 2]; if (b[at + 1] == 0x21 && ifn >= 0 && at + 9 <= len) { int rl = MIN(b[at + 7] | b[at + 8] << 8, (int)sizeof r); memset(r, 0, sizeof r); if (usb_control(d, 0x81, 6, 0x2200, (u16)ifn, r, (u16)rl) >= 0) { say("    report %d, %d bytes", ifn, rl); say_hex("", r, rl); } } }
    }
    for (int i = 0; i < nhid; i++) if (hidk[i].used) { struct hidkbd *q = &hidk[i]; say("  input %d: slot %u, endpoint %x, %u bytes, %u reports, keys %d, pointer %d, absolute %d, fields %d, stuck %u\n", i, q->slot, q->ep_addr, q->rptlen, q->reports, q->map.keys, q->map.ptr, q->map.absolute, q->map.nf, q->halted);
        if (q->map.ptr && !q->map.keys) for (int k = 0; k < 8; k++) if (lastn[i][k]) say_hex("    said", last[i][k], lastn[i][k]); }
}
