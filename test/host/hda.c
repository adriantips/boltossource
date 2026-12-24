// drivers/hda.c against sound chips made of tables. Afterwards, stand at each socket and listen.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// the headers speak x86, the host may not
#define __asm__
#define volatile(...)
#include "mmio.h"

struct node { uint32_t caps, pincap, cfg, out, in; int n; uint8_t conn[12];
              int power, ctl, eapd, sel, stream, mute, vol, inmute[16]; };
static struct node *chip, *chips[4];
static uint32_t answer, tag_seen;
static uint8_t regs[0x200];

#define DAC(c)      { .caps = 0x41D, .out = 0x00025757 | (c) }
#define MIX(...)    { .caps = 0x20010B, .in = 0x80000000, .n = sizeof((uint8_t[]){ __VA_ARGS__ }), .conn = { __VA_ARGS__ } }
#define PIN(cap, cf, ...) { .caps = 0x40058D, .pincap = cap, .cfg = cf, .out = 0x80000000, .n = sizeof((uint8_t[]){ __VA_ARGS__ }), .conn = { __VA_ARGS__ } }
#define ANY 0x0C, 0x0D, 0x0E, 0x0F, 0x26

// A Realtek ALC887, the sort that's on every other desktop board: green at the back, headphones in front.
static struct node alc887[0x27] = {
    [0x02] = DAC(0), [0x03] = DAC(0), [0x04] = DAC(0), [0x05] = DAC(0), [0x25] = DAC(0),
    [0x06] = { .caps = 0x611 },
    [0x08] = { .caps = 0x10051B, .in = 0x80032E10, .n = 1, .conn = { 0x23 } },
    [0x23] = MIX(0x18, 0x19, 0x1A, 0x1B, 0x0B),
    [0x0B] = MIX(0x18, 0x19, 0x1A, 0x1B),
    [0x0C] = MIX(0x02, 0x0B), [0x0D] = MIX(0x03, 0x0B), [0x0E] = MIX(0x04, 0x0B), [0x0F] = MIX(0x05, 0x0B), [0x26] = MIX(0x25, 0x0B),
    [0x14] = PIN(0x1003C, 0x01014010, ANY), [0x15] = PIN(0x34, 0x01011012, ANY), [0x16] = PIN(0x34, 0x01016011, ANY),
    [0x17] = PIN(0x34, 0x411111F0, ANY),
    [0x18] = PIN(0x3734, 0x01A19040, ANY), [0x19] = PIN(0x373C, 0x02A19050, ANY), [0x1A] = PIN(0x3734, 0x0181304F, ANY),
    [0x1B] = PIN(0x1373C, 0x02214020, ANY),
    [0x1E] = { .caps = 0x400781, .pincap = 0x10, .cfg = 0x411111F0, .n = 1, .conn = { 0x06 } },
};
// What rides along on a graphics card: screens only.
static struct node hdmi[0x10] = {
    [0x02] = { .caps = 0x6611 }, [0x04] = { .caps = 0x407381, .pincap = 0x0B000094, .cfg = 0x185600F0, .n = 1, .conn = { 0x02 } },
};
// A laptop: a speaker with its own converter, and one socket.
static struct node laptop[0x22] = {
    [0x02] = DAC(0), [0x03] = DAC(0),
    [0x14] = { .caps = 0x40058D, .pincap = 0x10010, .cfg = 0x90170110, .out = 0x80000000, .n = 1, .conn = { 0x02 } },
    [0x21] = { .caps = 0x40058D, .pincap = 0x1001C, .cfg = 0x0321101F, .out = 0x80000000, .n = 2, .conn = { 0x02, 0x03 } },
};
static int size;

static uint32_t verb(uint32_t w) {
    uint32_t nid = w >> 20 & 0xFF, v = w >> 8 & 0xFFF, p = w & 0xFF;
    if (nid == 0) return v == 0xF00 && p == 4 ? 0x00010001 : v == 0xF00 && p == 0 ? 0x10EC0887 : 0;
    if (nid == 1) return v == 0xF00 && p == 5 ? 1 : v == 0xF00 && p == 4 ? 0x00020000u | (uint32_t)(size - 2) : 0;
    if ((int)nid >= size) return 0;
    struct node *n = &chip[nid];
    if (v >> 8 == 3) {
        uint32_t a = w & 0xFFFF; int m = (a & 0x80) != 0;
        if (a & 0x8000) { n->mute = m; n->vol = a & 0x7F; }
        if (a & 0x4000) n->inmute[a >> 8 & 15] = m;
        return 0;
    }
    if (v >> 8 == 2) return 0;
    switch (v) {
    case 0xF00: return p == 9 ? n->caps ? n->caps : 0xF00000 : p == 0xC ? n->pincap : p == 0xE ? (uint32_t)n->n : p == 0x12 ? n->out : p == 0xD ? n->in : 0;
    case 0xF02: { uint32_t r = 0; for (int i = 0; i < 4 && (int)p + i < n->n; i++) r |= (uint32_t)n->conn[p + (uint32_t)i] << 8 * i; return r; }
    case 0xF1C: return n->cfg;
    case 0x701: n->sel = (int)p; break;
    case 0x705: n->power = (int)p; break;
    case 0x706: n->stream = (int)p >> 4; break;
    case 0x707: n->ctl = (int)p; break;
    case 0x70C: n->eapd = (int)p; break;
    }
    return 0;
}

