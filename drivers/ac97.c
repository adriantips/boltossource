#include <stdint.h>
#include <stddef.h>
#include "audio.h"
#include "hw.h"
#include "io.h"
#include "dma.h"
#include "string.h"
#include "kprintf.h"
#include "timeout.h"

#define NAM_RESET        0x00
#define NAM_MASTER_VOL   0x02
#define NAM_MIC_VOL      0x0E
#define NAM_REC_SEL      0x1A
#define NAM_REC_GAIN     0x1C
#define NAM_PCM_VOL      0x18
#define NAM_EXT_AUDIO    0x28
#define NAM_PCM_RATE     0x2C

#define PI_BDBAR         0x00
#define PI_CIV           0x04
#define PI_LVI           0x05
#define PI_SR            0x06
#define PI_PICB          0x08
#define PI_CR            0x0B

#define PO_BDBAR         0x10
#define PO_CIV           0x14
#define PO_LVI           0x15
#define PO_SR            0x16
#define PO_PICB          0x18
#define PO_CR            0x1B
#define GLOB_CNT         0x2C
#define GLOB_STA         0x30

#define CR_RPBM          0x01
#define CR_RR            0x02
#define SR_DCH           0x01

#define BDL_ENTRIES      32
#define SAMPLE_RATE      48000

struct bdl_entry { uint32_t addr; uint16_t samples; uint16_t flags; } __attribute__((packed));

#define CAPIN_BYTES      (128u * 1024)
#define CAP_ENTRIES      BDL_ENTRIES
#define CAP_PER          (CAPIN_BYTES / CAP_ENTRIES)

static struct {
    int      present;
    uint16_t nam, nabm;
    struct dma_buf bdl;
    struct dma_buf pcm;
    struct dma_buf cap_bdl, cap_pcm;
    int      cap_ready, cap_on;
    uint32_t cap_rd;
} a;

static void nam_w(uint8_t reg, uint16_t v) { outw((uint16_t)(a.nam + reg), v); }
static uint16_t glob_sta(void) { return inw((uint16_t)(a.nabm + GLOB_STA)); }

static void ac97_volume(int percent) {
    if (!a.present) return;
    uint16_t att = (uint16_t)((100 - percent) * 0x1F / 100);
    uint16_t v = (uint16_t)((att << 8) | att);
    if (percent == 0) v |= 0x8000;
    nam_w(NAM_MASTER_VOL, v);
    nam_w(NAM_PCM_VOL, v);
}

static uint32_t ac97_capacity(void) { return a.present ? (uint32_t)(a.pcm.size / 4) : 0; }

static void ac97_start_buffer(uint32_t frames) {
    struct bdl_entry *bdl = (struct bdl_entry *)a.bdl.virt;
    uint32_t per = 0xFFFE / 2;
    uint32_t off = 0, n = 0;
    for (n = 0; n < BDL_ENTRIES && off < frames; n++) {
        uint32_t f = frames - off;
        if (f > per) f = per;
        bdl[n].addr    = (uint32_t)(a.pcm.phys + off * 4);
        bdl[n].samples = (uint16_t)(f * 2);
        bdl[n].flags   = 0;
        off += f;
    }
    if (n == 0) return;
    bdl[n - 1].flags = 0x4000;

    outb((uint16_t)(a.nabm + PO_CR), CR_RR);
    while (inb((uint16_t)(a.nabm + PO_CR)) & CR_RR) { }
    outl((uint16_t)(a.nabm + PO_BDBAR), (uint32_t)a.bdl.phys);
    outb((uint16_t)(a.nabm + PO_LVI), (uint8_t)(n - 1));
    outw((uint16_t)(a.nabm + PO_SR), 0x1C);
    outb((uint16_t)(a.nabm + PO_CR), CR_RPBM);
}

static void ac97_submit(const int16_t *interleaved, uint32_t frames) {
    if (!a.present) return;
    memcpy(a.pcm.virt, interleaved, frames * 4);
    ac97_start_buffer(frames);
}

static int ac97_busy(void) {
    if (!a.present) return 0;
    return (inw((uint16_t)(a.nabm + PO_SR)) & SR_DCH) ? 0 : 1;
}

static void ac97_stop(void) {
    if (!a.present) return;
    outb((uint16_t)(a.nabm + PO_CR), 0);
}

static const char *ac97_cap_name(void) { return "Mic"; }

static void ac97_cap_gain(int percent) {
    if (!a.present) return;
    uint16_t g = (uint16_t)(percent * 0x0F / 100);
    uint16_t v = (uint16_t)((g << 8) | g);
    if (percent <= 0) v |= 0x8000;
    nam_w(NAM_REC_GAIN, v);
    nam_w(NAM_MIC_VOL, percent <= 0 ? 0x8000 : 0x0008);
}

