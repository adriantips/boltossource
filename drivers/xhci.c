// xHCI: enumeration, hubs, HID input, and async pipes for the class drivers in drivers/usb*.c.
#include <stdint.h>
#include <stddef.h>
#include "hw.h"
#include "dma.h"
#include "mmio.h"
#include "io.h"
#include "string.h"
#include "kprintf.h"
#include "timeout.h"
#include "xhci.h"
#include "hidparse.h"
#include "framebuffer.h"
#include "usb.h"
#include "keyboard.h"
#include "mouse.h"
#include "interrupts.h"

#define CAP_CAPLENGTH   0x00
#define CAP_HCSPARAMS1  0x04
#define CAP_HCSPARAMS2  0x08
#define CAP_HCCPARAMS1  0x10
#define CAP_DBOFF       0x14
#define CAP_RTSOFF      0x18

#define OP_USBCMD       0x00
#define OP_USBSTS       0x04
#define OP_PAGESIZE     0x08
#define OP_DNCTRL       0x14
#define OP_CRCR         0x18
#define OP_DCBAAP       0x30
#define OP_CONFIG       0x38
#define OP_PORTSC(p)    (0x400 + (p) * 0x10)

#define USBCMD_RS       (1u << 0)
#define USBCMD_HCRST    (1u << 1)
#define USBCMD_INTE     (1u << 2)
#define USBSTS_HCH      (1u << 0)
#define USBSTS_EINT     (1u << 3)
#define USBSTS_CNR      (1u << 11)

#define XHCI_MSI_VECTOR (MSI_VECTOR_BASE + 2)

#define PORTSC_CCS      (1u << 0)
#define PORTSC_PED      (1u << 1)
#define PORTSC_PR       (1u << 4)
#define PORTSC_PP       (1u << 9)
#define PORTSC_PRC      (1u << 21)
#define PORTSC_LWS      (1u << 16)
#define PORTSC_WPR      (1u << 31)
#define PORTSC_RW1CS    (0x00FE0000u)

#define PORTSC_WMASK    (PORTSC_PED | PORTSC_PR | PORTSC_LWS | \
                         PORTSC_RW1CS | PORTSC_WPR)
#define portsc_neutral(v)  ((v) & ~PORTSC_WMASK)

#define W_RECOVERY_US    10000ull
#define W_SLOW_US        50000ull   // old low and full speed things want longer after a reset
#define W_ADDRESS_US     10000ull   // the spec gives a device 2 ms to get used to its new address
#define USB_TRIES        4

#define IR0_IMAN        0x00
#define IR0_IMOD        0x04
#define IR0_ERSTSZ      0x08
#define IR0_ERSTBA      0x10
#define IR0_ERDP        0x18

#define TRB_NORMAL      1
#define TRB_SETUP       2
#define TRB_DATA        3
#define TRB_STATUS      4
#define TRB_LINK        6
#define TRB_ENABLE_SLOT 9
#define TRB_DISABLE_SLOT 10u
#define TRB_ADDRESS_DEV 11
#define ADDRESS_LATER   (1u << 9)   // set the slot up, keep the address for now
#define TRB_CONFIG_EP   12
#define TRB_EVAL_CTX    13
#define TRB_RESET_EP    14
#define TRB_STOP_EP     15
#define TRB_SET_TR_DEQ  16
#define TRB_NOOP_CMD    23
#define TRB_TR_EVENT    32
#define TRB_CMD_EVENT   33
#define TRB_PORTSC_EVENT 34

#define TRB_ISP         (1u << 2)
#define TRB_IOC         (1u << 5)
#define TRB_IDT         (1u << 6)

#define CC_SUCCESS      1
#define CC_STALL        6
#define CC_SHORT_PACKET 13
#define CC_CTX_STATE    19
#define CC_STOPPED      26
#define CC_STOPPED_LEN  27

#define RING_SZ    16       // EP0, HID and the command ring
#define PIPE_RING  64       // class-driver pipes: one TRB per transfer, 16 in flight at most
#define EVT_SZ     256      // a NIC with its receives always queued needs room to breathe
#define MAX_DEV    16
#define MAX_PIPE   32
#define MAX_REQ    16
#define MAX_CFG    4
#define CFG_MAX    1024

#define W_HALT_US       32000ull
#define W_RESET_US    1000000ull
#define W_RUN_US        32000ull
#define W_OWN_US      1000000ull
#define W_PORT_US      200000ull
#define W_EVENT_US    1000000ull
#define W_BULK_MS        5000u
#define W_MSI_US       100000ull
#define W_ATTACH_US    200000ull

struct trb { uint32_t d[4]; };

struct ring {
    volatile uint32_t *trb;
    uint64_t phys;
    uint32_t enq;
    uint32_t cycle;
    uint32_t n;
    struct dma_buf buf;
};

struct usbpath {
    uint8_t  root_port;
    uint32_t route;
    uint8_t  depth;
    uint8_t  speed;
    uint8_t  tt_slot, tt_port;
    uint8_t  again;               // how many times this one has failed already
};

struct usbdev {
    int      used;
    uint8_t  slot, port, speed;
    uint16_t vendor, product, bcd;
    uint8_t  dev_class, if_class, if_sub, if_proto;
    uint8_t  max_dci, nconf, config;
    uint32_t claimed;
    const char *driver;
    struct ring ep0;
    struct dma_buf ctx;
    // the control transfer in flight, filled in by the event handler
    uint64_t ctl_data;
    volatile uint32_t ctl_cc, ctl_resid;
    volatile int ctl_done;
};

struct usb_pipe {
    int      used;
    struct usbdev *dev;
    uint8_t  dci, addr, type, depth;
    uint16_t mps;
    uint32_t bufsz;
    struct ring ring;
    struct dma_buf pool;
    uint8_t *buf[MAX_REQ];
    uint64_t bphys[MAX_REQ], trb[MAX_REQ];
    uint32_t len[MAX_REQ];
    volatile uint32_t got[MAX_REQ];
    volatile uint8_t  cc[MAX_REQ], done[MAX_REQ];
    uint32_t sub, head;           // transfers submitted, transfers reaped
    volatile uint32_t halted;     // the completion code that stopped it, 0 when fine
};

static struct {
    int present;
    int irq_ok;
    volatile uint32_t irqs;
    uint16_t pci_vendor, pci_device;
    uint64_t bar_phys;
    volatile const void *bar_virt;
    const char *why;
    uint32_t ports_powered;
    uint32_t ports_connected;
    uint32_t fail_reset, fail_slot, fail_addr, fail_desc;
    volatile void *cap;
    volatile void *op;
    volatile void *rt;
    volatile uint32_t *db;
    uint32_t maxslots, maxports;
    int      csz;

    struct dma_buf dcbaa_buf;
    volatile uint64_t *dcbaa;

    struct ring cmd;
    struct ring evt;
    uint32_t evt_cycle;
    uint32_t evt_deq;

    uint64_t cmd_trb;
    volatile uint32_t cmd_cc, cmd_slot;
    volatile int cmd_done;

    struct usbdev dev[MAX_DEV];
    int ndev;
} xh;

static struct usb_pipe pipes[MAX_PIPE];

static inline uint32_t cap_rd(uint32_t o)  { return mmio_read32(xh.cap, o); }
static inline uint32_t op_rd(uint32_t o)   { return mmio_read32(xh.op, o); }
static inline void     op_wr(uint32_t o, uint32_t v) { mmio_write32(xh.op, o, v); }
static inline void     rt_wr(uint32_t o, uint32_t v) { mmio_write32(xh.rt, 0x20 + o, v); }
static void op_wr64(uint32_t o, uint64_t v) { op_wr(o, (uint32_t)v); op_wr(o + 4, (uint32_t)(v >> 32)); }
static void rt_wr64(uint32_t o, uint64_t v) { rt_wr(o, (uint32_t)v); rt_wr(o + 4, (uint32_t)(v >> 32)); }

static uint32_t ctxsz(void) { return xh.csz ? 64 : 32; }

// One big lock for anything that waits on a command or EP0. Never taken from the interrupt.
static volatile int big;
static void lock(void)   { while (__atomic_exchange_n(&big, 1, __ATOMIC_ACQUIRE)) cpu_pause(); }
static void unlock(void) { __atomic_store_n(&big, 0, __ATOMIC_RELEASE); }

static int ring_init(struct ring *r, uint32_t n) {
    if (dma_alloc(n * 16, &r->buf) != 0) return -1;
    r->trb   = (volatile uint32_t *)r->buf.virt;
    r->phys  = r->buf.phys;
    r->enq   = 0;
    r->cycle = 1;
    r->n     = n;
    volatile uint32_t *l = r->trb + (n - 1) * 4;
    l[0] = (uint32_t)r->phys;
    l[1] = (uint32_t)(r->phys >> 32);
    l[2] = 0;
    l[3] = (TRB_LINK << 10) | (1u << 1);
    return 0;
}

static void ring_free(struct ring *r) {
    dma_free(&r->buf);
    r->trb = 0;
}

static uint64_t ring_push(struct ring *r, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3) {
    volatile uint32_t *t = r->trb + r->enq * 4;
    uint64_t addr = r->phys + r->enq * 16;
    t[0] = d0; t[1] = d1; t[2] = d2;
    __asm__ volatile("" ::: "memory");
    t[3] = (d3 & ~1u) | r->cycle;
    r->enq++;
    if (r->enq == r->n - 1) {
        volatile uint32_t *l = r->trb + (r->n - 1) * 4;
        l[3] = (l[3] & ~1u) | r->cycle;
        r->enq = 0;
        r->cycle ^= 1;
    }
    return addr;
}

static int ring_owns(const struct ring *r, uint64_t ptr) {
    return r->trb && ptr >= r->phys && ptr < r->phys + (uint64_t)r->n * 16;
}

