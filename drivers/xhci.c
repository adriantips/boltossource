#include <stdint.h>
#include <stddef.h>
#include "hw.h"
#include "dma.h"
#include "mmio.h"
#include "string.h"
#include "kprintf.h"
#include "timeout.h"
#include "xhci.h"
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
#define TRB_ADDRESS_DEV 11
#define TRB_CONFIG_EP   12
#define TRB_EVAL_CTX    13
#define TRB_RESET_EP    14
#define TRB_SET_TR_DEQ  16
#define TRB_NOOP_CMD    23
#define TRB_TR_EVENT    32
#define TRB_CMD_EVENT   33
#define TRB_PORTSC_EVENT 34

#define CC_SUCCESS      1
#define CC_STALL        6
#define CC_SHORT_PACKET 13

#define RING_SZ   16

#define W_HALT_US       32000ull
#define W_RESET_US    1000000ull
#define W_RUN_US        32000ull
#define W_OWN_US      1000000ull
#define W_PORT_US      200000ull
#define W_EVENT_US    1000000ull
#define W_BULK_US     5000000ull
#define W_MSI_US       100000ull
#define W_ATTACH_US    200000ull

struct trb { uint32_t d[4]; };

struct ring {
    volatile uint32_t *trb;
    uint64_t phys;
    uint32_t enq;
    uint32_t cycle;
    struct dma_buf buf;
};

struct usbdev {
    int      used;
    uint8_t  slot, port, speed;
    uint16_t vendor, product;
    uint8_t  dev_class, if_class, if_sub, if_proto;
    uint8_t  max_dci;
};

#define MAX_DEV 16

struct usbpath {
    uint8_t  root_port;
    uint32_t route;
    uint8_t  depth;
    uint8_t  speed;
    uint8_t  tt_slot, tt_port;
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

    struct usbdev dev[MAX_DEV];
    int ndev;
} xh;

static inline uint32_t cap_rd(uint32_t o)  { return mmio_read32(xh.cap, o); }
static inline uint32_t op_rd(uint32_t o)   { return mmio_read32(xh.op, o); }
static inline void     op_wr(uint32_t o, uint32_t v) { mmio_write32(xh.op, o, v); }
static inline void     rt_wr(uint32_t o, uint32_t v) { mmio_write32(xh.rt, 0x20 + o, v); }
static void op_wr64(uint32_t o, uint64_t v) { op_wr(o, (uint32_t)v); op_wr(o + 4, (uint32_t)(v >> 32)); }
static void rt_wr64(uint32_t o, uint64_t v) { rt_wr(o, (uint32_t)v); rt_wr(o + 4, (uint32_t)(v >> 32)); }

static uint32_t ctxsz(void) { return xh.csz ? 64 : 32; }

static int ring_init(struct ring *r) {
    if (dma_alloc(RING_SZ * 16, &r->buf) != 0) return -1;
    r->trb   = (volatile uint32_t *)r->buf.virt;
    r->phys  = r->buf.phys;
    r->enq   = 0;
    r->cycle = 1;
    volatile uint32_t *l = r->trb + (RING_SZ - 1) * 4;
    l[0] = (uint32_t)r->phys;
    l[1] = (uint32_t)(r->phys >> 32);
    l[2] = 0;
    l[3] = (TRB_LINK << 10) | (1u << 1);
    return 0;
}

static uint64_t ring_push(struct ring *r, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3) {
    volatile uint32_t *t = r->trb + r->enq * 4;
    uint64_t addr = r->phys + r->enq * 16;
    t[0] = d0; t[1] = d1; t[2] = d2;
    __asm__ volatile("" ::: "memory");
    t[3] = (d3 & ~1u) | r->cycle;
    r->enq++;
    if (r->enq == RING_SZ - 1) {
        volatile uint32_t *l = r->trb + (RING_SZ - 1) * 4;
        l[3] = (l[3] & ~1u) | r->cycle;
        r->enq = 0;
        r->cycle ^= 1;
    }
    return addr;
}

static int evt_poll(uint32_t *cc, uint32_t *slot, uint64_t *ptr, uint32_t *type) {
    uint64_t deadline = now_us() + W_EVENT_US;
    for (;;) {
        int expired = now_us() >= deadline;
        volatile uint32_t *e = xh.evt.trb + xh.evt_deq * 4;
        uint32_t d3 = e[3];
        if ((d3 & 1u) == xh.evt_cycle) {
            if (type) *type = (d3 >> 10) & 0x3F;
            if (cc)   *cc   = (e[2] >> 24) & 0xFF;
            if (slot) *slot = (d3 >> 24) & 0xFF;
            if (ptr)  *ptr  = (uint64_t)e[0] | ((uint64_t)e[1] << 32);
            xh.evt_deq++;
            if (xh.evt_deq == RING_SZ) { xh.evt_deq = 0; xh.evt_cycle ^= 1; }
            uint64_t erdp = xh.evt.phys + xh.evt_deq * 16;
            rt_wr64(IR0_ERDP, erdp | (1u << 3));
            return 0;
        }
        if (expired) return -1;
        __asm__ volatile("pause");
    }
}