static int ac97_cap_open(void) {
    if (!a.present) return -1;
    if (a.cap_on) return 0;
    if (!a.cap_ready) {
        if (dma_alloc(BDL_ENTRIES * sizeof(struct bdl_entry), &a.cap_bdl) != 0) return -1;
        if (dma_alloc(CAPIN_BYTES, &a.cap_pcm) != 0) { dma_free(&a.cap_bdl); return -1; }
        a.cap_ready = 1;
    }
    memset(a.cap_pcm.virt, 0, CAPIN_BYTES);

    nam_w(NAM_REC_SEL, 0x0000);
    ac97_cap_gain(60);

    struct bdl_entry *bdl = (struct bdl_entry *)a.cap_bdl.virt;
    for (uint32_t i = 0; i < CAP_ENTRIES; i++) {
        bdl[i].addr    = (uint32_t)(a.cap_pcm.phys + i * CAP_PER);
        bdl[i].samples = (uint16_t)(CAP_PER / 2);
        bdl[i].flags   = 0;
    }

    outb((uint16_t)(a.nabm + PI_CR), CR_RR);
    while (inb((uint16_t)(a.nabm + PI_CR)) & CR_RR) { }
    outl((uint16_t)(a.nabm + PI_BDBAR), (uint32_t)a.cap_bdl.phys);
    outb((uint16_t)(a.nabm + PI_LVI), (uint8_t)(CAP_ENTRIES - 2));
    outw((uint16_t)(a.nabm + PI_SR), 0x1C);
    a.cap_rd = 0;
    a.cap_on = 1;
    outb((uint16_t)(a.nabm + PI_CR), CR_RPBM);
    return 0;
}

static void cap_advance(void) {
    uint8_t civ = (uint8_t)(inb((uint16_t)(a.nabm + PI_CIV)) & (CAP_ENTRIES - 1));
    outb((uint16_t)(a.nabm + PI_LVI), (uint8_t)((civ + CAP_ENTRIES - 2) & (CAP_ENTRIES - 1)));
}

static void ac97_cap_close(void) {
    if (!a.present || !a.cap_on) return;
    outb((uint16_t)(a.nabm + PI_CR), 0);
    a.cap_on = 0;
}

static uint32_t cap_pos(void) {
    for (int t = 0; t < 4; t++) {
        uint8_t civ = (uint8_t)(inb((uint16_t)(a.nabm + PI_CIV)) & (CAP_ENTRIES - 1));
        uint16_t picb = inw((uint16_t)(a.nabm + PI_PICB));
        if ((inb((uint16_t)(a.nabm + PI_CIV)) & (CAP_ENTRIES - 1)) != civ) continue;
        uint32_t left = (uint32_t)picb * 2;
        if (left > CAP_PER) left = CAP_PER;
        return (civ * CAP_PER + (CAP_PER - left)) % CAPIN_BYTES;
    }
    return a.cap_rd;
}

static uint32_t ac97_cap_read(int16_t *out, uint32_t frames) {
    if (!a.cap_on || !out || !frames) return 0;
    cap_advance();
    uint32_t pos = cap_pos();
    uint32_t avail = (pos + CAPIN_BYTES - a.cap_rd) % CAPIN_BYTES;
    uint32_t want = frames * 4;
    if (avail > want) avail = want;
    if (!avail) return 0;

    const uint8_t *src = (const uint8_t *)a.cap_pcm.virt;
    uint32_t first = CAPIN_BYTES - a.cap_rd;
    if (first > avail) first = avail;
    memcpy(out, src + a.cap_rd, first);
    if (avail > first) memcpy((uint8_t *)out + first, src, avail - first);
    a.cap_rd = (a.cap_rd + avail) % CAPIN_BYTES;
    return avail / 4;
}

static const audio_dev_t ac97_dev = {
    .name = "AC97",
    .capacity = ac97_capacity,
    .submit = ac97_submit,
    .busy = ac97_busy,
    .stop = ac97_stop,
    .volume = ac97_volume,
    .cap_open = ac97_cap_open,
    .cap_read = ac97_cap_read,
    .cap_close = ac97_cap_close,
    .cap_gain = ac97_cap_gain,
    .cap_name = ac97_cap_name,
};

const audio_dev_t *ac97_probe(void) {
    struct pci_dev pd;

    if (!pci_find_by_class(0x04, 0x01, &pd) && !pci_find_by_id(0x8086, 0x2415, &pd))
        return 0;

    struct pci_bar nam, nabm;
    if (pci_bar(&pd, 0, &nam) != 0 || pci_bar(&pd, 1, &nabm) != 0) {
        kprintf("[audio] AC97 BAR decode failed\n");
        return 0;
    }
    a.nam  = nam.is_mmio  ? 0 : nam.port;
    a.nabm = nabm.is_mmio ? 0 : nabm.port;
    if (!a.nam || !a.nabm) { kprintf("[audio] AC97 expects I/O BARs\n"); return 0; }

    pci_enable_bus_master(&pd);

    if (dma_alloc(BDL_ENTRIES * sizeof(struct bdl_entry), &a.bdl) != 0) return 0;
    if (dma_alloc(256 * 1024, &a.pcm) != 0) {
        dma_free(&a.bdl);
        return 0;
    }

    outl((uint16_t)(a.nabm + GLOB_CNT), 0x00000002);
    wait_until(glob_sta() & 0x100, 600000ull);
    nam_w(NAM_RESET, 0xFFFF);

    a.present = 1;
    kprintf("[ok] AC97 audio %x:%x (NAM=0x%x NABM=0x%x), 48kHz stereo\n",
            pd.vendor, pd.device, a.nam, a.nabm);
    return &ac97_dev;
}