static int evt_try(uint32_t *type, uint32_t *cc, uint32_t *resid, uint32_t *slot, uint64_t *ptr) {
    volatile uint32_t *e = xh.evt.trb + xh.evt_deq * 4;
    uint32_t d3 = e[3];
    if ((d3 & 1u) != xh.evt_cycle) return 0;
    *type  = (d3 >> 10) & 0x3F;
    *slot  = (d3 >> 24) & 0xFF;
    *cc    = (e[2] >> 24) & 0xFF;
    *resid = e[2] & 0x00FFFFFFu;
    *ptr   = (uint64_t)e[0] | ((uint64_t)e[1] << 32);
    xh.evt_deq++;
    if (xh.evt_deq == EVT_SZ) { xh.evt_deq = 0; xh.evt_cycle ^= 1; }
    rt_wr64(IR0_ERDP, (xh.evt.phys + xh.evt_deq * 16) | (1u << 3));
    return 1;
}

static void dispatch(uint32_t type, uint32_t cc, uint32_t resid, uint32_t slot, uint64_t ptr);

// Every event goes through here, from the interrupt or from whoever is waiting. Nobody steals.
static volatile int draining;
static void xhci_drain(void) {
    uint64_t f = irq_save();
    if (draining) { irq_restore(f); return; }
    draining = 1;
    uint32_t type, cc, resid, slot; uint64_t ptr;
    while (evt_try(&type, &cc, &resid, &slot, &ptr)) dispatch(type, cc, resid, slot, ptr);
    draining = 0;
    irq_restore(f);
}

static int wait_flag(volatile int *flag, uint64_t us) {
    uint64_t deadline = now_us() + us;
    for (;;) {
        int expired = now_us() >= deadline;
        xhci_drain();
        if (*flag) return 1;
        if (expired) return 0;
        cpu_pause();
    }
}

static int cmd_exec(uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t *out_slot) {
    uint64_t f = irq_save();
    xh.cmd_done = 0;
    xh.cmd_trb = ring_push(&xh.cmd, d0, d1, d2, d3);
    __asm__ volatile("" ::: "memory");
    xh.db[0] = 0;
    irq_restore(f);
    if (!wait_flag(&xh.cmd_done, W_EVENT_US)) return -1;
    if (out_slot) *out_slot = xh.cmd_slot;
    return (int)xh.cmd_cc;
}

// Get an endpoint moving again after a stall, an error or a timeout, skipping whatever was queued.
static void ep_recover(struct usbdev *d, uint8_t dci, struct ring *r, uint32_t cc) {
    uint32_t sd = ((uint32_t)dci << 16) | ((uint32_t)d->slot << 24);
    int halted = cc && cc != CC_STOPPED && cc != CC_STOPPED_LEN;
    if (!halted && cmd_exec(0, 0, 0, (TRB_STOP_EP << 10) | sd, NULL) == CC_CTX_STATE)
        halted = 1;
    if (halted)   // a stall resets the toggle on both ends; anything else keeps it (TSP)
        cmd_exec(0, 0, 0, (TRB_RESET_EP << 10) | sd | (cc == CC_STALL ? 0 : (1u << 9)), NULL);
    uint64_t deq = r->phys + (uint64_t)r->enq * 16;
    cmd_exec((uint32_t)deq | r->cycle, (uint32_t)(deq >> 32), 0, (TRB_SET_TR_DEQ << 10) | sd, NULL);
}

static int ctl(struct usbdev *d, uint8_t bm, uint8_t req, uint16_t value,
               uint16_t index, void *buf, uint16_t len) {
    struct dma_buf db;
    memset(&db, 0, sizeof db);
    int in = (bm & 0x80) != 0;
    if (len) {
        if (dma_alloc(len, &db) != 0) return -1;
        if (!in) memcpy(db.virt, buf, len);
    }
    uint32_t trt = len ? (in ? 3u : 2u) : 0u;
    struct ring *tr = &d->ep0;

    uint64_t f = irq_save();
    d->ctl_done = 0; d->ctl_cc = 0; d->ctl_resid = 0; d->ctl_data = 0;
    ring_push(tr, (uint32_t)bm | ((uint32_t)req << 8) | ((uint32_t)value << 16),
              (uint32_t)index | ((uint32_t)len << 16), 8,
              TRB_IDT | (TRB_SETUP << 10) | (trt << 16));
    if (len)   // ISP, so a short answer says how short it was
        d->ctl_data = ring_push(tr, (uint32_t)db.phys, (uint32_t)(db.phys >> 32), len,
                                TRB_ISP | (TRB_DATA << 10) | ((in ? 1u : 0u) << 16));
    ring_push(tr, 0, 0, 0, TRB_IOC | (TRB_STATUS << 10) | ((len && in) ? 0u : (1u << 16)));
    __asm__ volatile("" ::: "memory");
    xh.db[d->slot] = 1;
    irq_restore(f);

    int ok = wait_flag(&d->ctl_done, W_EVENT_US);
    uint32_t cc = d->ctl_cc;
    if (!ok || (cc != CC_SUCCESS && cc != CC_SHORT_PACKET)) {
        ep_recover(d, 1, tr, ok ? cc : 0);
        dma_free(&db);
        return -1;
    }
    uint32_t got = len > d->ctl_resid ? len - d->ctl_resid : 0;
    if (in && got) memcpy(buf, db.virt, got);
    dma_free(&db);
    return (int)got;
}

static int control_xfer(struct usbdev *d, uint8_t bm, uint8_t req, uint16_t value,
                        uint16_t index, void *buf, uint16_t len) {
    return ctl(d, bm, req, value, index, buf, len) < 0 ? -1 : 0;
}

static uint32_t mps0_for_speed(uint8_t speed) {
    switch (speed) {
        case 2:  return 8;
        case 1:  return 8;
        case 3:  return 64;
        case 4:  return 512;
        default: return 8;
    }
}

#define XECP_LEGACY     1u
#define LEGSUP_BIOS_OWN (1u << 16)
#define LEGSUP_OS_OWN   (1u << 24)
#define LEGCTL_SMI_ENABLES ((0x7u << 1) | (0xFFu << 5) | (0x7u << 17))
#define LEGCTL_SMI_EVENTS  (0x7u << 29)

static void take_ownership(uint32_t hcc1) {
    uint32_t off = ((hcc1 >> 16) & 0xFFFF) * 4;
    if (!off) return;

    volatile uint8_t *cap = (volatile uint8_t *)xh.cap + off;
    for (int guard = 0; guard < 64; guard++) {
        uint32_t w = *(volatile uint32_t *)cap;
        uint32_t id = w & 0xFF, next = (w >> 8) & 0xFF;

        if (id == XECP_LEGACY) {
            volatile uint32_t *legsup = (volatile uint32_t *)cap;
            volatile uint32_t *legctl = (volatile uint32_t *)(cap + 4);

            if (!(*legsup & LEGSUP_BIOS_OWN)) {
                *legctl = (*legctl & ~LEGCTL_SMI_ENABLES) | LEGCTL_SMI_EVENTS;
                return;
            }

            *legsup = *legsup | LEGSUP_OS_OWN;
            if (wait_until(!(*legsup & LEGSUP_BIOS_OWN), W_OWN_US)) {
                kprintf("[xhci] firmware handed the controller over\n");
            } else {
                *legsup = (*legsup | LEGSUP_OS_OWN) & ~LEGSUP_BIOS_OWN;
                kprintf("[xhci] firmware would not release the controller in "
                        "%u ms; taking it\n", (unsigned)(W_OWN_US / 1000));
            }
            *legctl = (*legctl & ~LEGCTL_SMI_ENABLES) | LEGCTL_SMI_EVENTS;
            return;
        }

        if (!next) return;
        cap += next * 4;
    }
}

static int port_reset(uint32_t p, int again) {
    uint32_t sc = op_rd(OP_PORTSC(p));
    if (!(sc & PORTSC_CCS)) return 0;

    if (!(sc & PORTSC_PP)) {
        op_wr(OP_PORTSC(p), portsc_neutral(sc) | PORTSC_PP);
        delay_us(20000);
        sc = op_rd(OP_PORTSC(p));
    }

    if ((sc & PORTSC_PED) && ((sc >> 10) & 0xF) >= 4 && !again) {   // USB 3 comes up by itself
        op_wr(OP_PORTSC(p), portsc_neutral(sc) | (sc & PORTSC_RW1CS));
        delay_us(W_RECOVERY_US);
        return 1;
    }

    op_wr(OP_PORTSC(p), portsc_neutral(sc) | PORTSC_PR);
    uint64_t deadline = now_us() + W_PORT_US;
    for (;;) {
        int expired = now_us() >= deadline;
        uint32_t s = op_rd(OP_PORTSC(p));
        if (s & PORTSC_PRC) {
            op_wr(OP_PORTSC(p), portsc_neutral(s) | PORTSC_PRC);
            if (!(s & PORTSC_PED)) {
                kprintf("[xhci] port %u: reset finished but the port did not "
                        "enable (portsc 0x%x)\n", p + 1, s);
                xh.fail_reset++;
                return 0;
            }
            delay_us(((s >> 10) & 0xF) < 3 ? W_SLOW_US : W_RECOVERY_US);
            return 1;
        }
        if (expired) {
            kprintf("[xhci] port %u: reset did not complete in %u ms "
                    "(portsc 0x%x)\n", p + 1, (unsigned)(W_PORT_US / 1000), s);
            xh.fail_reset++;
            return 0;
        }
        cpu_pause();
    }
}

// Add endpoints to a configured slot. The slot context is copied from the device's own, so
// a device behind a hub keeps its route string.
struct epcfg { uint8_t dci; uint32_t c0, c1, c4; uint64_t ring; };