static int cmd_exec(uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t *out_slot) {
    ring_push(&xh.cmd, d0, d1, d2, d3);
    __asm__ volatile("" ::: "memory");
    xh.db[0] = 0;
    uint32_t cc = 0, slot = 0, type = 0; uint64_t p = 0;
    for (int guard = 0; guard < 8; guard++) {
        if (evt_poll(&cc, &slot, &p, &type) != 0) return -1;
        if (type == TRB_CMD_EVENT) { if (out_slot) *out_slot = slot; return (int)cc; }
    }
    return -1;
}

static int control_xfer(struct ring *tr, uint8_t slot,
                        uint8_t bmReqType, uint8_t bReq, uint16_t wValue,
                        uint16_t wIndex, void *buf, uint16_t len) {
    uint32_t trt = len ? (bmReqType & 0x80 ? 3u : 2u) : 0u;
    ring_push(tr,
        (uint32_t)bmReqType | ((uint32_t)bReq << 8) | ((uint32_t)wValue << 16),
        (uint32_t)wIndex | ((uint32_t)len << 16),
        8,
        (1u << 6) | (TRB_SETUP << 10) | (trt << 16));
    if (len) {
        struct dma_buf db; if (dma_alloc(len, &db) != 0) return -1;
        if (!(bmReqType & 0x80)) memcpy(db.virt, buf, len);
        ring_push(tr,
            (uint32_t)db.phys, (uint32_t)(db.phys >> 32),
            len,
            (TRB_DATA << 10) | ((bmReqType & 0x80 ? 1u : 0u) << 16));
        ring_push(tr, 0, 0, 0,
            (TRB_STATUS << 10) | (1u << 5) | ((bmReqType & 0x80 ? 0u : 1u) << 16));
        __asm__ volatile("" ::: "memory");
        xh.db[slot] = 1;
        uint32_t cc = 0, type = 0;
        if (evt_poll(&cc, NULL, NULL, &type) != 0) { dma_free(&db); return -1; }
        if (type != TRB_TR_EVENT || (cc != CC_SUCCESS && cc != CC_SHORT_PACKET)) {
            dma_free(&db); return -1;
        }
        if (bmReqType & 0x80) memcpy(buf, db.virt, len);
        dma_free(&db);
        return 0;
    }
    ring_push(tr, 0, 0, 0, (TRB_STATUS << 10) | (1u << 5) | (1u << 16));
    __asm__ volatile("" ::: "memory");
    xh.db[slot] = 1;
    uint32_t cc = 0, type = 0;
    if (evt_poll(&cc, NULL, NULL, &type) != 0) return -1;
    return (type == TRB_TR_EVENT && (cc == CC_SUCCESS || cc == CC_SHORT_PACKET)) ? 0 : -1;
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

static int port_reset(uint32_t p) {
    uint32_t sc = op_rd(OP_PORTSC(p));
    if (!(sc & PORTSC_CCS)) return 0;

    if (!(sc & PORTSC_PP)) {
        op_wr(OP_PORTSC(p), portsc_neutral(sc) | PORTSC_PP);
        delay_us(20000);
        sc = op_rd(OP_PORTSC(p));
    }

    if (sc & PORTSC_PED) {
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
            delay_us(W_RECOVERY_US);
            return 1;
        }
        if (expired) {
            kprintf("[xhci] port %u: reset did not complete in %u ms "
                    "(portsc 0x%x)\n", p + 1, (unsigned)(W_PORT_US / 1000), s);
            xh.fail_reset++;
            return 0;
        }
        __asm__ volatile("pause");
    }
}

static void hid_attach(struct usbdev *d, struct ring *ep0, const uint8_t *cfg, uint16_t total);
static void bulk_setup(struct usbdev *d, struct ring *ep0, const uint8_t *cfg, uint16_t total);
static void bulk_irq_mask(int off);
static void hub_attach(struct usbdev *d, struct ring *ep0, const struct usbpath *path);
static void enumerate_device(const struct usbpath *path);

static void enumerate_port(uint32_t p) {
    if (!port_reset(p)) return;
    struct usbpath path;
    memset(&path, 0, sizeof path);
    path.root_port = (uint8_t)(p + 1);
    path.speed     = (uint8_t)((op_rd(OP_PORTSC(p)) >> 10) & 0xF);
    enumerate_device(&path);
}

