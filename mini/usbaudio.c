#include <stdint.h>
#include "mini.h"
#include "sound.h"
#include "kheap.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"

// USB speakers: USB Audio Class 1, one isochronous OUT packet per 1 ms frame, read from the
// same ring as line out. Line out's clock leads; a tiny resampler keeps the speaker in step.

int  usbh_ctrl(int slot, uint8_t type, uint8_t rq, uint16_t val, uint16_t idx, void *data, int len);
int  usbh_frame(int slot);
void usbh_iso_link(int slot, void *ed, int ep, int mps, int on);

typedef struct { volatile uint32_t ctrl, tailp, headp, next; } ed_t;
typedef struct { volatile uint32_t ctrl, bp0, next, be; volatile uint16_t psw[8]; } itd_t;

#define NSLOT   512
#define NTD     (NSLOT + 1)
#define AHEAD   400
#define SLOTBUF 1024

// One packet: where in the ring it starts and how it steps, so it can be drawn again.
typedef struct {
    uint64_t pos, step;
    uint32_t frac, acc;
    uint16_t frame, n;
    uint8_t  partial;
} slot_t;

static struct {
    int slot, ifc, alt, ep, mps, ch, sub, sync, freq_ctl;
    uint32_t rates[16]; int nrates, lo, hi;
    char name[48];
    int on, rate, src;
    ed_t *ed; itd_t *td; uint8_t *buf;
    slot_t s[NTD];
    int head, tail, n;
    uint64_t pos, step, base; uint32_t frac, acc;
    uint16_t next;
    double err; int ppm;
    uint32_t epoch; uint64_t filled;
    uint64_t last_us;
    uint32_t sent, bad, late, resyncs;
    uint8_t cfg[1024]; int cfg_len;
} U = { .slot = -1 };

typedef struct { uint32_t r[16]; int n, lo, hi; } rates_t;

static int has(const rates_t *q, int r) {
    if (!q->n) return r >= q->lo && r <= q->hi;
    for (int i = 0; i < q->n; i++) if ((int)q->r[i] == r) return 1;
    return 0;
}

// The ring's own rate if it can, else 48 or 44.1 kHz, else the nearest it has.
static int pick(const rates_t *q, int src) {
    if (has(q, src)) return src;
    if (has(q, 48000)) return 48000;
    if (has(q, 44100)) return 44100;
    if (!q->n) return src < q->lo ? q->lo : q->hi;
    int best = (int)q->r[0];
    for (int i = 1; i < q->n; i++) {
        int r = (int)q->r[i], d = r > src ? r - src : src - r, bd = best > src ? best - src : src - best;
        if (d < bd) best = r;
    }
    return best;
}

static void set_rate(int src) {
    rates_t q = { { 0 }, U.nrates, U.lo, U.hi };
    memcpy(q.r, U.rates, sizeof q.r);
    int r = pick(&q, src);
    if (r != U.rate && (U.freq_ctl || U.nrates != 1)) {
        uint8_t b[3] = { (uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16) };
        usbh_ctrl(U.slot, 0x22, 0x01, 0x0100, (uint16_t)U.ep, b, 3);
        if (usbh_ctrl(U.slot, 0xA2, 0x81, 0x0100, (uint16_t)U.ep, b, 3) == 3) {
            int got = b[0] | b[1] << 8 | b[2] << 16;
            if (got >= 8000 && got <= 192000) r = got;
        }
    }
    U.rate = r;
    U.src = src;
    U.base = ((uint64_t)src << 32) / (uint64_t)r;
}

// Where a terminal or unit gets its sound: 1 if it comes from the host (a USB streaming input terminal).
static int from_host(const uint8_t *d, const int *ac, int nac, int id, int depth) {
    if (depth > 8) return 0;
    for (int i = 0; i < nac; i++) {
        const uint8_t *x = d + ac[i];
        int st = x[2];
        if (st < 2 || st > 8 || x[0] < 5 || x[3] != id) continue;
        if (st == 2) return x[0] >= 6 && (x[4] | x[5] << 8) == 0x0101;
        if (st == 3) return 0;
        if (st == 6) return from_host(d, ac, nac, x[4], depth + 1);
        int at = st == 4 || st == 5 ? 4 : 6;
        for (int p = 0; at < x[0] && p < x[at] && at + 1 + p < x[0]; p++)
            if (from_host(d, ac, nac, x[at + 1 + p], depth + 1)) return 1;
        return 0;
    }
    return 0;
}