static int config_eps(struct usbdev *d, const struct epcfg *e, int n) {
    uint32_t entries = d->max_dci;
    for (int i = 0; i < n; i++) if (e[i].dci > entries) entries = e[i].dci;

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * 33, &inctx) != 0) return -1;
    volatile uint32_t *icc  = (volatile uint32_t *)inctx.virt;
    volatile uint32_t *sctx = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz());
    const volatile uint32_t *out = (const volatile uint32_t *)d->ctx.virt;
    icc[1] = 1u;
    for (int i = 0; i < 3; i++) sctx[i] = out[i];
    sctx[0] = (sctx[0] & ~(0x1Fu << 27)) | (entries << 27);
    for (int i = 0; i < n; i++) {
        volatile uint32_t *ep = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz() * (e[i].dci + 1));
        icc[1] |= 1u << e[i].dci;
        ep[0] = e[i].c0;
        ep[1] = e[i].c1;
        ep[2] = (uint32_t)e[i].ring | 1u;
        ep[3] = (uint32_t)(e[i].ring >> 32);
        ep[4] = e[i].c4;
    }
    int cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                      (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL);
    dma_free(&inctx);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] slot %u: configure endpoint failed (cc=%d)\n", d->slot, cc);
        return -1;
    }
    d->max_dci = (uint8_t)entries;
    return 0;
}

static int get_config(struct usbdev *d, uint8_t index, uint8_t *buf, uint16_t cap) {
    if (cap < 9 || control_xfer(d, 0x80, 6, 0x0200 | index, 0, buf, 9) != 0) return -1;
    uint16_t total = (uint16_t)buf[2] | ((uint16_t)buf[3] << 8);
    if (total > cap) {
        kprintf("[xhci] slot %u: %u-byte configuration truncated to %u\n", d->slot, total, cap);
        total = cap;
    }
    if (total > 9 && control_xfer(d, 0x80, 6, 0x0200 | index, 0, buf, total) != 0) return -1;
    return total;
}

static int hid_attach(struct usbdev *d, const uint8_t *cfg, uint16_t total);
static void hub_attach(struct usbdev *d, const uint8_t *cfg, const struct usbpath *path);
static void bind_drivers(struct usbdev *d, int ncfg, const uint16_t *lens);
static int enumerate_device(const struct usbpath *path);

static uint8_t cfgbuf[MAX_CFG][CFG_MAX];

// Not everything answers the first time it's asked.
static void enumerate_port(uint32_t p) {
    for (int go = 0; go < USB_TRIES; go++) {
        if (go) delay_us(100000);
        if (!(op_rd(OP_PORTSC(p)) & PORTSC_CCS)) return;
        if (!port_reset(p, go)) continue;
        struct usbpath path;
        memset(&path, 0, sizeof path);
        path.root_port = (uint8_t)(p + 1);
        path.speed     = (uint8_t)((op_rd(OP_PORTSC(p)) >> 10) & 0xF);
        path.again     = (uint8_t)go;
        if (enumerate_device(&path)) return;
        kprintf("[xhci] port %u: that didn't work, try %d of %d\n", p + 1, go + 1, USB_TRIES);
    }
}

static int give_up(struct usbdev *d) {
    cmd_exec(0, 0, 0, (TRB_DISABLE_SLOT << 10) | ((uint32_t)d->slot << 24), NULL);
    xh.dcbaa[d->slot] = 0;
    dma_free(&d->ep0.buf);
    dma_free(&d->ctx);
    memset(d, 0, sizeof *d);
    return 0;
}

// 0 means it's worth another go.
static int enumerate_device(const struct usbpath *path) {
    uint32_t p = (uint32_t)path->root_port - 1;
    uint8_t speed = path->speed;
    if (xh.ndev >= MAX_DEV) {
        kprintf("[xhci] port %u: already %d devices; no room for another\n", p + 1, MAX_DEV);
        return 1;
    }

    uint32_t slot = 0;
    int cc = cmd_exec(0, 0, 0, (TRB_ENABLE_SLOT << 10), &slot);
    if (cc != CC_SUCCESS || slot == 0 || slot > xh.maxslots) {
        kprintf("[xhci] port %u: enable slot failed (cc=%u)\n", p + 1, cc);
        xh.fail_slot++;
        return 0;
    }

    struct usbdev *d = &xh.dev[xh.ndev];
    memset(d, 0, sizeof *d);
    d->slot = (uint8_t)slot; d->port = (uint8_t)(p + 1); d->speed = speed;
    d->max_dci = 1;
    if (dma_alloc(ctxsz() * 32, &d->ctx) != 0) return give_up(d);
    xh.dcbaa[slot] = d->ctx.phys;
    if (ring_init(&d->ep0, RING_SZ) != 0) return give_up(d);
    struct ring *tr = &d->ep0;

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * 3, &inctx) != 0) return give_up(d);
    volatile uint32_t *icc  = (volatile uint32_t *)inctx.virt;
    volatile uint32_t *sctx = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz());
    volatile uint32_t *ep0  = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz() * 2);
    icc[1] = 0x3;
    sctx[0] = path->route | ((uint32_t)speed << 20) | (1u << 27);
    sctx[1] = ((uint32_t)path->root_port) << 16;
    if (path->tt_slot)
        sctx[2] = (uint32_t)path->tt_slot | ((uint32_t)path->tt_port << 8);
    uint32_t mps = mps0_for_speed(speed);
    ep0[1] = (4u << 3) | (3u << 1) | (mps << 16);
    ep0[2] = (uint32_t)(tr->phys) | 1u;
    ep0[3] = (uint32_t)(tr->phys >> 32);
    ep0[4] = 8;

    // Some old keyboards won't take an address from somebody who hasn't asked who they are first
    if (path->again) {
        uint8_t who[8]; memset(who, 0, sizeof who);
        cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                      (TRB_ADDRESS_DEV << 10) | ADDRESS_LATER | (slot << 24), NULL);
        int told = cc == CC_SUCCESS && control_xfer(d, 0x80, 6, 0x0100, 0, who, 8) == 0;
        kprintf("[xhci] port %u slot %u: asked before the address, %s\n", p + 1, slot, told ? "it answered" : "no answer");
        if (told && speed < 3 && who[7] >= 8 && who[7] <= 64) mps = who[7];
        if (path->again > 1 && !path->depth && !port_reset(p, 1)) { dma_free(&inctx); return give_up(d); }
        uint64_t at = tr->phys + (uint64_t)tr->enq * 16;   // the ring has moved on since
        ep0[1] = (4u << 3) | (3u << 1) | (mps << 16);
        ep0[2] = (uint32_t)at | tr->cycle;
        ep0[3] = (uint32_t)(at >> 32);
    }

    cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                  (TRB_ADDRESS_DEV << 10) | (slot << 24), NULL);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] port %u slot %u: address device failed (cc=%u)\n", p + 1, slot, cc);
        xh.fail_addr++;
        dma_free(&inctx);
        return give_up(d);
    }

    delay_us(W_ADDRESS_US);
    uint8_t desc[18]; memset(desc, 0, sizeof desc);
    if (control_xfer(d, 0x80, 6, 0x0100, 0, desc, 8) != 0) {
        kprintf("[xhci] port %u slot %u: get device descriptor failed\n", p + 1, slot);
        xh.fail_desc++;
        dma_free(&inctx);
        return give_up(d);
    }

    uint32_t real_mps0 = speed == 4 ? (1u << desc[7]) : desc[7];
    if (real_mps0 && real_mps0 != mps) {
        memset(inctx.virt, 0, ctxsz() * 3);
        icc[1] = 0x2;
        ep0[1] = (4u << 3) | (3u << 1) | (real_mps0 << 16);
        ep0[2] = (uint32_t)(tr->phys) | 1u;
        ep0[3] = (uint32_t)(tr->phys >> 32);
        ep0[4] = 8;
        if (cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                     (TRB_EVAL_CTX << 10) | (slot << 24), NULL) != CC_SUCCESS)
            kprintf("[xhci] port %u slot %u: EP0 packet size %u -> %u refused\n",
                    p + 1, slot, mps, real_mps0);
    }
    dma_free(&inctx);

    if (control_xfer(d, 0x80, 6, 0x0100, 0, desc, 18) != 0) {
        kprintf("[xhci] port %u slot %u: get device descriptor failed\n", p + 1, slot);
        return give_up(d);
    }

    d->used = 1;
    d->dev_class = desc[4];
    d->vendor  = (uint16_t)desc[8]  | ((uint16_t)desc[9]  << 8);
    d->product = (uint16_t)desc[10] | ((uint16_t)desc[11] << 8);
    d->bcd     = (uint16_t)desc[12] | ((uint16_t)desc[13] << 8);
    d->nconf   = desc[17];

    int ncfg = d->nconf ? (d->nconf > MAX_CFG ? MAX_CFG : d->nconf) : 1;
    uint16_t lens[MAX_CFG];
    for (int c = 0; c < ncfg; c++) {
        int n = get_config(d, (uint8_t)c, cfgbuf[c], CFG_MAX);
        lens[c] = n > 0 ? (uint16_t)n : 0;
    }
    const uint8_t *cfg = cfgbuf[0];
    uint16_t total = lens[0];
    for (uint32_t i = 0; i + 7 < total; ) {
        uint8_t blen = cfg[i];
        if (blen == 0) break;
        if (cfg[i + 1] == 4) {
            d->if_class = cfg[i + 5];
            d->if_sub   = cfg[i + 6];
            d->if_proto = cfg[i + 7];
            break;
        }
        i += blen;
    }

    const char *kind = "device";
    uint8_t kc = d->dev_class ? d->dev_class : d->if_class;
    if (kc == 3) kind = "HID";
    else if (kc == 8) kind = "mass-storage";
    else if (kc == 9) kind = "hub";
    else if (kc == 2 || kc == 0xEF) kind = "comm";
    else if (kc == 0xFF) kind = "vendor";
    kprintf("[xhci] port %u slot %u: %s %x:%x class %x speed %u\n",
            p + 1, slot, kind, d->vendor, d->product, kc, speed);
    xh.ndev++;

    if (total == 0) {
        kprintf("[xhci] slot %u: no configuration descriptor; left alone\n", slot);
        return 1;
    }

    if (kc == 9) { hub_attach(d, cfg, path); return 1; }
    // A keyboard can live inside something that calls itself a composite device.
    int hid = 0;
    for (uint32_t i = 0; i + 8 < total && cfg[i]; i += cfg[i])
        if (cfg[i + 1] == 4 && cfg[i + 5] == 3) hid = 1;
    if (!hid || kc != 3) bind_drivers(d, ncfg, lens);
    for (int c = 0; c < ncfg && hid; c++)
        if (!d->config || cfgbuf[c][5] == d->config) { hid_attach(d, cfgbuf[c], lens[c]); break; }
    if (!d->driver && !hid && kc != 8)
        kprintf("[xhci] slot %u: no driver for %x:%x\n", d->slot, d->vendor, d->product);
    return 1;
}