static void enumerate_device(const struct usbpath *path) {
    uint32_t p = (uint32_t)path->root_port - 1;
    uint8_t speed = path->speed;

    uint32_t slot = 0;
    int cc = cmd_exec(0, 0, 0, (TRB_ENABLE_SLOT << 10), &slot);
    if (cc != CC_SUCCESS || slot == 0 || slot > xh.maxslots) {
        kprintf("[xhci] port %u: enable slot failed (cc=%u)\n", p + 1, cc);
        xh.fail_slot++;
        return;
    }

    struct dma_buf devctx;
    if (dma_alloc(ctxsz() * 32, &devctx) != 0) return;
    xh.dcbaa[slot] = devctx.phys;

    struct ring *tr = (struct ring *)0;
    static struct ring ep0_rings[MAX_DEV];
    if (xh.ndev >= MAX_DEV) return;
    tr = &ep0_rings[xh.ndev];
    if (ring_init(tr) != 0) return;

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * 3, &inctx) != 0) return;
    memset(inctx.virt, 0, ctxsz() * 3);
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

    cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                  (TRB_ADDRESS_DEV << 10) | (slot << 24), NULL);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] port %u slot %u: address device failed (cc=%u)\n", p + 1, slot, cc);
        xh.fail_addr++;
        return;
    }

    uint8_t desc[18]; memset(desc, 0, sizeof desc);
    if (control_xfer(tr, slot, 0x80, 6, 0x0100, 0, desc, 8) != 0) {
        kprintf("[xhci] port %u slot %u: get device descriptor failed\n", p + 1, slot);
        xh.fail_desc++;
        return;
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

    if (control_xfer(tr, slot, 0x80, 6, 0x0100, 0, desc, 18) != 0) {
        kprintf("[xhci] port %u slot %u: get device descriptor failed\n", p + 1, slot);
        return;
    }

    struct usbdev *d = &xh.dev[xh.ndev];
    d->used = 1; d->slot = slot; d->port = p + 1; d->speed = speed;
    d->dev_class = desc[4];
    d->vendor  = (uint16_t)desc[8]  | ((uint16_t)desc[9]  << 8);
    d->product = (uint16_t)desc[10] | ((uint16_t)desc[11] << 8);
    d->if_class = 0;
    d->max_dci  = 1;

    static uint8_t cfg[512];
    memset(cfg, 0, sizeof cfg);
    uint16_t total = 0;
    if (control_xfer(tr, slot, 0x80, 6, 0x0200, 0, cfg, 9) == 0) {
        total = (uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8);
        if (total > sizeof cfg) {
            kprintf("[xhci] slot %u: %u-byte configuration truncated to %u\n",
                    slot, total, (unsigned)sizeof cfg);
            total = (uint16_t)sizeof cfg;
        }
        if (total > 9 && control_xfer(tr, slot, 0x80, 6, 0x0200, 0, cfg, total) != 0)
            total = 0;
    }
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
    else if (kc == 2) kind = "comm";
    kprintf("[xhci] port %u slot %u: %s %x:%x class %x speed %u\n",
            p + 1, slot, kind, d->vendor, d->product, kc, speed);
    xh.ndev++;

    if (total == 0) {
        kprintf("[xhci] slot %u: no configuration descriptor; left alone\n", slot);
        return;
    }

    if (kc == 3)
        hid_attach(d, tr, cfg, total);
    else if (kc == 8 && d->if_sub == 6 && d->if_proto == 0x50)
        bulk_setup(d, tr, cfg, total);
    else if (kc == 8)
        kprintf("[xhci] slot %u: mass storage subclass %x proto %x is not "
                "bulk-only SCSI; left alone\n", d->slot, d->if_sub, d->if_proto);
    else if (kc == 9)
        hub_attach(d, tr, path);
}

#define MAX_HID 8

struct hidkbd {
    int            used;
    uint8_t        slot, dci, proto;
    uint8_t        ep_addr;
    uint16_t       rptlen;
    struct ring    tr;
    struct ring   *ep0;
    struct dma_buf rpt;
    uint8_t        last[8];
    volatile int   halted;
    volatile uint32_t reports;
};
static struct hidkbd hidk[MAX_HID];
static int nhid;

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
    [0x4F]=0xCD,[0x50]=0xCB,[0x51]=0xD0,[0x52]=0xC8,
};
static const uint8_t hid_mod_sc[8] = { 0x1D, 0x2A, 0x38, 0xDB, 0x9D, 0x36, 0xB8, 0xDC };

static void hid_raw(uint8_t usage, int pressed) {
    if (usage >= 0x68) return;
    uint8_t sc = hid_sc[usage];
    if (!sc) return;
    kbd_raw_inject(sc & 0x7F, pressed, (sc & 0x80) != 0);
}

static const char hid_unshift[] = "abcdefghijklmnopqrstuvwxyz1234567890\n\x1b\b\t -=[]\\#;'`,./";
static const char hid_shift[]   = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\x1b\b\t _+{}|~:\"~<>?";
static char hid_translate(uint8_t u, int shift, int ctrl) {
    if (u >= 0x04 && u <= 0x1D) {
        char lc = (char)('a' + (u - 0x04));
        if (ctrl) {
            switch (lc) { case 'a': return KEY_SELALL; case 'c': return KEY_COPY;
                          case 'v': return KEY_PASTE;  case 'x': return KEY_CUT;
                          case 's': return KEY_SAVE;   default: return 0; }
        }
        return shift ? (char)('A' + (u - 0x04)) : lc;
    }
    if (u >= 0x1E && u <= 0x38) {
        int idx = 26 + (u - 0x1E);
        return shift ? hid_shift[idx] : hid_unshift[idx];
    }
    switch (u) {
        case 0x4F: return shift ? KEY_SRIGHT : KEY_RIGHT;
        case 0x50: return shift ? KEY_SLEFT  : KEY_LEFT;
        case 0x51: return shift ? KEY_SDOWN  : KEY_DOWN;
        case 0x52: return shift ? KEY_SUP    : KEY_UP;
        case 0x4A: return shift ? KEY_SHOME  : KEY_HOME;
        case 0x4D: return shift ? KEY_SEND   : KEY_END;
        case 0x4B: return KEY_PGUP; case 0x4E: return KEY_PGDN;
        case 0x4C: return KEY_DEL;
        default:   return 0;
    }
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
              (TRB_NORMAL << 10) | (1u << 5));
    __asm__ volatile("" ::: "memory");
    xh.db[h->slot] = h->dci;
}

