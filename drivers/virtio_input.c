#include <stdint.h>
#include "virtio.h"
#include "hw.h"
#include "driver.h"
#include "keyboard.h"
#include "mouse.h"
#include "framebuffer.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"

// virtio-input: keyboards, mice and tablets speaking Linux evdev codes.
// Keycodes 1-88 are already PC set-1 scancodes; the rest get a small map.

#define EV_SYN 0
#define EV_KEY 1
#define EV_REL 2
#define EV_ABS 3

#define CFG_NAME     0x01
#define CFG_ABS_INFO 0x12

#define NEV     64
#define MAX_VIN 4

struct ev { uint16_t type, code; uint32_t value; } __attribute__((packed));

struct vin {
    struct vdev v;
    struct virtq q;
    struct dma_buf evs;
    int32_t absmax[2];
    int x, y, abs_seen;
    int dx, dy, wheel;
    uint8_t buttons;
    uint32_t keys;
    char name[40];
};

static struct vin devs[MAX_VIN];
static int ndevs;
static volatile int busy;

// evdev code -> set-1 scancode with 0x80 meaning "E0 prefix".
static uint8_t ext_sc(uint16_t code) {
    switch (code) {
    case 96: return 0x80 | 0x1C;  case 97: return 0x80 | 0x1D;  case 98: return 0x80 | 0x35;
    case 100: return 0x80 | 0x38; case 102: return 0x80 | 0x47; case 103: return 0x80 | 0x48;
    case 104: return 0x80 | 0x49; case 105: return 0x80 | 0x4B; case 106: return 0x80 | 0x4D;
    case 107: return 0x80 | 0x4F; case 108: return 0x80 | 0x50; case 109: return 0x80 | 0x51;
    case 110: return 0x80 | 0x52; case 111: return 0x80 | 0x53; case 125: return 0x80 | 0x5B;
    case 126: return 0x80 | 0x5C; case 127: return 0x80 | 0x5D;
    case 87: return 0x57; case 88: return 0x58;
    default: return 0;
    }
}

static void key(uint16_t code, uint32_t value) {
    if (value == 2) value = 1;  // autorepeat looks like another press
    uint8_t sc = code < 87 ? (uint8_t)code : ext_sc(code);
    if (!sc) return;
    int ext = (sc & 0x80) != 0;
    sc &= 0x7F;
    kbd_feed_set1((uint8_t)(sc | (value ? 0 : 0x80)), ext);
}

static void event(struct vin *d, const struct ev *e) {
    switch (e->type) {
    case EV_KEY:
        if (e->code >= 0x110 && e->code <= 0x112) {
            uint8_t bit = e->code == 0x110 ? MOUSE_LEFT : e->code == 0x111 ? MOUSE_RIGHT : MOUSE_MIDDLE;
            if (e->value) d->buttons |= bit; else d->buttons &= (uint8_t)~bit;
        } else if (e->code == 0x14A) {  // BTN_TOUCH
            if (e->value) d->buttons |= MOUSE_LEFT; else d->buttons &= (uint8_t)~MOUSE_LEFT;
        } else {
            if (!d->keys++) kprintf("[virtio-input] first key from %s\n", d->name);
            key(e->code, e->value);
        }
        break;
    case EV_REL:
        if (e->code == 0) d->dx += (int32_t)e->value;
        else if (e->code == 1) d->dy += (int32_t)e->value;
        else if (e->code == 8) d->wheel += (int32_t)e->value;
        break;
    case EV_ABS:
        if (e->code < 2 && d->absmax[e->code] > 0) {
            int span = e->code ? (int)fb_height() : (int)fb_width();
            int v = (int)((int64_t)(int32_t)e->value * (span - 1) / d->absmax[e->code]);
            if (e->code) d->y = v; else d->x = v;
            d->abs_seen = 1;
        }
        break;
    case EV_SYN:
        if (d->abs_seen) {
            mouse_inject(d->x - mouse_x(), d->y - mouse_y(), d->buttons, -d->wheel);
            d->abs_seen = 0;
        } else {
            mouse_inject(d->dx, d->dy, d->buttons, -d->wheel);
        }
        d->dx = d->dy = d->wheel = 0;
        break;
    }
}

static void give(struct vin *d, uint16_t i) {
    d->q.desc[i].addr = d->evs.phys + i * sizeof(struct ev);
    d->q.desc[i].len = sizeof(struct ev);
    d->q.desc[i].flags = VRING_F_WRITE;
    vio_push(&d->q, i);
}

void virtio_input_poll(void) {
    if (busy || !ndevs) return;
    busy = 1;
    for (int k = 0; k < ndevs; k++) {
        struct vin *d = &devs[k];
        int id;
        while ((id = vio_pop(&d->q, 0)) >= 0) {
            if (id < NEV) {
                event(d, (const struct ev *)d->evs.virt + id);
                give(d, (uint16_t)id);
            }
        }
    }
    busy = 0;
}

static void vin_isr(struct registers *r) {
    (void)r;
    for (int k = 0; k < ndevs; k++) (void)vio_isr(&devs[k].v);
    virtio_input_poll();
}

static void cfg_select(struct vin *d, uint8_t sel, uint8_t sub) {
    d->v.devcfg[0] = sel;
    d->v.devcfg[1] = sub;
}

static int vin_probe(struct device *dev) {
    struct pci_dev *p = &dev->pci;
    if (ndevs >= MAX_VIN) return -1;
    struct vin *d = &devs[ndevs];
    memset(d, 0, sizeof *d);
    if (vio_open(p, &d->v, 0) || !d->v.devcfg) return -1;
    if (vio_queue(&d->v, 0, NEV, &d->q) || dma_alloc(NEV * sizeof(struct ev), &d->evs)) return -1;

    cfg_select(d, CFG_NAME, 0);
    int n = d->v.devcfg[2];
    if (n > (int)sizeof d->name - 1) n = sizeof d->name - 1;
    for (int i = 0; i < n; i++) d->name[i] = (char)d->v.devcfg[8 + i];
    for (int a = 0; a < 2; a++) {
        cfg_select(d, CFG_ABS_INFO, (uint8_t)a);
        if (d->v.devcfg[2] >= 8) d->absmax[a] = *(volatile int32_t *)(d->v.devcfg + 12);
    }
    cfg_select(d, 0, 0);

    vio_ready(&d->v);
    for (uint16_t i = 0; i < d->q.size && i < NEV; i++) give(d, i);
    ndevs++;
    uint8_t line = pci_interrupt_line(p);
    if (line && line < 16) irq_install_pci(line, vin_isr);
    kprintf("[virtio-input] %s%s\n", d->name[0] ? d->name : "input device", d->absmax[0] ? " (absolute)" : "");
    return 0;
}

static const struct dev_id vin_ids[] = { { 0x1AF4, 0x1052, 0, 0, 0 } };
static const struct driver vin_driver = { "virtio-input", BUS_PCI, vin_ids, 1, vin_probe };
DRIVER_REGISTER(vin_driver);