// Class drivers, in order of preference. Within a driver, earlier ids win.
static const struct usb_driver *const usb_drivers[] = { &usbstor_driver, &usbnet_driver, &usbserial_driver };
#define NDRV ((int)(sizeof usb_drivers / sizeof usb_drivers[0]))

static int id_hit(const struct usb_id *id, const struct usbdev *d, const uint8_t *ifd) {
    return (id->vendor  == USB_ANY  || id->vendor  == d->vendor)  &&
           (id->product == USB_ANY  || id->product == d->product) &&
           (id->cls     == USB_ANY8 || id->cls     == ifd[5])     &&
           (id->sub     == USB_ANY8 || id->sub     == ifd[6])     &&
           (id->proto   == USB_ANY8 || id->proto   == ifd[7]);
}

// The next alternate-0 interface descriptor at or after *at, or 0.
static const uint8_t *next_iface(const uint8_t *cfg, uint16_t len, uint32_t *at) {
    while (*at + 8 < len && cfg[*at]) {
        const uint8_t *x = cfg + *at;
        *at += x[0];
        if (x[1] == 4 && x[3] == 0) return x;
    }
    return 0;
}

static void bind_drivers(struct usbdev *d, int ncfg, const uint16_t *lens) {
    // Pick the configuration the best driver likes: a usb-net offers RNDIS first and ECM second,
    // and ECM is the nicer one to speak.
    int pick = -1;
    for (int k = 0; k < NDRV && pick < 0; k++)
        for (int j = 0; j < usb_drivers[k]->nids && pick < 0; j++)
            for (int c = 0; c < ncfg && pick < 0; c++) {
                uint32_t at = 0; const uint8_t *x;
                while ((x = next_iface(cfgbuf[c], lens[c], &at)) != 0)
                    if (id_hit(&usb_drivers[k]->ids[j], d, x)) { pick = c; break; }
            }
    if (pick < 0) {
        if ((d->dev_class ? d->dev_class : d->if_class) == 8)
            kprintf("[xhci] slot %u: mass storage subclass %x proto %x is not "
                    "bulk-only SCSI; left alone\n", d->slot, d->if_sub, d->if_proto);
        return;
    }

    const uint8_t *cfg = cfgbuf[pick];
    uint16_t len = lens[pick];
    if (control_xfer(d, 0x00, 9, cfg[5], 0, NULL, 0) != 0) {
        kprintf("[xhci] slot %u: set configuration %u failed\n", d->slot, cfg[5]);
        return;
    }
    d->config = cfg[5];
    if (ncfg > 1)
        kprintf("[xhci] slot %u: configuration %u of %u\n", d->slot, cfg[5], ncfg);

    uint32_t at = 0; const uint8_t *x;
    while ((x = next_iface(cfg, len, &at)) != 0) {
        uint8_t num = x[2];
        if (num < 32 && (d->claimed & (1u << num))) continue;
        struct usb_iface f;
        f.dev = d; f.vendor = d->vendor; f.product = d->product; f.bcd = d->bcd;
        f.num = num; f.cls = x[5]; f.sub = x[6]; f.proto = x[7];
        f.nifaces = cfg[4]; f.config = cfg[5];
        f.cfg = cfg; f.cfglen = len; f.at = (uint16_t)(x - cfg);
        int taken = 0;
        for (int k = 0; k < NDRV && !taken; k++)
            for (int j = 0; j < usb_drivers[k]->nids; j++) {
                if (!id_hit(&usb_drivers[k]->ids[j], d, x)) continue;
                if (usb_drivers[k]->probe(&f, &usb_drivers[k]->ids[j]) == 0) {
                    usb_claim(d, num, usb_drivers[k]->name);
                    taken = 1;
                }
                break;
            }
    }
}

#define MAX_HID 16

struct hidkbd {
    int            used;
    uint8_t        slot, dci;
    uint8_t        ep_addr;
    uint16_t       rptlen;
    struct ring    tr;
    struct usbdev *dev;
    struct dma_buf rpt;
    volatile uint32_t halted;
    volatile uint32_t reports;
    int            x, y;      // where a tablet last pointed
    struct hidmap  map;       // what its reports look like
};
static struct hidkbd hidk[MAX_HID];
static int nhid;

// HID usage to set-1 scancode, 0x80 meaning "E0 first".
static const uint8_t hid_sc[0x68] = {
    [0x04]=0x1E,[0x05]=0x30,[0x06]=0x2E,[0x07]=0x20,[0x08]=0x12,[0x09]=0x21,
    [0x0A]=0x22,[0x0B]=0x23,[0x0C]=0x17,[0x0D]=0x24,[0x0E]=0x25,[0x0F]=0x26,
    [0x10]=0x32,[0x11]=0x31,[0x12]=0x18,[0x13]=0x19,[0x14]=0x10,[0x15]=0x13,
    [0x16]=0x1F,[0x17]=0x14,[0x18]=0x16,[0x19]=0x2F,[0x1A]=0x11,[0x1B]=0x2D,
    [0x1C]=0x15,[0x1D]=0x2C,
    [0x1E]=0x02,[0x1F]=0x03,[0x20]=0x04,[0x21]=0x05,[0x22]=0x06,[0x23]=0x07,
    [0x24]=0x08,[0x25]=0x09,[0x26]=0x0A,[0x27]=0x0B,
    [0x28]=0x1C,[0x29]=0x01,[0x2A]=0x0E,[0x2B]=0x0F,[0x2C]=0x39,
    [0x2D]=0x0C,[0x2E]=0x0D,[0x2F]=0x1A,[0x30]=0x1B,[0x31]=0x2B,
    [0x33]=0x27,[0x34]=0x28,[0x35]=0x29,[0x36]=0x33,[0x37]=0x34,[0x38]=0x35,
    [0x39]=0x3A,
    [0x3A]=0x3B,[0x3B]=0x3C,[0x3C]=0x3D,[0x3D]=0x3E,[0x3E]=0x3F,[0x3F]=0x40,
    [0x40]=0x41,[0x41]=0x42,[0x42]=0x43,[0x43]=0x44,[0x44]=0x57,[0x45]=0x58,
    [0x32]=0x2B,[0x46]=0xB7,[0x47]=0x46,[0x48]=0xC5,[0x49]=0xD2,[0x4A]=0xC7,[0x4B]=0xC9,[0x4C]=0xD3,[0x4D]=0xCF,[0x4E]=0xD1,
    [0x53]=0x45,[0x54]=0xB5,[0x55]=0x37,[0x56]=0x4A,[0x57]=0x4E,[0x58]=0x9C,[0x59]=0x4F,[0x5A]=0x50,[0x5B]=0x51,[0x5C]=0x4B,[0x5D]=0x4C,[0x5E]=0x4D,
    [0x5F]=0x47,[0x60]=0x48,[0x61]=0x49,[0x62]=0x52,[0x63]=0x53,[0x64]=0x56,[0x65]=0xDD,
    [0x4F]=0xCD,[0x50]=0xCB,[0x51]=0xD0,[0x52]=0xC8,
};
static const uint8_t hid_mod_sc[8] = { 0x1D, 0x2A, 0x38, 0xDB, 0x9D, 0x36, 0xB8, 0xDC };

// The same way in as every other keyboard, so shortcuts and layouts work on this one too.
static void hid_key(uint8_t usage, int down) {
    static const uint8_t vol[3] = { 0xA0, 0xB0, 0xAE }, play[4] = { 0xA2, 0, 0x90, 0x99 };
    uint8_t sc = usage < sizeof hid_sc ? hid_sc[usage]
               : usage >= 0xE0 && usage < 0xE8 ? hid_mod_sc[usage - 0xE0]
               : usage >= 0x7F && usage < 0x82 ? vol[usage - 0x7F]
               : usage >= 0xE8 && usage < 0xEC ? play[usage - 0xE8] : 0;
    if (sc) kbd_feed_set1((uint8_t)((sc & 0x7F) | (down ? 0 : 0x80)), sc >> 7);
}

static uint32_t ep_interval(uint8_t speed, uint8_t binterval) {
    if (speed == 3 || speed == 4) {
        int v = (int)binterval - 1;
        if (v < 0)  v = 0;
        if (v > 15) v = 15;
        return (uint32_t)v;
    }
    int frames = binterval ? binterval : 1;
    int v = 3;
    while (v < 10 && (1 << (v - 3)) < frames) v++;
    return (uint32_t)v;
}

static void hid_arm(struct hidkbd *h) {
    ring_push(&h->tr, (uint32_t)h->rpt.phys, (uint32_t)(h->rpt.phys >> 32), h->rptlen,
              (TRB_NORMAL << 10) | TRB_IOC);
    __asm__ volatile("" ::: "memory");
    xh.db[h->slot] = h->dci;
}

// The boot protocol, described the way devices describe their own. For the ones that can't.
static const uint8_t boot_kbd[] = {
    0x05,1, 0x09,6, 0xA1,1, 0x05,7, 0x15,0, 0x25,1, 0x19,0xE0, 0x29,0xE7, 0x75,1, 0x95,8, 0x81,2,
    0x75,8, 0x95,1, 0x81,1, 0x26,0xFF,0, 0x19,0, 0x2A,0xFF,0, 0x95,6, 0x81,0, 0xC0 };