static int hid_iface(struct usbdev *d, struct ring *ep0r, const uint8_t *cfg,
                     uint16_t total, uint32_t at) {
    uint8_t iface = cfg[at + 2], proto = cfg[at + 7];
    if (nhid >= MAX_HID) return 0;

    uint8_t epaddr = 0, binterval = 1; uint32_t mps = 8; int have_ep = 0;
    for (uint32_t i = at + cfg[at]; i + 6 < total; ) {
        uint8_t blen = cfg[i], btype = cfg[i + 1];
        if (blen == 0 || btype == 4) break;
        if (btype == 5) {
            uint8_t addr = cfg[i + 2], attr = cfg[i + 3];
            if ((addr & 0x80) && (attr & 3) == 3) {
                epaddr = addr;
                mps = (((uint32_t)cfg[i + 4] | ((uint32_t)cfg[i + 5] << 8)) & 0x7FF);
                binterval = cfg[i + 6];
                have_ep = 1;
                break;
            }
        }
        i += blen;
    }
    if (!have_ep) {
        kprintf("[xhci] slot %u iface %u: no interrupt-IN endpoint\n", d->slot, iface);
        return 0;
    }

    uint8_t dci = (uint8_t)((epaddr & 0x0F) * 2 + 1);
    if (dci < 2 || dci > 31) return 0;

    if (mps < 8)  mps = 8;
    if (mps > 64) mps = 64;

    struct hidkbd *h = &hidk[nhid];
    if (ring_init(&h->tr) != 0) return 0;
    if (dma_alloc(64, &h->rpt) != 0) return 0;
    memset(h->rpt.virt, 0, 64);
    memset(h->last, 0, 8);
    h->rptlen = (uint16_t)mps;

    uint32_t entries = dci > d->max_dci ? dci : d->max_dci;

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * 33, &inctx) != 0) return 0;
    memset(inctx.virt, 0, ctxsz() * 33);
    volatile uint32_t *icc  = (volatile uint32_t *)inctx.virt;
    volatile uint32_t *sctx = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz());
    volatile uint32_t *ep   = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz() * (dci + 1));
    icc[1] = 1u | (1u << dci);
    sctx[0] = ((uint32_t)d->speed << 20) | (entries << 27);
    sctx[1] = ((uint32_t)d->port) << 16;
    ep[0] = ep_interval(d->speed, binterval) << 16;
    ep[1] = (7u << 3) | (3u << 1) | (mps << 16);
    ep[2] = (uint32_t)(h->tr.phys) | 1u;
    ep[3] = (uint32_t)(h->tr.phys >> 32);
    ep[4] = (mps << 16) | mps;
    int cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                      (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL);
    dma_free(&inctx);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] slot %u iface %u: configure endpoint failed (cc=%d)\n",
                d->slot, iface, cc);
        return 0;
    }
    d->max_dci = (uint8_t)entries;

    control_xfer(ep0r, d->slot, 0x21, 0x0B, 0, iface, NULL, 0);
    control_xfer(ep0r, d->slot, 0x21, 0x0A, 0, iface, NULL, 0);

    h->used = 1; h->slot = d->slot; h->dci = dci; h->proto = proto;
    h->ep_addr = epaddr; h->ep0 = ep0r; h->halted = 0;
    hid_arm(h);
    nhid++;
    kprintf("[xhci] slot %u iface %u: boot %s armed on DCI %u (%u-byte reports)\n",
            d->slot, iface, proto == 2 ? "mouse" : "keyboard", dci, mps);
    return 1;
}

static void hid_attach(struct usbdev *d, struct ring *ep0r, const uint8_t *cfg, uint16_t total) {
    if (control_xfer(ep0r, d->slot, 0x00, 9, cfg[5], 0, NULL, 0) != 0) {
        kprintf("[xhci] slot %u: set configuration %u failed\n", d->slot, cfg[5]);
        return;
    }

    int armed = 0, seen = 0;
    for (uint32_t i = 0; i + 7 < total; ) {
        uint8_t blen = cfg[i];
        if (blen == 0) break;
        if (cfg[i + 1] == 4 && cfg[i + 5] == 3) {
            seen++;
            if (cfg[i + 6] == 1 && (cfg[i + 7] == 1 || cfg[i + 7] == 2))
                armed += hid_iface(d, ep0r, cfg, total, i);
        }
        i += blen;
    }
    if (armed || seen == 0) {
        if (!seen) kprintf("[xhci] slot %u: HID device with no HID interface\n", d->slot);
        return;
    }

    for (uint32_t i = 0; i + 7 < total; ) {
        uint8_t blen = cfg[i];
        if (blen == 0) break;
        if (cfg[i + 1] == 4 && cfg[i + 5] == 3 &&
            (cfg[i + 7] == 1 || cfg[i + 7] == 2)) {
            kprintf("[xhci] slot %u iface %u: subclass %u is not the boot one; "
                    "trying it as a %s anyway\n", d->slot, cfg[i + 2], cfg[i + 6],
                    cfg[i + 7] == 2 ? "mouse" : "keyboard");
            armed += hid_iface(d, ep0r, cfg, total, i);
        }
        i += blen;
    }
    if (!armed)
        kprintf("[xhci] slot %u: %d HID interface%s, none of them a usable "
                "keyboard or mouse\n", d->slot, seen, seen == 1 ? "" : "s");
}