// Unmute a playback feature unit and set its volume to 0 dB (or as near as it goes); Mini's volume does the rest.
static void unmute(int slot, int acifc, const uint8_t *x) {
    int id = x[3], sz = x[5];
    if (sz < 1 || x[0] < 7) return;
    int cnt = (x[0] - 7) / sz;
    for (int c = 0; c < cnt && c < 9; c++) {
        uint32_t bm = x[6 + c * sz] | (sz > 1 ? (uint32_t)x[7 + c * sz] << 8 : 0);
        uint16_t idx = (uint16_t)(id << 8 | acifc);
        if (bm & 1) { uint8_t z = 0; usbh_ctrl(slot, 0x21, 0x01, (uint16_t)(0x0100 | c), idx, &z, 1); }
        if (bm & 2) {
            uint8_t b[2];
            int lo = -32768, hi = 32767;
            if (usbh_ctrl(slot, 0xA1, 0x82, (uint16_t)(0x0200 | c), idx, b, 2) == 2) lo = (int16_t)(b[0] | b[1] << 8);
            if (usbh_ctrl(slot, 0xA1, 0x83, (uint16_t)(0x0200 | c), idx, b, 2) == 2) hi = (int16_t)(b[0] | b[1] << 8);
            int v = lo > 0 ? lo : hi < 0 ? hi : 0;
            b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8);
            usbh_ctrl(slot, 0x21, 0x01, (uint16_t)(0x0200 | c), idx, b, 2);
            kprintf("[usb] speaker unit %d channel %d: volume %d..%d dB, set to %d dB\n", id, c, lo / 256, hi / 256, v / 256);
        }
    }
}

int uac_probe(int slot, const char *name, const uint8_t *d, int len) {
    if (U.slot >= 0) return 0;
    int cls = -1, sub = -1, ifc = -1, alt = 0, acifc = -1;
    int tag = 0, ch = 0, ssz = 0, bits = 0;
    rates_t q = { { 0 }, 0, 0, 0 }, got = q;
    int best = -1, pending = 0, csf = 0;
    int ac[48], nac = 0;
    for (int o = 0; o + 2 <= len && d[o] >= 2 && o + d[o] <= len; o += d[o]) {
        const uint8_t *x = d + o;
        if (x[1] == 4 && x[0] >= 9) {
            ifc = x[2]; alt = x[3]; cls = x[5]; sub = x[6];
            tag = ch = ssz = bits = 0; pending = 0; csf = 0;
            memset(&q, 0, sizeof q);
            if (cls == 1 && sub == 1) acifc = ifc;
            continue;
        }
        if (cls == 1 && sub == 1 && x[1] == 0x24 && nac < 48) { ac[nac++] = o; continue; }
        if (cls != 1 || sub != 2) continue;
        if (x[1] == 0x24 && x[2] == 1 && x[0] >= 7) tag = x[5] | x[6] << 8;
        else if (x[1] == 0x24 && x[2] == 2 && x[0] >= 8 && x[3] == 1) {
            ch = x[4]; ssz = x[5]; bits = x[6];
            memset(&q, 0, sizeof q);
            if (!x[7] && x[0] >= 14) { q.lo = x[8] | x[9] << 8 | x[10] << 16; q.hi = x[11] | x[12] << 8 | x[13] << 16; }
            for (int i = 0; i < x[7] && i < 16 && 8 + i * 3 + 2 < x[0]; i++)
                q.r[q.n++] = (uint32_t)(x[8 + i * 3] | x[9 + i * 3] << 8 | x[10 + i * 3] << 16);
        } else if (x[1] == 5 && x[0] >= 7 && !(x[2] & 0x80) && (x[3] & 3) == 1) {
            int mps = x[4] | (x[5] & 7) << 8;
            if (tag != 1 || ch < 1 || ch > 8 || ssz < 2 || ssz > 4 || bits > ssz * 8 || mps > SLOTBUF) continue;
            if (!q.n && (q.lo < 8000 || q.hi < q.lo)) continue;
            int score = (has(&q, 44100) || has(&q, 48000) ? 100 : 0) + (has(&q, 44100) && has(&q, 48000) ? 20 : 0)
                      + (ch == 2 ? 10 : ch == 1 ? 5 : 0) + (ssz == 2 ? 3 : ssz == 3 ? 2 : 1);
            if ((pick(&q, 48000) + 999) / 1000 * ch * ssz > mps || score <= best) continue;
            best = score; pending = 1; got = q;
            U.ifc = ifc; U.alt = alt; U.ep = x[2] & 0x0F; U.mps = mps; U.ch = ch; U.sub = ssz;
            U.sync = (x[3] >> 2) & 3; U.freq_ctl = csf;
        } else if (x[1] == 0x25 && x[2] == 1 && x[0] >= 4) {
            // Some speakers put this before their endpoint, some after.
            csf = x[3] & 1;
            if (pending) U.freq_ctl = csf;
        }
    }
    if (best < 0) return 0;

    U.slot = slot;
    memcpy(U.rates, got.r, sizeof U.rates); U.nrates = got.n; U.lo = got.lo; U.hi = got.hi;
    snprintf(U.name, sizeof U.name, "%s", name);
    U.cfg_len = len > (int)sizeof U.cfg ? (int)sizeof U.cfg : len;
    memcpy(U.cfg, d, (size_t)U.cfg_len);
    usbh_ctrl(slot, 0x01, 11, (uint16_t)U.alt, (uint16_t)U.ifc, 0, 0);
    U.rate = 0;
    set_rate(sound_rate() ? sound_rate() : 44100);
    for (int i = 0; acifc >= 0 && i < nac; i++) {
        const uint8_t *x = d + ac[i];
        if (x[2] == 6 && x[0] >= 7 && from_host(d, ac, nac, x[4], 0)) unmute(slot, acifc, x);
    }
    static const char *const syncs[] = { "no sync", "async", "adaptive", "sync" };
    kprintf("[usb] %s: speaker, interface %d alt %d, endpoint %d (%d bytes, %s), %d ch, %d-bit, %d Hz%s\n", U.name,
            U.ifc, U.alt, U.ep, U.mps, syncs[U.sync], U.ch, U.sub * 8, U.rate, U.freq_ctl ? ", rate set" : "");
    shell_toast("Speaker connected", U.name);
    U.on = 0;
    return 1;
}