static const uint8_t boot_mouse[] = {
    0x05,1, 0x09,2, 0xA1,1, 0x05,9, 0x15,0, 0x25,1, 0x19,1, 0x29,3, 0x75,1, 0x95,3, 0x81,2, 0x95,5, 0x81,1,
    0x05,1, 0x15,0x81, 0x25,0x7F, 0x09,0x30, 0x09,0x31, 0x09,0x38, 0x75,8, 0x95,3, 0x81,6, 0xC0 };

// Asking for the boot protocol and hoping isn't enough: plenty of devices say yes and carry on as before.
// So let each one speak the way it describes, and read it that way.
static int hid_iface(struct usbdev *d, const uint8_t *cfg, uint16_t total, uint32_t at) {
    static uint8_t rd[4096];
    uint8_t iface = cfg[at + 2], proto = cfg[at + 7];
    uint8_t epaddr = 0, binterval = 1;
    uint32_t mps = 8, rlen = 0;
    if (nhid >= MAX_HID) return 0;

    for (uint32_t i = at + cfg[at]; i + 6 < total && cfg[i] && cfg[i + 1] != 4; i += cfg[i]) {
        if (cfg[i + 1] == 0x21 && i + 8 < total && cfg[i + 6] == 0x22)
            rlen = cfg[i + 7] | (uint32_t)cfg[i + 8] << 8;
        if (cfg[i + 1] == 5 && !epaddr && (cfg[i + 2] & 0x80) && (cfg[i + 3] & 3) == 3) {
            epaddr = cfg[i + 2];
            mps = (cfg[i + 4] | (uint32_t)cfg[i + 5] << 8) & 0x7FF;
            binterval = cfg[i + 6];
        }
    }
    uint8_t dci = (uint8_t)((epaddr & 0x0F) * 2 + 1);
    if (dci < 3) {
        kprintf("[xhci] slot %u iface %u: no interrupt-IN endpoint\n", d->slot, iface);
        return 0;
    }
    if (mps < 8) mps = 8;
    if (mps > 1024) mps = 1024;

    struct hidkbd *h = &hidk[nhid];
    memset(h, 0, sizeof *h);
    if (rlen > sizeof rd) rlen = sizeof rd;
    int got = rlen ? ctl(d, 0x81, 6, 0x2200, iface, rd, (uint16_t)rlen) : 0, boot = 0;
    if (got <= 0 || !hid_learn(rd, got, &h->map) || h->map.bytes > 1024) {
        if (proto != 1 && proto != 2) return 0;
        boot = 1;
        hid_learn(proto == 1 ? boot_kbd : boot_mouse, proto == 1 ? sizeof boot_kbd : sizeof boot_mouse, &h->map);
    }
    struct hidmap *m = &h->map;

    if (ring_init(&h->tr, RING_SZ) != 0) return 0;
    if (dma_alloc(2048, &h->rpt) != 0) return 0;
    h->rptlen = (uint16_t)(((uint32_t)m->bytes + mps - 1) / mps * mps);   // whole packets, or a long one overruns

    struct epcfg e = { dci, ep_interval(d->speed, binterval) << 16,
                       (7u << 3) | (3u << 1) | (mps << 16), (mps << 16) | mps, h->tr.phys };
    if (config_eps(d, &e, 1) != 0) return 0;

    // The firmware left it on the simple protocol, and not every keyboard forgets that in a reset.
    if (boot || cfg[at + 6] == 1) control_xfer(d, 0x21, 0x0B, !boot, iface, NULL, 0);
    control_xfer(d, 0x21, 0x0A, 0, iface, NULL, 0);

    h->slot = d->slot; h->dci = dci; h->ep_addr = epaddr; h->dev = d;
    h->used = 1;
    if (!d->driver) d->driver = "hid";
    nhid++;
    hid_arm(h);
    kprintf("[xhci] slot %u iface %u: %s%s%s armed on DCI %u (%u-byte reports%s)\n", d->slot, iface,
            m->keys ? "keyboard" : "", m->keys && m->ptr ? " and " : "",
            !m->ptr ? "" : m->absolute ? "absolute pointer" : "mouse", dci, m->bytes,
            boot ? ", boot protocol" : "");
    return 1;
}

static int hid_attach(struct usbdev *d, const uint8_t *cfg, uint16_t total) {
    if (d->config != cfg[5]) {
        if (d->config || control_xfer(d, 0x00, 9, cfg[5], 0, NULL, 0) != 0) {
            kprintf("[xhci] slot %u: set configuration %u failed\n", d->slot, cfg[5]);
            return 0;
        }
        d->config = cfg[5];
    }
    int armed = 0, seen = 0;
    for (uint32_t i = 0; i + 8 < total && cfg[i]; i += cfg[i]) {
        if (cfg[i + 1] != 4 || cfg[i + 5] != 3 || cfg[i + 3]) continue;
        seen++;
        armed += hid_iface(d, cfg, total, i);
    }
    if (!armed)
        kprintf("[xhci] slot %u: %d HID interface%s, none of them a usable "
                "keyboard or mouse\n", d->slot, seen, seen == 1 ? "" : "s");
    return armed;
}

#define HUB_DESC_TYPE      0x29
#define HUB_PORT_CONNECTION 0
#define HUB_PORT_ENABLE     1
#define HUB_PORT_RESET      4
#define HUB_PORT_POWER      8
#define HUB_C_PORT_CONNECTION 16
#define HUB_C_PORT_RESET      20
#define MAX_HUB_DEPTH       5

static int hub_set_port_feature(struct usbdev *d, uint16_t feat, uint16_t port) {
    return control_xfer(d, 0x23, 3, feat, port, NULL, 0);
}
static int hub_clear_port_feature(struct usbdev *d, uint16_t feat, uint16_t port) {
    return control_xfer(d, 0x23, 1, feat, port, NULL, 0);
}
static int hub_port_status(struct usbdev *d, uint16_t port, uint16_t *status, uint16_t *change) {
    uint8_t st[4];
    if (control_xfer(d, 0xA3, 0, 0, port, st, 4) != 0) return -1;
    if (status) *status = (uint16_t)st[0] | ((uint16_t)st[1] << 8);
    if (change) *change = (uint16_t)st[2] | ((uint16_t)st[3] << 8);
    return 0;
}

static int hub_go;   // which try this is

static uint8_t hub_port_speed(uint16_t status) {
    if (status & (1u << 9))  return 2;
    if (status & (1u << 10)) return 3;
    return 1;
}

static int hub_port(struct usbdev *d, const struct usbpath *path, uint16_t port) {
    uint16_t status = 0, change = 0;
    if (hub_set_port_feature(d, HUB_PORT_RESET, port) != 0) return 0;
    int ok = 0;
    uint64_t deadline = now_us() + W_PORT_US;
    for (;;) {
        int expired = now_us() >= deadline;
        if (hub_port_status(d, port, &status, &change) == 0 &&
            (change & (1u << HUB_PORT_RESET))) { ok = 1; break; }
        if (expired) break;
        delay_us(2000);
    }
    if (!ok) {
        kprintf("[xhci] slot %u port %u: reset did not finish\n", d->slot, port);
        xh.fail_reset++;
        return 0;
    }
    hub_clear_port_feature(d, HUB_C_PORT_RESET, port);
    delay_us(W_SLOW_US);
    if (hub_port_status(d, port, &status, 0) != 0) return 0;
    if (!(status & (1u << HUB_PORT_ENABLE))) return 0;

    struct usbpath below;
    memset(&below, 0, sizeof below);
    below.root_port = path->root_port;
    below.again     = (uint8_t)hub_go;
    below.depth     = (uint8_t)(path->depth + 1);
    below.route     = path->route | ((uint32_t)(port & 0xF) << (4 * path->depth));
    below.speed     = d->speed >= 4 ? d->speed : hub_port_speed(status);
    if (below.speed < 3 && d->speed == 3) {
        below.tt_slot = d->slot;
        below.tt_port = (uint8_t)port;
    } else {
        below.tt_slot = path->tt_slot;
        below.tt_port = path->tt_port;
    }
    return enumerate_device(&below);
}
static void hub_child(struct usbdev *d, const struct usbpath *path, uint16_t port) {
    for (int go = 0; go < USB_TRIES; go++) {
        if (go) delay_us(100000);
        hub_go = go;
        if (hub_port(d, path, port)) return;
        kprintf("[xhci] slot %u port %u: that didn't work, try %d of %d\n", d->slot, port, go + 1, USB_TRIES);
    }
}