static uint32_t rd(uint32_t o) { uint32_t v; memcpy(&v, regs + o, 4); return v; }
static uint32_t t_read32(volatile void *b, uint32_t o) { (void)b; return o == 0x64 ? answer : rd(o); }
static uint16_t t_read16(volatile void *b, uint32_t o) { (void)b; return o == 0x68 ? 2 : o == 0x0E ? 1 : o == 0 ? 0x4401 : (uint16_t)rd(o); }
static uint8_t  t_read8(volatile void *b, uint32_t o) { (void)b; return (uint8_t)rd(o); }
static void t_write32(volatile void *b, uint32_t o, uint32_t v) { (void)b; memcpy(regs + o, &v, 4); if (o == 0x60) answer = verb(v); }
static void t_write16(volatile void *b, uint32_t o, uint16_t v) { (void)b; memcpy(regs + o, &v, 2); }
static void t_write8(volatile void *b, uint32_t o, uint8_t v) { (void)b; regs[o] = v; if (o >= 0x82 && (o & 0x1F) == 2) tag_seen = v >> 4; }
#define mmio_read32 t_read32
#define mmio_read16 t_read16
#define mmio_read8 t_read8
#define mmio_write32 t_write32
#define mmio_write16 t_write16
#define mmio_write8 t_write8
#include "../../drivers/hda.c"

void kprintf(const char *f, ...) { (void)f; }
void delay_us(uint64_t us) { (void)us; }
uint64_t now_us(void) { static uint64_t t; return t += 50; }
int dma_alloc(uint64_t n, struct dma_buf *b) { b->virt = calloc(1, n); b->phys = (uint64_t)(uintptr_t)b->virt; b->size = n; return 0; }
void dma_free(struct dma_buf *b) { free(b->virt); b->virt = 0; b->phys = 0; }
static struct pci_dev cards[4]; static int ncards, sizes[4];
int pci_scan(struct pci_dev *o, int max) { (void)max; memcpy(o, cards, sizeof cards); return ncards; }
int pci_bar(const struct pci_dev *d, int i, struct pci_bar *b) { (void)i; b->is_mmio = 1; chip = chips[d->slot]; size = sizes[d->slot]; return 0; }
volatile void *pci_map_bar(struct pci_bar *b) { (void)b; memset(regs, 0, sizeof regs); return regs; }
void pci_enable_bus_master(const struct pci_dev *d) { (void)d; }
uint8_t pci_cfg_read8(uint8_t b, uint8_t s, uint8_t f, uint8_t o) { (void)b; (void)s; (void)f; (void)o; return 0; }
uint16_t pci_cfg_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t o) { (void)b; (void)s; (void)f; (void)o; return 0; }
void pci_cfg_write8(uint8_t b, uint8_t s, uint8_t f, uint8_t o, uint8_t v) { (void)b; (void)s; (void)f; (void)o; (void)v; }
void pci_cfg_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t o, uint16_t v) { (void)b; (void)s; (void)f; (void)o; (void)v; }

// Does what we play come out of this one? Real chips start with everything shut.
static int hears(int nid, int depth) {
    struct node *n = &chip[nid]; int t = n->caps >> 20 & 15;
    if (depth > 6 || n->power || (n->caps & 4 && n->mute)) return 0;
    if (t == 0) return n->stream == (int)tag_seen && tag_seen;
    if (t == 4) return n->ctl & 0x40 && (!(n->pincap & 0x10000) || n->eapd & 2) && (depth ? 0 : hears(n->conn[n->sel], depth + 1));
    for (int i = 0; i < n->n; i++) if (!n->inmute[i] && (chip[n->conn[i]].caps >> 20 & 15) != 4 && hears(n->conn[i], depth + 1)) return 1;
    return 0;
}
static int bad;
static void ck(const char *n, int ok) { printf("%s %s\n", ok ? "ok  " : "FAIL", n); if (!ok) bad = 1; }
static const audio_dev_t *plug(int n, ...) {
    va_list a; va_start(a, n); ncards = n;
    for (int i = 0; i < n; i++) {
        chips[i] = va_arg(a, struct node *); sizes[i] = va_arg(a, int);
        cards[i] = (struct pci_dev){ .slot = (uint8_t)i, .vendor = 0x8086, .class = 4, .subclass = 3 };
        for (int k = 0; k < sizes[i]; k++) { struct node *x = &chips[i][k]; x->power = 3; x->ctl = x->eapd = x->sel = x->stream = 0; x->mute = 1; for (int j = 0; j < 16; j++) x->inmute[j] = 1; }
    }
    va_end(a); tag_seen = 0;
    const audio_dev_t *d = hda_probe(); uint32_t b = 0; if (d) d->ring_open(&b); return d;
}
int main(void) {
    const audio_dev_t *d = plug(1, alc887, 0x27);
    ck("desktop board: found", d != 0);
    ck(" the green socket at the back plays", hears(0x14, 0));
    ck(" the headphones at the front play", hears(0x1B, 0));
    ck(" and get their amplifier", (chip[0x1B].ctl & 0x80) != 0);
    ck(" microphones stay microphones", !(chip[0x18].ctl & 0x40) && !(chip[0x19].ctl & 0x40) && !(chip[0x1A].ctl & 0x40));
    ck(" a socket that isn't there is left alone", !(chip[0x17].ctl & 0x40));
    if (d) d->volume(0);
    ck(" quiet means quiet everywhere", chip[0x02].vol == 0);
    if (d) d->volume(100);
    ck(" and loud means loud", chip[0x02].vol == 0x57);
    d = plug(2, hdmi, 0x10, alc887, 0x27);
    ck("graphics card first: still finds the board's sockets", d && chip == alc887 && hears(0x1B, 0));
    d = plug(1, hdmi, 0x10);
    ck("only a graphics card: no sound rather than a lie", d == 0);
    d = plug(1, laptop, 0x22);
    ck("laptop: speaker and headphones", d && hears(0x14, 0) && hears(0x21, 0));
    return bad;
}