static void stream_stop(void) {
    if (!U.on) return;
    usbh_iso_link(U.slot, U.ed, U.ep, U.mps, 0);
    U.on = 0;
}

void uac_gone(int slot) {
    if (slot != U.slot || slot < 0) return;
    stream_stop();
    kprintf("[usb] the speaker is gone (%u packets out, %u bad, %u late)\n", U.sent, U.bad, U.late);
    U.slot = -1;
}

static void stream_start(void) {
    if (!U.ed) {
        U.ed = dma_alloc(sizeof(ed_t), 16);
        U.td = dma_alloc(NTD * sizeof(itd_t), 32);
        uint8_t *b = kmalloc(NTD * SLOTBUF + SLOTBUF);
        if (!U.ed || !U.td || !b) { kprintf("[usb] no memory for the speaker\n"); U.slot = -1; return; }
        U.buf = (uint8_t *)(((uintptr_t)b + SLOTBUF - 1) & ~(uintptr_t)(SLOTBUF - 1));
    }
    for (int k = 0; k < NTD; k++) {
        U.td[k].ctrl = 0;
        U.td[k].next = dma_addr(&U.td[(k + 1) % NTD]);
    }
    U.head = U.tail = U.n = 0;
    U.ed->headp = U.ed->tailp = dma_addr(&U.td[0]);
    usbh_iso_link(U.slot, U.ed, U.ep, U.mps, 1);
    U.on = 1;
    U.err = 0; U.acc = 0;
    U.epoch = 0; U.filled = 0;
}

static void clean(const void *p, size_t n) {
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)63; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static int clip(float v) { return v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v; }