static void hub_attach(struct usbdev *d, const uint8_t *cfg, const struct usbpath *path) {
    if (path->depth >= MAX_HUB_DEPTH) {
        kprintf("[xhci] slot %u: hub is %u tiers down; the route string has "
                "room for %u\n", d->slot, path->depth + 1, MAX_HUB_DEPTH);
        return;
    }

    // QEMU's hub doesn't mind, a real one ignores everything on its ports until somebody says this
    if (control_xfer(d, 0x00, 9, cfg[5], 0, NULL, 0) != 0) {
        kprintf("[xhci] slot %u: the hub won't be switched on\n", d->slot);
        return;
    }
    d->config = cfg[5];
    int fast = d->speed >= 4;
    if (fast) control_xfer(d, 0x20, 12, path->depth, 0, NULL, 0);   // a USB 3 hub wants to know how far down it is

    uint8_t hd[12];
    memset(hd, 0, sizeof hd);   // the length depends on how many ports it has, and it says how much it gave
    if (ctl(d, 0xA0, 6, (uint16_t)((fast ? 0x2A : HUB_DESC_TYPE) << 8), 0, hd, fast ? 12 : 9) < 7) {
        kprintf("[xhci] slot %u: hub descriptor unreadable\n", d->slot);
        return;
    }
    uint8_t nports = hd[2];
    uint32_t pwr_good_us = (uint32_t)hd[5] * 2000u * 2u;
    if (pwr_good_us < 20000u)  pwr_good_us = 20000u;
    if (pwr_good_us > 1000000u) pwr_good_us = 1000000u;
    if (nports == 0 || nports > 15) {
        kprintf("[xhci] slot %u: hub claims %u ports\n", d->slot, nports);
        return;
    }

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * 2, &inctx) != 0) return;
    memset(inctx.virt, 0, ctxsz() * 2);
    volatile uint32_t *icc  = (volatile uint32_t *)inctx.virt;
    volatile uint32_t *sctx = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz());
    icc[1] = 1u;
    sctx[0] = path->route | ((uint32_t)d->speed << 20) | (1u << 26) |
              ((uint32_t)d->max_dci << 27);
    sctx[1] = ((uint32_t)path->root_port << 16) | ((uint32_t)nports << 24);
    if (path->tt_slot)
        sctx[2] = (uint32_t)path->tt_slot | ((uint32_t)path->tt_port << 8);
    if (d->speed == 3)
        sctx[2] |= (uint32_t)((hd[3] >> 5) & 0x3) << 16;
    int cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                      (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL);
    dma_free(&inctx);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] slot %u: the controller would not accept it as a hub "
                "(cc=%d)\n", d->slot, cc);
        return;
    }
    d->driver = "hub";

    kprintf("[xhci] slot %u: hub with %u ports, power good in %u ms\n",
            d->slot, nports, pwr_good_us / 1000);

    for (uint16_t port = 1; port <= nports; port++)
        hub_set_port_feature(d, HUB_PORT_POWER, port);
    delay_us(pwr_good_us);

    for (uint16_t port = 1; port <= nports; port++) {
        uint16_t status = 0, change = 0;
        if (hub_port_status(d, port, &status, &change) != 0) continue;
        if (change & (1u << 0))
            hub_clear_port_feature(d, HUB_C_PORT_CONNECTION, port);
        if (!(status & (1u << HUB_PORT_CONNECTION))) continue;

        hub_child(d, path, port);
    }
}

static void hid_report(struct hidkbd *h, const uint8_t *r, int got) {
    struct hid_move mv;
    hid_feed(&h->map, r, got, hid_key, &mv);
    if (!mv.any) return;
    if (mv.absolute) {
        int w = (int)fb_width(), hgt = (int)fb_height();
        h->x = (int)((int64_t)mv.x * (w > 1 ? w - 1 : 1) / 32767);
        h->y = (int)((int64_t)mv.y * (hgt > 1 ? hgt - 1 : 1) / 32767);
        mv.x = h->x - mouse_x(); mv.y = h->y - mouse_y();
    }
    mouse_inject(mv.x, mv.y, mv.buttons, -mv.wheel);   // USB counts up as up, PS/2 counts it as down
}

static int hid_event(uint64_t ptr, uint32_t cc, uint32_t resid) {
    for (int k = 0; k < nhid; k++) {
        struct hidkbd *h = &hidk[k];
        if (!h->used || !ring_owns(&h->tr, ptr)) continue;

        if (cc != CC_SUCCESS && cc != CC_SHORT_PACKET) {
            h->halted = cc;
            return 1;
        }

        h->reports++;
        uint32_t got = h->rptlen > resid ? h->rptlen - resid : 0;
        hid_report(h, (const uint8_t *)h->rpt.virt, (int)got);
        hid_arm(h);
        return 1;
    }
    return 0;
}

static int pipe_event(uint64_t ptr, uint32_t cc, uint32_t resid) {
    for (int i = 0; i < MAX_PIPE; i++) {
        struct usb_pipe *p = &pipes[i];
        if (!p->used || !ring_owns(&p->ring, ptr)) continue;
        for (uint32_t k = p->head; k != p->sub; k++) {
            uint32_t s = k % p->depth;
            if (p->trb[s] != ptr || p->done[s]) continue;
            p->got[s] = p->len[s] > resid ? p->len[s] - resid : 0;
            p->cc[s]  = (uint8_t)cc;
            __asm__ volatile("" ::: "memory");
            p->done[s] = 1;
            if (cc != CC_SUCCESS && cc != CC_SHORT_PACKET && cc != CC_STOPPED && cc != CC_STOPPED_LEN)
                p->halted = cc;
            break;
        }
        return 1;
    }
    return 0;
}

static void dispatch(uint32_t type, uint32_t cc, uint32_t resid, uint32_t slot, uint64_t ptr) {
    if (type == TRB_CMD_EVENT) {
        if (ptr == xh.cmd_trb) { xh.cmd_cc = cc; xh.cmd_slot = slot; xh.cmd_done = 1; }
        return;
    }
    if (type != TRB_TR_EVENT) return;
    for (int i = 0; i < MAX_DEV; i++) {
        struct usbdev *d = &xh.dev[i];
        if (!ring_owns(&d->ep0, ptr)) continue;
        if (ptr == d->ctl_data && d->ctl_data) {
            d->ctl_resid = resid;
            if (cc == CC_SUCCESS || cc == CC_SHORT_PACKET) return;   // the status stage still follows
        }
        d->ctl_cc = cc;
        __asm__ volatile("" ::: "memory");
        d->ctl_done = 1;
        return;
    }
    if (pipe_event(ptr, cc, resid)) return;
    hid_event(ptr, cc, resid);
}

static void xhci_irq(struct registers *r) {
    (void)r;
    xh.irqs++;
    op_wr(OP_USBSTS, USBSTS_EINT);
    rt_wr(IR0_IMAN, 0x3);
    if (xh.present) xhci_drain();
}

static void hid_recover(void) {
    for (int k = 0; k < nhid; k++) {
        struct hidkbd *h = &hidk[k];
        if (!h->used || !h->halted) continue;
        uint32_t cc = h->halted;
        h->halted = 0;
        kprintf("[xhci] slot %u DCI %u halted; resetting the endpoint\n",
                h->slot, h->dci);
        lock();
        ep_recover(h->dev, h->dci, &h->tr, cc);
        if (cc == CC_STALL)
            control_xfer(h->dev, 0x02, 1, 0, h->ep_addr, NULL, 0);
        unlock();
        uint64_t f = irq_save();
        hid_arm(h);
        irq_restore(f);
    }
}

// The pipe API. A pipe's buffers live in one pool, each at an aligned spot so no transfer
// ever straddles a 64 KB line (one TRB can't).

static void pipe_free(struct usb_pipe *p) {
    ring_free(&p->ring);
    dma_free(&p->pool);
    p->used = 0;
}

static int pipe_alloc(struct usb_pipe *p, struct usbdev *d, const struct usb_ep *e) {
    memset(p, 0, sizeof *p);
    uint32_t span = 64;
    while (span < e->bufsz) span <<= 1;
    uint64_t size = (uint64_t)span * e->depth + (span > 4096 ? span : 0);
    if (ring_init(&p->ring, PIPE_RING) != 0) return -1;
    if (dma_alloc(size, &p->pool) != 0) { ring_free(&p->ring); return -1; }
    uint64_t base = (p->pool.phys + span - 1) & ~(uint64_t)(span - 1);
    for (int i = 0; i < e->depth; i++) {
        p->bphys[i] = base + (uint64_t)i * span;
        p->buf[i] = (uint8_t *)p->pool.virt + (p->bphys[i] - p->pool.phys);
    }
    p->dev = d; p->addr = e->addr; p->type = e->type; p->mps = e->mps;
    p->depth = e->depth; p->bufsz = e->bufsz;
    p->dci = (uint8_t)((e->addr & 0x0F) * 2 + ((e->addr & 0x80) ? 1 : 0));
    return 0;
}

int usb_open(struct usbdev *d, struct usb_ep *eps, int n) {
    if (!d || n <= 0 || n > 8) return -1;
    struct epcfg cfgs[8];
    struct usb_pipe *got[8] = { 0 };
    lock();
    int ok = 1;
    for (int i = 0; i < n && ok; i++) {
        struct usb_ep *e = &eps[i];
        if (e->depth == 0) e->depth = 1;
        if (e->depth > MAX_REQ || e->bufsz == 0 || e->bufsz > 65536 || (e->addr & 0x0F) == 0) { ok = 0; break; }
        for (int k = 0; k < MAX_PIPE; k++)
            if (!pipes[k].used) { got[i] = &pipes[k]; break; }
        if (!got[i] || pipe_alloc(got[i], d, e) != 0) { got[i] = 0; ok = 0; break; }
        got[i]->used = 1;
        int in = (e->addr & 0x80) != 0, intr = e->type == 3;
        uint32_t mps = e->mps & 0x7FF, burst = e->burst;
        cfgs[i].dci  = got[i]->dci;
        cfgs[i].c0   = intr ? ep_interval(d->speed, e->interval) << 16 : 0;
        cfgs[i].c1   = (3u << 1) | ((intr ? (in ? 7u : 3u) : (in ? 6u : 2u)) << 3) |
                       (burst << 8) | (mps << 16);
        cfgs[i].c4   = intr ? (mps * (burst + 1)) << 16 | mps : 3072;
        cfgs[i].ring = got[i]->ring.phys;
    }
    if (ok && config_eps(d, cfgs, n) != 0) ok = 0;
    for (int i = 0; i < n; i++) {
        if (!got[i]) continue;
        if (ok) eps[i].pipe = got[i];
        else    pipe_free(got[i]);
    }
    unlock();
    return ok ? 0 : -1;
}

int usb_submit(struct usb_pipe *p, const void *data, uint32_t len) {
    if (!p || !p->used) return -1;
    int in = (p->addr & 0x80) != 0;
    if (in && len == 0) len = p->bufsz;
    if (len > p->bufsz) return -1;
    uint64_t f = irq_save();
    if (p->halted || p->sub - p->head >= p->depth) { irq_restore(f); return -1; }
    uint32_t s = p->sub % p->depth;
    if (!in && data && len) memcpy(p->buf[s], data, len);
    p->len[s] = len; p->got[s] = 0; p->cc[s] = 0; p->done[s] = 0;
    p->trb[s] = ring_push(&p->ring, (uint32_t)p->bphys[s], (uint32_t)(p->bphys[s] >> 32), len,
                          (TRB_NORMAL << 10) | TRB_IOC | TRB_ISP);
    p->sub++;
    __asm__ volatile("" ::: "memory");
    xh.db[p->dev->slot] = p->dci;
    irq_restore(f);
    return 0;
}