#define HUB_DESC_TYPE      0x29
#define HUB_PORT_CONNECTION 0
#define HUB_PORT_ENABLE     1
#define HUB_PORT_RESET      4
#define HUB_PORT_POWER      8
#define HUB_C_PORT_CONNECTION 16
#define HUB_C_PORT_RESET      20
#define MAX_HUB_DEPTH       5

static int hub_set_port_feature(struct ring *ep0, uint8_t slot, uint16_t feat, uint16_t port) {
    return control_xfer(ep0, slot, 0x23, 3, feat, port, NULL, 0);
}
static int hub_clear_port_feature(struct ring *ep0, uint8_t slot, uint16_t feat, uint16_t port) {
    return control_xfer(ep0, slot, 0x23, 1, feat, port, NULL, 0);
}
static int hub_port_status(struct ring *ep0, uint8_t slot, uint16_t port,
                           uint16_t *status, uint16_t *change) {
    uint8_t st[4];
    if (control_xfer(ep0, slot, 0xA3, 0, 0, port, st, 4) != 0) return -1;
    if (status) *status = (uint16_t)st[0] | ((uint16_t)st[1] << 8);
    if (change) *change = (uint16_t)st[2] | ((uint16_t)st[3] << 8);
    return 0;
}

static uint8_t hub_port_speed(uint16_t status) {
    if (status & (1u << 9))  return 2;
    if (status & (1u << 10)) return 3;
    return 1;
}