// Catmull-Rom between ring frames; t == 0 lands exactly on a frame.
static void draw(const sound_tap_t *t, int k) {
    slot_t *s = &U.s[k];
    uint8_t *o = U.buf + k * SLOTBUF;
    const int16_t *r = t->ring;
    uint64_t m = (uint64_t)t->frames - 1, p = s->pos;
    uint32_t f = s->frac;
    for (int i = 0; i < s->n; i++) {
        int v[2];
        for (int c = 0; c < 2; c++) {
            int p1 = r[(p & m) * 2 + c];
            if (!f) { v[c] = p1; continue; }
            float p0 = r[((p - 1) & m) * 2 + c], p2 = r[((p + 1) & m) * 2 + c], p3 = r[((p + 2) & m) * 2 + c];
            float x = (float)f * (1.0f / 4294967296.0f);
            v[c] = clip(p1 + 0.5f * x * (p2 - p0 + x * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + x * (3.0f * (p1 - p2) + p3 - p0))));
        }
        for (int c = 0; c < U.ch; c++) {
            int a = U.ch == 1 ? (v[0] + v[1]) >> 1 : c < 2 ? v[c] : 0;
            for (int b = 0; b < U.sub - 2; b++) *o++ = 0;
            *o++ = (uint8_t)a; *o++ = (uint8_t)(a >> 8);
        }
        uint64_t a = (uint64_t)f + s->step;
        p += a >> 32; f = (uint32_t)a;
    }
    clean(U.buf + k * SLOTBUF, (size_t)s->n * U.ch * U.sub);
}

// Line out plays ring frame rd now; frame F of the bus is this far ahead of now.
static double behind(const sound_tap_t *t, int cur, uint16_t frame, uint64_t pos, uint32_t frac) {
    return (double)(int64_t)(pos - t->rd) + frac * (1.0 / 4294967296.0) - (int16_t)(frame - cur) * (double)t->rate / 1000.0;
}

static void steer(const sound_tap_t *t, int cur, int force) {
    double e = behind(t, cur, U.next, U.pos, U.frac);
    if (force || e > t->rate / 20.0 || e < -t->rate / 20.0) {
        double want = (int16_t)(U.next - cur) * (double)t->rate / 1000.0;
        uint64_t w = (uint64_t)want;
        U.pos = t->rd + w;
        U.frac = (uint32_t)((want - (double)w) * 4294967296.0);
        U.err = 0; e = 0;
        U.resyncs++;
    }
    U.err += (e - U.err) / 64.0;
    int ppm = (int)(U.err * 4.0);
    U.ppm = ppm > 1000 ? 1000 : ppm < -1000 ? -1000 : ppm;
    U.step = U.base - (uint64_t)((int64_t)((double)U.base * U.ppm / 1e6));
}

static void fill(const sound_tap_t *t, int k) {
    slot_t *s = &U.s[k];
    s->frame = U.next; s->pos = U.pos; s->frac = U.frac; s->acc = U.acc; s->step = U.step;
    U.acc += (uint32_t)U.rate;
    int n = (int)(U.acc / 1000);
    U.acc -= (uint32_t)n * 1000;
    if (n * U.ch * U.sub > U.mps) n = U.mps / (U.ch * U.sub);
    s->n = (uint16_t)n;
    draw(t, k);
    uint64_t adv = (uint64_t)U.frac + U.step * (uint64_t)n;
    U.pos += adv >> 32; U.frac = (uint32_t)adv;
    s->partial = U.pos + 3 > t->filled;
    uint32_t a = dma_addr(U.buf + k * SLOTBUF);
    itd_t *td = &U.td[k];
    td->next = dma_addr(&U.td[(k + 1) % NTD]);
    td->bp0 = a & ~0xFFFu;
    td->be = a + (uint32_t)(n * U.ch * U.sub) - 1;
    td->psw[0] = (uint16_t)(0xE000 | (a & 0xFFF));
    td->ctrl = (0xFu << 28) | (7u << 21) | s->frame;
    U.next++;
}

static void reap(void) {
    while (U.n) {
        itd_t *td = &U.td[U.head];
        uint32_t cc = td->ctrl >> 28;
        if (cc == 0xF) break;
        if (cc == 8) U.late++;
        else if (cc || td->psw[0] >> 12) U.bad++;
        else U.sent++;
        U.head = (U.head + 1) % NTD;
        U.n--;
    }
    if (U.ed->headp & 1) { U.ed->headp &= ~1u; U.bad++; }
}