uint8_t *usb_txbuf(struct usb_pipe *p) {
    if (!p || !p->used || p->sub - p->head >= p->depth) return 0;
    return p->buf[p->sub % p->depth];
}

int usb_reap(struct usb_pipe *p, uint8_t **data) {
    if (!p || !p->used) return USB_EIO;
    xhci_drain();
    uint64_t f = irq_save();
    if (p->head == p->sub) { irq_restore(f); return USB_EAGAIN; }
    uint32_t s = p->head % p->depth;
    if (!p->done[s]) { irq_restore(f); return USB_EAGAIN; }
    p->done[s] = 0;
    p->head++;
    uint32_t cc = p->cc[s], got = p->got[s];
    irq_restore(f);
    if (data) *data = p->buf[s];
    if (cc != CC_SUCCESS && cc != CC_SHORT_PACKET) return USB_EIO;
    return (int)got;
}

int usb_inflight(const struct usb_pipe *p) { return p && p->used ? (int)(p->sub - p->head) : 0; }
int usb_depth(const struct usb_pipe *p)    { return p && p->used ? p->depth : 0; }
uint16_t usb_mps(const struct usb_pipe *p) { return p ? p->mps : 0; }
int usb_slot(const struct usbdev *d)       { return d ? d->slot : 0; }
void usb_service(void)                     { if (xh.present) xhci_drain(); }

int usb_pipe_reset(struct usb_pipe *p) {
    if (!p || !p->used) return -1;
    lock();
    uint32_t cc = p->halted;
    ep_recover(p->dev, p->dci, &p->ring, cc);
    int rc = 0;
    if (cc == CC_STALL)
        rc = control_xfer(p->dev, 0x02, 1, 0, p->addr, NULL, 0);
    uint64_t f = irq_save();
    for (int i = 0; i < p->depth; i++) p->done[i] = 0;
    p->head = p->sub;
    p->halted = 0;
    irq_restore(f);
    unlock();
    return rc;
}

int usb_xfer(struct usb_pipe *p, void *buf, uint32_t len, uint32_t timeout_ms) {
    if (!p || !p->used || len > p->bufsz) return -1;
    if (usb_inflight(p)) usb_pipe_reset(p);
    int in = (p->addr & 0x80) != 0;
    if (in && len == 0) return 0;
    if (usb_submit(p, in ? 0 : buf, len) != 0) return -1;
    uint64_t deadline = now_us() + (uint64_t)(timeout_ms ? timeout_ms : W_BULK_MS) * 1000ull;
    for (;;) {
        int expired = now_us() >= deadline;
        uint8_t *d;
        int r = usb_reap(p, &d);
        if (r >= 0) {
            if (in && r) memcpy(buf, d, (uint32_t)r);
            return r;
        }
        if (r == USB_EIO) { usb_pipe_reset(p); return -1; }
        if (expired) { usb_pipe_reset(p); return -1; }
        cpu_pause();
    }
}

int usb_control(struct usbdev *d, uint8_t type, uint8_t req, uint16_t value,
                uint16_t index, void *buf, uint16_t len) {
    if (!d || !d->used) return -1;
    lock();
    int r = ctl(d, type, req, value, index, buf, len);
    unlock();
    return r;
}

int usb_get_config(struct usbdev *d, uint8_t index, uint8_t *buf, uint16_t cap) {
    if (!d || !d->used) return -1;
    lock();
    int r = get_config(d, index, buf, cap);
    unlock();
    return r;
}

int usb_string(struct usbdev *d, uint8_t index, char *out, int cap) {
    if (!d || !index || cap < 1) return -1;
    uint8_t raw[256], langs[4];
    uint16_t lang = 0x0409;
    if (usb_control(d, 0x80, 6, 0x0300, 0, langs, sizeof langs) >= 4)
        lang = (uint16_t)langs[2] | ((uint16_t)langs[3] << 8);
    int n = usb_control(d, 0x80, 6, 0x0300 | index, lang, raw, 255);
    if (n < 2) return -1;
    if (raw[0] < n) n = raw[0];
    int o = 0;
    for (int i = 2; i + 1 < n && o < cap - 1; i += 2)
        out[o++] = raw[i + 1] || raw[i] < 32 || raw[i] > 126 ? '?' : (char)raw[i];
    out[o] = 0;
    return o;
}

int usb_set_config(struct usbdev *d, uint8_t value) {
    if (!d || !d->used) return -1;
    lock();
    // drop every endpoint but EP0, then forget the pipes that were on them
    cmd_exec(0, 0, 0, (TRB_CONFIG_EP << 10) | (1u << 9) | ((uint32_t)d->slot << 24), NULL);
    for (int i = 0; i < MAX_PIPE; i++)
        if (pipes[i].used && pipes[i].dev == d) pipe_free(&pipes[i]);
    d->max_dci = 1;
    d->claimed = 0;
    int rc = control_xfer(d, 0x00, 9, value, 0, NULL, 0);
    if (rc == 0) d->config = value;
    unlock();
    return rc;
}

int usb_set_interface(struct usbdev *d, uint8_t num, uint8_t alt) {
    return usb_control(d, 0x01, 11, alt, num, NULL, 0) < 0 ? -1 : 0;
}

void usb_claim(struct usbdev *d, uint8_t num, const char *driver) {
    if (!d) return;
    if (num < 32) d->claimed |= 1u << num;
    if (!d->driver) d->driver = driver;
}

const uint8_t *usb_find_iface(const struct usb_iface *f, uint8_t num, uint8_t alt) {
    for (uint32_t i = 0; i + 8 < f->cfglen && f->cfg[i]; i += f->cfg[i]) {
        const uint8_t *x = f->cfg + i;
        if (x[1] == 4 && x[2] == num && x[3] == alt) return x;
    }
    return 0;
}

int usb_find_eps(const struct usb_iface *f, uint8_t num, uint8_t alt, struct usb_ep *eps, int max) {
    const uint8_t *x = usb_find_iface(f, num, alt);
    if (!x) return 0;
    int n = 0;
    const uint8_t *end = f->cfg + f->cfglen;
    for (const uint8_t *e = x + x[0]; e + 2 <= end && e[0]; e += e[0]) {
        if (e[1] == 4) break;
        if (e[1] == 5 && e + 7 <= end && n < max) {
            memset(&eps[n], 0, sizeof eps[n]);
            eps[n].addr = e[2];
            eps[n].type = e[3] & 3;
            eps[n].mps = (uint16_t)(e[4] | (e[5] << 8)) & 0x7FF;
            eps[n].interval = e[6];
            n++;
        } else if (e[1] == 0x30 && n > 0) {
            eps[n - 1].burst = e[2];   // SuperSpeed companion
        }
    }
    return n;
}

struct usb_ep *usb_pick_ep(struct usb_ep *eps, int n, uint8_t type, int in) {
    for (int i = 0; i < n; i++)
        if (eps[i].type == type && ((eps[i].addr & 0x80) != 0) == (in != 0)) return &eps[i];
    return 0;
}

void virtio_input_poll(void);

void xhci_poll(void) {
    virtio_input_poll();
    if (!xh.present) return;
    xhci_drain();
    if (nhid) hid_recover();
    usbserial_poll();
}

int xhci_irq_driven(void) { return xh.irq_ok; }

void xhci_hid_counts(int *keyboards, int *mice) {
    int kb = 0, ms = 0;
    for (int k = 0; k < nhid; k++) {
        if (!hidk[k].used) continue;
        kb += hidk[k].map.keys; ms += hidk[k].map.ptr;
    }
    if (keyboards) *keyboards = kb;
    if (mice)      *mice      = ms;
}

void xhci_report(void) {
    if (!xh.present) {
        kprintf("[usb] no working USB controller%s%s\n",
                xh.why ? ": " : " was found on the PCI bus",
                xh.why ? xh.why : "");
        if (xh.bar_phys)
            kprintf("[usb] the controller is %x:%x with BAR0 at 0x%lx\n",
                    xh.pci_vendor, xh.pci_device, xh.bar_phys);
        return;
    }
    kprintf("[usb] %x:%x, BAR0 0x%lx -> %p, %u ports (%u powered here, "
            "%u with something attached), %d device%s\n",
            xh.pci_vendor, xh.pci_device, xh.bar_phys, xh.bar_virt,
            xh.maxports, xh.ports_powered, xh.ports_connected,
            xh.ndev, xh.ndev == 1 ? "" : "s");
    for (int i = 0; i < xh.ndev; i++) {
        struct usbdev *d = &xh.dev[i];
        if (!d->used) continue;
        int armed = 0;
        for (int k = 0; k < nhid; k++)
            if (hidk[k].used && hidk[k].slot == d->slot) armed++;
        for (int k = 0; k < MAX_PIPE; k++)
            if (pipes[k].used && pipes[k].dev == d) armed++;
        kprintf("[usb]   port %u slot %u: %x:%x class %x/%x proto %x, "
                "%d endpoint%s armed%s%s\n",
                d->port, d->slot, d->vendor, d->product,
                d->dev_class ? d->dev_class : d->if_class, d->if_sub,
                d->if_proto, armed, armed == 1 ? "" : "s",
                d->driver ? ", driver " : "", d->driver ? d->driver : "");
    }
    if (xh.fail_reset || xh.fail_slot || xh.fail_addr || xh.fail_desc)
        kprintf("[usb] enumeration gave up on %u port%s: %u at reset, %u at "
                "enable-slot, %u at address, %u at descriptor\n",
                xh.fail_reset + xh.fail_slot + xh.fail_addr + xh.fail_desc,
                (xh.fail_reset + xh.fail_slot + xh.fail_addr + xh.fail_desc) == 1
                    ? "" : "s",
                xh.fail_reset, xh.fail_slot, xh.fail_addr, xh.fail_desc);
    if (nhid)
        kprintf("[usb] HID input is %s\n",
                xh.irq_ok ? "interrupt-driven" : "polled from the idle loop");
}