static void hub_attach(struct usbdev *d, struct ring *ep0, const struct usbpath *path) {
    if (path->depth >= MAX_HUB_DEPTH) {
        kprintf("[xhci] slot %u: hub is %u tiers down; the route string has "
                "room for %u\n", d->slot, path->depth + 1, MAX_HUB_DEPTH);
        return;
    }

    uint8_t hd[9];
    memset(hd, 0, sizeof hd);
    if (control_xfer(ep0, d->slot, 0xA0, 6, HUB_DESC_TYPE << 8, 0, hd, sizeof hd) != 0) {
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

    kprintf("[xhci] slot %u: hub with %u ports, power good in %u ms\n",
            d->slot, nports, pwr_good_us / 1000);

    for (uint16_t port = 1; port <= nports; port++)
        hub_set_port_feature(ep0, d->slot, HUB_PORT_POWER, port);
    delay_us(pwr_good_us);

    for (uint16_t port = 1; port <= nports; port++) {
        uint16_t status = 0, change = 0;
        if (hub_port_status(ep0, d->slot, port, &status, &change) != 0) continue;
        if (change & (1u << 0))
            hub_clear_port_feature(ep0, d->slot, HUB_C_PORT_CONNECTION, port);
        if (!(status & (1u << HUB_PORT_CONNECTION))) continue;

        if (hub_set_port_feature(ep0, d->slot, HUB_PORT_RESET, port) != 0) continue;
        int ok = 0;
        uint64_t deadline = now_us() + W_PORT_US;
        for (;;) {
            int expired = now_us() >= deadline;
            if (hub_port_status(ep0, d->slot, port, &status, &change) == 0 &&
                (change & (1u << HUB_PORT_RESET))) { ok = 1; break; }
            if (expired) break;
            delay_us(2000);
        }
        if (!ok) {
            kprintf("[xhci] slot %u port %u: reset did not finish\n", d->slot, port);
            xh.fail_reset++;
            continue;
        }
        hub_clear_port_feature(ep0, d->slot, HUB_C_PORT_RESET, port);
        delay_us(W_RECOVERY_US);
        if (hub_port_status(ep0, d->slot, port, &status, 0) != 0) continue;
        if (!(status & (1u << HUB_PORT_ENABLE))) continue;

        struct usbpath below;
        memset(&below, 0, sizeof below);
        below.root_port = path->root_port;
        below.depth     = (uint8_t)(path->depth + 1);
        below.route     = path->route | ((uint32_t)(port & 0xF) << (4 * path->depth));
        below.speed     = hub_port_speed(status);
        if (below.speed < 3 && d->speed == 3) {
            below.tt_slot = d->slot;
            below.tt_port = (uint8_t)port;
        } else {
            below.tt_slot = path->tt_slot;
            below.tt_port = path->tt_port;
        }
        enumerate_device(&below);
    }
}

static int evt_try(uint32_t *type, uint32_t *cc, uint32_t *resid, uint64_t *ptr) {
    volatile uint32_t *e = xh.evt.trb + xh.evt_deq * 4;
    uint32_t d3 = e[3];
    if ((d3 & 1u) != xh.evt_cycle) return 0;
    if (type)  *type  = (d3 >> 10) & 0x3F;
    if (cc)    *cc    = (e[2] >> 24) & 0xFF;
    if (resid) *resid = e[2] & 0x00FFFFFFu;
    if (ptr)   *ptr   = (uint64_t)e[0] | ((uint64_t)e[1] << 32);
    xh.evt_deq++;
    if (xh.evt_deq == RING_SZ) { xh.evt_deq = 0; xh.evt_cycle ^= 1; }
    rt_wr64(IR0_ERDP, (xh.evt.phys + xh.evt_deq * 16) | (1u << 3));
    return 1;
}

static int ring_owns(const struct ring *r, uint64_t ptr) {
    return ptr >= r->phys && ptr < r->phys + (uint64_t)RING_SZ * 16;
}

#define BULK_BOUNCE  (64u * 1024)

struct bulkpipe {
    int      used;
    uint8_t  slot, dci_in, dci_out;
    struct ring in, out;
    struct ring *ep0;
    struct dma_buf bounce;
    volatile int      done;
    volatile uint32_t cc, resid;
};
static struct bulkpipe bulk[MAX_DEV];
static int nbulk;

static int bulk_complete(uint64_t ptr, uint32_t cc, uint32_t resid) {
    for (int i = 0; i < nbulk; i++) {
        struct bulkpipe *b = &bulk[i];
        if (!b->used) continue;
        if (!ring_owns(&b->in, ptr) && !ring_owns(&b->out, ptr)) continue;
        b->cc = cc; b->resid = resid; b->done = 1;
        return 1;
    }
    return 0;
}

static void xhci_drain(void) {
    uint32_t type, cc, resid; uint64_t ptr;
    while (evt_try(&type, &cc, &resid, &ptr)) {
        if (type != TRB_TR_EVENT) continue;
        if (bulk_complete(ptr, cc, resid)) continue;
        for (int k = 0; k < nhid; k++) {
            struct hidkbd *h = &hidk[k];
            if (!h->used || !ring_owns(&h->tr, ptr)) continue;

            if (cc != CC_SUCCESS && cc != CC_SHORT_PACKET) {
                h->halted = 1;
                break;
            }

            h->reports++;
            uint32_t got = h->rptlen > resid ? h->rptlen - resid : 0;
            uint8_t *r = (uint8_t *)h->rpt.virt;
            if (h->proto == 2) {
                if (got >= 3) {
                    int dx = (int)(int8_t)r[1], dy = (int)(int8_t)r[2];
                    int wh = got >= 4 ? (int)(int8_t)r[3] : 0;
                    mouse_inject(dx, dy, r[0], wh);
                }
            } else if (got >= 3) {
                int shift = (r[0] & 0x22) != 0;
                int ctrl  = (r[0] & 0x11) != 0;
                for (uint32_t i = 2; i < got && i < 8; i++) {
                    uint8_t u = r[i];
                    if (u == 0) continue;
                    int was = 0;
                    for (int j = 2; j < 8; j++) if (h->last[j] == u) { was = 1; break; }
                    if (was) continue;
                    hid_raw(u, 1);
                    char c = hid_translate(u, shift, ctrl);
                    if (c) kbd_inject(c);
                }
                for (int j = 2; j < 8; j++) {
                    uint8_t u = h->last[j];
                    if (u == 0) continue;
                    int still = 0;
                    for (uint32_t i = 2; i < got && i < 8; i++) if (r[i] == u) { still = 1; break; }
                    if (!still) hid_raw(u, 0);
                }
                uint8_t mchg = (uint8_t)(r[0] ^ h->last[0]);
                for (int b = 0; b < 8; b++)
                    if (mchg & (1 << b))
                        kbd_raw_inject(hid_mod_sc[b] & 0x7F, (r[0] >> b) & 1,
                                       (hid_mod_sc[b] & 0x80) != 0);
                for (uint32_t i = 0; i < 8; i++) h->last[i] = i < got ? r[i] : 0;
            }
            hid_arm(h);
            break;
        }
    }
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
        h->halted = 0;
        kprintf("[xhci] slot %u DCI %u halted; resetting the endpoint\n",
                h->slot, h->dci);
        bulk_irq_mask(1);
        cmd_exec(0, 0, 0, (TRB_RESET_EP << 10) | ((uint32_t)h->dci << 16) |
                          ((uint32_t)h->slot << 24), NULL);
        h->tr.enq = 0; h->tr.cycle = 1;
        volatile uint32_t *l = h->tr.trb + (RING_SZ - 1) * 4;
        l[3] = (TRB_LINK << 10) | (1u << 1);
        cmd_exec((uint32_t)(h->tr.phys | 1u), (uint32_t)(h->tr.phys >> 32), 0,
                 (TRB_SET_TR_DEQ << 10) | ((uint32_t)h->dci << 16) |
                 ((uint32_t)h->slot << 24), NULL);
        if (h->ep0)
            control_xfer(h->ep0, h->slot, 0x02, 1, 0, h->ep_addr, NULL, 0);
        hid_arm(h);
        bulk_irq_mask(0);
    }
}