void uac_pump(void) {
    if (U.slot < 0) return;
    uint64_t now = now_us();
    if (now - U.last_us < 400) return;
    U.last_us = now;
    if (!sound_usb_wanted()) {
        if (U.on) { stream_stop(); usbh_ctrl(U.slot, 0x01, 11, 0, (uint16_t)U.ifc, 0, 0); }
        return;
    }
    if (!U.on) {
        usbh_ctrl(U.slot, 0x01, 11, (uint16_t)U.alt, (uint16_t)U.ifc, 0, 0);
        stream_start();
        if (!U.on) return;
    }
    sound_tap_t t;
    sound_tap(&t);
    int redo = t.epoch != U.epoch;
    if (t.rate != U.src) { set_rate(t.rate); redo = 1; }
    reap();
    int cur = usbh_frame(U.slot);
    int k = U.head;
    while (k != U.tail && (int16_t)(U.s[k].frame - cur) < 2) k = (k + 1) % NTD;
    if (k != U.tail && redo) {
        U.next = U.s[k].frame; U.pos = U.s[k].pos; U.frac = U.s[k].frac; U.acc = U.s[k].acc;
        steer(&t, cur, 0);
        for (int j = k; j != U.tail; j = (j + 1) % NTD) fill(&t, j);
    } else if (t.filled != U.filled) {
        for (int j = k; j != U.tail; j = (j + 1) % NTD) {
            slot_t *s = &U.s[j];
            if (s->pos >= t.filled + 1) break;
            if (s->partial && s->pos + s->n + 3 > U.filled) { draw(&t, j); s->partial = s->pos + s->n + 3 > t.filled; }
        }
    }
    U.epoch = t.epoch; U.filled = t.filled;
    int force = 0;
    if (!U.n || (int16_t)(U.next - cur) < 2) { U.next = (uint16_t)(cur + 3); force = 1; }
    while (U.n < NSLOT && (int16_t)(U.next - cur) < AHEAD) {
        steer(&t, cur, force);
        force = 0;
        fill(&t, U.tail);
        U.tail = (U.tail + 1) % NTD;
        U.n++;
        dsb();
        U.ed->tailp = dma_addr(&U.td[U.tail]);
    }
}

int uac_slot(void) { return U.slot; }
const char *uac_name(void) { return U.slot >= 0 ? U.name : 0; }
int uac_playing(void) { return U.slot >= 0 && U.on; }

int uac_debug(char *out, int cap) {
    int n = 0;
    if (U.slot < 0) return snprintf(out, (size_t)cap, "usb speaker: none\n");
    n += snprintf(out + n, (size_t)(cap - n), "usb speaker: %s, interface %d alt %d ep %d mps %d sync %d, %d ch x %d bytes, %d Hz from %d Hz\n",
                  U.name, U.ifc, U.alt, U.ep, U.mps, U.sync, U.ch, U.sub, U.rate, U.src);
    n += snprintf(out + n, (size_t)(cap - n), "  rates:");
    for (int i = 0; i < U.nrates; i++) n += snprintf(out + n, (size_t)(cap - n), " %u", U.rates[i]);
    if (!U.nrates) n += snprintf(out + n, (size_t)(cap - n), " %d..%d", U.lo, U.hi);
    n += snprintf(out + n, (size_t)(cap - n), "%s\n  %s, queued %d (to frame %u, now %d), off by %d frames, %d ppm\n",
                  U.freq_ctl ? " (settable)" : "", U.on ? "streaming" : "stopped", U.n, (unsigned)U.next,
                  U.on ? usbh_frame(U.slot) : -1, (int)U.err, U.ppm);
    n += snprintf(out + n, (size_t)(cap - n), "  packets %u ok, %u bad, %u late, %u resyncs\n", U.sent, U.bad, U.late, U.resyncs);
    if (U.ed) n += snprintf(out + n, (size_t)(cap - n), "  ed %08x head %08x tail %08x next %08x\n",
                            U.ed->ctrl, U.ed->headp, U.ed->tailp, U.ed->next);
    n += snprintf(out + n, (size_t)(cap - n), "  config (%d):", U.cfg_len);
    for (int i = 0; i < U.cfg_len && n < cap - 8; i++) n += snprintf(out + n, (size_t)(cap - n), "%s%02x", i % 32 ? " " : "\n   ", U.cfg[i]);
    if (n < cap - 2) n += snprintf(out + n, (size_t)(cap - n), "\n");
    return n;
}