int xhci_dev_get(int i, struct xhci_devinfo *out) {
    if (i < 0 || i >= xh.ndev || !xh.dev[i].used) return 0;
    const struct usbdev *d = &xh.dev[i];
    out->slot = d->slot; out->port = d->port; out->speed = d->speed;
    out->vendor = d->vendor; out->product = d->product;
    out->cls = d->dev_class ? d->dev_class : d->if_class;
    out->sub = d->dev_class ? 0 : d->if_sub;
    out->proto = d->dev_class ? 0 : d->if_proto;
    return 1;
}

int xhci_hid_get(int i, struct xhci_hid *out) {
    if (i < 0 || i >= nhid || !hidk[i].used) return 0;
    if (out) {
        out->slot    = hidk[i].slot;
        out->dci     = hidk[i].dci;
        out->keys    = (uint8_t)hidk[i].map.keys;
        out->points  = (uint8_t)hidk[i].map.ptr;
        out->rptlen  = hidk[i].rptlen;
        out->reports = hidk[i].reports;
        out->absolute = (uint8_t)hidk[i].map.absolute;
        out->x = hidk[i].x;
        out->y = hidk[i].y;
    }
    return 1;
}

void xhci_init(void) {
    struct pci_dev pd;
    {
        struct pci_dev all[128];
        int n = pci_scan(all, 128), found = 0, extra = 0;
        for (int i = 0; i < n; i++) {
            if (all[i].class != 0x0C || all[i].subclass != 0x03) continue;
            if (all[i].prog_if != 0x30) continue;
            if (!found) { pd = all[i]; found = 1; } else extra++;
        }
        if (!found) return;
        if (extra)
            kprintf("[xhci] %d xHCI controllers; driving the first, so a device "
                    "on any other is invisible\n", extra + 1);
    }

    xh.pci_vendor = pd.vendor; xh.pci_device = pd.device;

    struct pci_bar bar;
    if (pci_bar(&pd, 0, &bar) != 0 || !bar.is_mmio) {
        xh.why = "BAR0 is not memory-mapped";
        kprintf("[xhci] BAR0 is not memory-mapped; no USB\n");
        return;
    }
    xh.bar_phys = bar.phys;
    if (!pci_map_bar(&bar)) {
        xh.why = "BAR0 could not be mapped";
        kprintf("[xhci] BAR0 at 0x%lx is outside the low 4 GiB the kernel maps, "
                "so there is no USB on this machine -- including its keyboard "
                "and mouse\n", bar.phys);
        return;
    }
    xh.bar_virt = bar.virt;
    xh.cap = bar.virt;
    pci_enable_bus_master(&pd);
    pci_write16(&pd, 0x04, pci_read16(&pd, 0x04) | (1u << 10));

    uint32_t caplen  = cap_rd(CAP_CAPLENGTH) & 0xFF;
    uint32_t hcs1    = cap_rd(CAP_HCSPARAMS1);
    uint32_t hcc1    = cap_rd(CAP_HCCPARAMS1);
    uint32_t dboff   = cap_rd(CAP_DBOFF) & ~0x3u;
    uint32_t rtsoff  = cap_rd(CAP_RTSOFF) & ~0x1Fu;
    xh.op = (volatile uint8_t *)xh.cap + caplen;
    xh.rt = (volatile uint8_t *)xh.cap + rtsoff;
    xh.db = (volatile uint32_t *)((volatile uint8_t *)xh.cap + dboff);
    xh.maxslots = hcs1 & 0xFF;
    xh.maxports = (hcs1 >> 24) & 0xFF;
    xh.csz = (hcc1 >> 2) & 1;

    take_ownership(hcc1);

    op_wr(OP_USBCMD, op_rd(OP_USBCMD) & ~USBCMD_RS);
    wait_until(op_rd(OP_USBSTS) & USBSTS_HCH, W_HALT_US);
    op_wr(OP_USBCMD, USBCMD_HCRST);
    if (!wait_until(!(op_rd(OP_USBCMD) & USBCMD_HCRST), W_RESET_US) ||
        !wait_until(!(op_rd(OP_USBSTS) & USBSTS_CNR),  W_RESET_US)) {
        xh.why = "the controller never came out of reset";
        kprintf("[xhci] controller did not come out of reset; skipping USB\n");
        return;
    }

    if (dma_alloc((xh.maxslots + 1) * 8, &xh.dcbaa_buf) != 0) { kprintf("[xhci] DCBAA OOM\n"); return; }
    xh.dcbaa = (volatile uint64_t *)xh.dcbaa_buf.virt;

    uint32_t hcs2 = cap_rd(CAP_HCSPARAMS2);
    uint32_t spb  = ((hcs2 >> 21) & 0x1F) | (((hcs2 >> 27) & 0x1F) << 5);
    if (spb) {
        struct dma_buf arr; if (dma_alloc(spb * 8, &arr) != 0) { kprintf("[xhci] scratch OOM\n"); return; }
        volatile uint64_t *a = (volatile uint64_t *)arr.virt;
        for (uint32_t i = 0; i < spb; i++) {
            struct dma_buf pg; if (dma_alloc(4096, &pg) != 0) { kprintf("[xhci] scratch pg OOM\n"); return; }
            a[i] = pg.phys;
        }
        xh.dcbaa[0] = arr.phys;
    }
    op_wr64(OP_DCBAAP, xh.dcbaa_buf.phys);
    op_wr(OP_CONFIG, xh.maxslots);

    if (ring_init(&xh.cmd, RING_SZ) != 0) { kprintf("[xhci] cmd ring OOM\n"); return; }
    op_wr64(OP_CRCR, xh.cmd.phys | 1u);

    // the event ring has no link TRB: the segment table says how long it is
    if (dma_alloc(EVT_SZ * 16, &xh.evt.buf) != 0) { kprintf("[xhci] evt ring OOM\n"); return; }
    xh.evt.trb = (volatile uint32_t *)xh.evt.buf.virt;
    xh.evt.phys = xh.evt.buf.phys;
    xh.evt.n = EVT_SZ;
    xh.evt_cycle = 1; xh.evt_deq = 0;
    struct dma_buf erst; if (dma_alloc(16, &erst) != 0) { kprintf("[xhci] ERST OOM\n"); return; }
    volatile uint32_t *e = (volatile uint32_t *)erst.virt;
    e[0] = (uint32_t)xh.evt.phys;
    e[1] = (uint32_t)(xh.evt.phys >> 32);
    e[2] = EVT_SZ;
    e[3] = 0;
    rt_wr(IR0_ERSTSZ, 1);
    rt_wr64(IR0_ERDP, xh.evt.phys);
    rt_wr64(IR0_ERSTBA, erst.phys);
    rt_wr(IR0_IMAN, 0);

    op_wr(OP_USBCMD, op_rd(OP_USBCMD) | USBCMD_RS);
    if (!wait_until(!(op_rd(OP_USBSTS) & USBSTS_HCH), W_RUN_US)) {
        xh.why = "the controller stayed halted";
        kprintf("[xhci] controller stayed halted after R/S; skipping USB\n");
        return;
    }

    xh.present = 1;
    kprintf("[xhci] %x:%x up: %u slots, %u ports, %u-byte ctx\n",
            pd.vendor, pd.device, xh.maxslots, xh.maxports, ctxsz());

    for (uint32_t p = 0; p < xh.maxports; p++) {
        uint32_t sc = op_rd(OP_PORTSC(p));
        if (!(sc & PORTSC_PP)) {
            op_wr(OP_PORTSC(p), (sc & ~PORTSC_RW1CS) | PORTSC_PP);
            xh.ports_powered++;
        }
    }
    if (xh.ports_powered)
        kprintf("[xhci] %u of %u ports came up unpowered; switched on\n",
                xh.ports_powered, xh.maxports);

    delay_us(W_ATTACH_US);

    for (uint32_t p = 0; p < xh.maxports; p++)
        if (op_rd(OP_PORTSC(p)) & PORTSC_CCS) xh.ports_connected++;

    uint64_t t_enum = now_us();
    for (uint32_t p = 0; p < xh.maxports; p++) enumerate_port(p);
    t_enum = now_us() - t_enum;

    if (xh.ndev == 0) kprintf("[xhci] no devices attached\n");
    if (t_enum > 1000000ull)
        kprintf("[xhci] %u ports took %lu ms to enumerate\n",
                xh.maxports, t_enum / 1000ull);

    if (pci_msi_enable(&pd, XHCI_MSI_VECTOR) != 0) {
        kprintf("[xhci] no MSI capability; HID input stays polled\n");
        return;
    }
    msi_install(XHCI_MSI_VECTOR, xhci_irq);
    op_wr(OP_USBSTS, USBSTS_EINT);
    rt_wr(IR0_IMAN, 0x2);
    op_wr(OP_USBCMD, op_rd(OP_USBCMD) | USBCMD_INTE);

    xh.irqs = 0;
    uint64_t f = irq_save();
    xh.cmd_trb = ring_push(&xh.cmd, 0, 0, 0, (TRB_NOOP_CMD << 10));
    __asm__ volatile("" ::: "memory");
    xh.db[0] = 0;
    irq_restore(f);
    if (wait_until(xh.irqs != 0, W_MSI_US)) {
        xh.irq_ok = 1;
        kprintf("[xhci] HID input on MSI vector 0x%x (interrupt-driven)\n",
                XHCI_MSI_VECTOR);
    } else {
        op_wr(OP_USBCMD, op_rd(OP_USBCMD) & ~USBCMD_INTE);
        rt_wr(IR0_IMAN, 0);
        kprintf("[xhci] MSI vector 0x%x delivered nothing in %u ms; HID input "
                "stays polled\n", XHCI_MSI_VECTOR, (unsigned)(W_MSI_US / 1000));
    }
}