void xhci_poll(void) {
    if (!xh.present || nhid == 0) return;
    if (!xh.irq_ok) xhci_drain();
    hid_recover();
}

int xhci_irq_driven(void) { return xh.irq_ok; }

void xhci_hid_counts(int *keyboards, int *mice) {
    int kb = 0, ms = 0;
    for (int k = 0; k < nhid; k++) {
        if (!hidk[k].used) continue;
        if (hidk[k].proto == 2) ms++; else kb++;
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
        kprintf("[usb]   port %u slot %u: %x:%x class %x/%x proto %x, "
                "%d endpoint%s armed\n",
                d->port, d->slot, d->vendor, d->product,
                d->dev_class ? d->dev_class : d->if_class, d->if_sub,
                d->if_proto, armed, armed == 1 ? "" : "s");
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

int xhci_hid_get(int i, struct xhci_hid *out) {
    if (i < 0 || i >= nhid || !hidk[i].used) return 0;
    if (out) {
        out->slot    = hidk[i].slot;
        out->dci     = hidk[i].dci;
        out->proto   = hidk[i].proto;
        out->rptlen  = hidk[i].rptlen;
        out->reports = hidk[i].reports;
    }
    return 1;
}

static void bulk_irq_mask(int off) {
    if (!xh.irq_ok) return;
    rt_wr(IR0_IMAN, off ? 0x0 : 0x2);
}

static int bulk_wait(struct bulkpipe *b) {
    uint64_t deadline = now_us() + W_BULK_US;
    for (;;) {
        int expired = now_us() >= deadline;
        xhci_drain();
        if (b->done) return (int)b->cc;
        if (expired) return -1;
        __asm__ volatile("pause");
    }
}

static int bulk_unstall(struct bulkpipe *b, int dir_in) {
    struct ring *r = dir_in ? &b->in : &b->out;
    uint8_t dci = dir_in ? b->dci_in : b->dci_out;

    cmd_exec(0, 0, 0, (TRB_RESET_EP << 10) | ((uint32_t)dci << 16) |
                      ((uint32_t)b->slot << 24), NULL);
    r->enq = 0; r->cycle = 1;
    volatile uint32_t *l = r->trb + (RING_SZ - 1) * 4;
    l[3] = (TRB_LINK << 10) | (1u << 1);
    cmd_exec((uint32_t)(r->phys | 1u), (uint32_t)(r->phys >> 32), 0,
             (TRB_SET_TR_DEQ << 10) | ((uint32_t)dci << 16) |
             ((uint32_t)b->slot << 24), NULL);

    uint8_t epaddr = (uint8_t)((dci / 2) | (dir_in ? 0x80 : 0x00));
    return control_xfer(b->ep0, b->slot, 0x02, 1, 0, epaddr, NULL, 0);
}

int usb_bulk_clear_halt(usb_bulk_t *p, int dir_in) {
    struct bulkpipe *b = (struct bulkpipe *)p->hc;
    if (!b || !b->used) return -1;
    bulk_irq_mask(1);
    int rc = bulk_unstall(b, dir_in);
    bulk_irq_mask(0);
    return rc;
}

int usb_bulk_xfer(usb_bulk_t *p, int dir_in, void *buf, uint32_t len) {
    struct bulkpipe *b = (struct bulkpipe *)p->hc;
    if (!b || !b->used || len > BULK_BOUNCE) return -1;

    struct ring *r = dir_in ? &b->in : &b->out;
    if (!dir_in && len) memcpy(b->bounce.virt, buf, len);

    bulk_irq_mask(1);
    b->done = 0; b->cc = 0; b->resid = 0;
    ring_push(r, (uint32_t)b->bounce.phys, (uint32_t)(b->bounce.phys >> 32),
              len, (TRB_NORMAL << 10) | (1u << 5));
    __asm__ volatile("" ::: "memory");
    xh.db[b->slot] = dir_in ? b->dci_in : b->dci_out;

    int cc = bulk_wait(b);
    uint32_t moved = (b->resid <= len) ? len - b->resid : 0;
    bulk_irq_mask(0);

    if (cc == CC_STALL) { usb_bulk_clear_halt(p, dir_in); return -1; }
    if (cc != CC_SUCCESS && cc != CC_SHORT_PACKET) return -1;
    if (dir_in && moved) memcpy(buf, b->bounce.virt, moved);
    return (int)moved;
}

int usb_control(usb_bulk_t *p, uint8_t bmReqType, uint8_t bReq,
                uint16_t wValue, uint16_t wIndex, void *buf, uint16_t len) {
    struct bulkpipe *b = (struct bulkpipe *)p->hc;
    if (!b || !b->used) return -1;
    bulk_irq_mask(1);
    int rc = control_xfer(b->ep0, b->slot, bmReqType, bReq, wValue, wIndex, buf, len);
    bulk_irq_mask(0);
    return rc;
}

static void bulk_setup(struct usbdev *d, struct ring *ep0,
                       const uint8_t *cfg, uint16_t total) {
    if (nbulk >= MAX_DEV) return;

    uint8_t iface = 0, in_addr = 0, out_addr = 0;
    uint16_t in_mps = 512, out_mps = 512;
    for (uint32_t i = 0; i + 1 < total; ) {
        uint8_t blen = cfg[i], btype = cfg[i + 1];
        if (blen == 0) break;
        if (btype == 4) iface = cfg[i + 2];
        else if (btype == 5 && i + 5 < total) {
            uint8_t addr = cfg[i + 2], attr = cfg[i + 3];
            uint16_t mps = (uint16_t)cfg[i + 4] | ((uint16_t)cfg[i + 5] << 8);
            if ((attr & 3) == 2) {
                if (addr & 0x80) { in_addr = addr;  in_mps = mps; }
                else             { out_addr = addr; out_mps = mps; }
            }
        }
        i += blen;
    }
    if (!in_addr || !out_addr) {
        kprintf("[xhci] slot %u: mass storage with no bulk pair\n", d->slot);
        return;
    }

    struct bulkpipe *b = &bulk[nbulk];
    uint8_t dci_in  = (uint8_t)((in_addr  & 0x0F) * 2 + 1);
    uint8_t dci_out = (uint8_t)((out_addr & 0x0F) * 2);
    uint8_t maxdci  = dci_in > dci_out ? dci_in : dci_out;

    if (control_xfer(ep0, d->slot, 0x00, 9, cfg[5], 0, NULL, 0) != 0) return;
    if (ring_init(&b->in) != 0) return;
    if (ring_init(&b->out) != 0) return;
    if (dma_alloc(BULK_BOUNCE, &b->bounce) != 0) return;

    struct dma_buf inctx;
    if (dma_alloc(ctxsz() * (maxdci + 2), &inctx) != 0) return;
    memset(inctx.virt, 0, ctxsz() * (maxdci + 2));
    volatile uint32_t *icc  = (volatile uint32_t *)inctx.virt;
    volatile uint32_t *sctx = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz());
    volatile uint32_t *epi  = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz() * (dci_in + 1));
    volatile uint32_t *epo  = (volatile uint32_t *)((uint8_t *)inctx.virt + ctxsz() * (dci_out + 1));

    icc[1] = 1u | (1u << dci_in) | (1u << dci_out);
    sctx[0] = ((uint32_t)d->speed << 20) | ((uint32_t)maxdci << 27);
    sctx[1] = ((uint32_t)d->port) << 16;

    epi[1] = (6u << 3) | (3u << 1) | ((uint32_t)in_mps << 16);
    epi[2] = (uint32_t)(b->in.phys) | 1u;
    epi[3] = (uint32_t)(b->in.phys >> 32);
    epi[4] = in_mps;
    epo[1] = (2u << 3) | (3u << 1) | ((uint32_t)out_mps << 16);
    epo[2] = (uint32_t)(b->out.phys) | 1u;
    epo[3] = (uint32_t)(b->out.phys >> 32);
    epo[4] = out_mps;

    int cc = cmd_exec((uint32_t)inctx.phys, (uint32_t)(inctx.phys >> 32), 0,
                      (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL);
    dma_free(&inctx);
    if (cc != CC_SUCCESS) {
        kprintf("[xhci] slot %u: configure endpoint failed (cc=%d)\n", d->slot, cc);
        return;
    }

    b->used = 1; b->slot = d->slot; b->dci_in = dci_in; b->dci_out = dci_out;
    b->ep0 = ep0;
    nbulk++;

    usb_bulk_t p;
    memset(&p, 0, sizeof p);
    p.hc = b; p.vendor = d->vendor; p.product = d->product; p.iface = iface;
    p.port[0] = 'u'; p.port[1] = 's'; p.port[2] = 'b';
    p.port[3] = (char)('0' + (d->port % 10)); p.port[4] = 0;
    usbstor_attach(&p);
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

    if (ring_init(&xh.cmd) != 0) { kprintf("[xhci] cmd ring OOM\n"); return; }
    op_wr64(OP_CRCR, xh.cmd.phys | 1u);

    if (ring_init(&xh.evt) != 0) { kprintf("[xhci] evt ring OOM\n"); return; }
    xh.evt.trb[(RING_SZ - 1) * 4 + 3] = 0;
    xh.evt_cycle = 1; xh.evt_deq = 0;
    struct dma_buf erst; if (dma_alloc(16, &erst) != 0) { kprintf("[xhci] ERST OOM\n"); return; }
    volatile uint32_t *e = (volatile uint32_t *)erst.virt;
    e[0] = (uint32_t)xh.evt.phys;
    e[1] = (uint32_t)(xh.evt.phys >> 32);
    e[2] = RING_SZ;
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
    ring_push(&xh.cmd, 0, 0, 0, (TRB_NOOP_CMD << 10));
    __asm__ volatile("" ::: "memory");
    xh.db[0] = 0;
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
