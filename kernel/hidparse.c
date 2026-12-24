#include <stdint.h>
#include "hidparse.h"
#include "string.h"

#define MAX_IDS    16
#define MAX_RANGES 32

struct globals { uint32_t page, size, count, umax; int32_t lo, hi; int id; };
struct range   { uint32_t a, b; int full; };   // full: it named its page itself

static int id_slot(struct hidmap *m, uint32_t id) {
    for (int i = 0; i < m->nid; i++) if (m->ids[i] == id) return i;
    if (m->nid == MAX_IDS) return -1;
    m->ids[m->nid] = (uint8_t)id;
    return m->nid++;
}

// The volume keys and friends, as the keyboard page would number them.
static uint8_t media_key(uint32_t u) {
    switch (u) {
    case 0xE2: return 0x7F;   // mute
    case 0xE9: return 0x80;   // louder
    case 0xEA: return 0x81;   // quieter
    case 0xCD: return 0xE8;   // play
    case 0xB6: return 0xEA;   // previous
    case 0xB5: return 0xEB;   // next
    default:   return 0;
    }
}

static void add_field(struct hidmap *m, const struct globals *g, int kind, uint32_t at, uint32_t n,
                      uint32_t use, int rel, int array) {
    if (m->nf == (int)(sizeof m->f / sizeof m->f[0]) || !g->size || g->size > 32) return;
    if (kind >= HID_X)   // ten fingers on a screen are still one pointer
        for (int i = 0; i < m->nf; i++) if (m->f[i].id == g->id && m->f[i].kind == kind) return;
    struct hid_field *f = &m->f[m->nf++];
    f->id = (uint8_t)g->id; f->kind = (uint8_t)kind; f->size = (uint8_t)g->size;
    f->rel = (uint8_t)rel; f->array = (uint8_t)array;
    f->at = (uint16_t)at; f->n = (uint16_t)n; f->use = (uint16_t)use;
    f->lo = g->lo;
    f->hi = g->lo >= 0 && g->hi < g->lo ? (int32_t)g->umax : g->hi;   // 0xFF meant 255, not -1
    if (kind == HID_KEY || kind == HID_MEDIA) m->keys = 1;
    if (kind == HID_X && !rel) m->absolute = 1;
}

// One Input item: match its fields up with the usages named before it.
static void add_input(struct hidmap *m, const struct globals *g, uint32_t flags, uint32_t at,
                      const struct range *r, int nr, uint32_t app) {
    int array = !(flags & 2), rel = (flags >> 2) & 1;
    // a gamepad has an X and a Y too, but nobody wants to steer the pointer with it
    int points = app == 0x10001 || app == 0x10002 || (app >> 16 == 0xD && app != 0xD0005);
    if (array) {
        // each number picks one from the list, and the list can come in several parts
        struct globals part = *g;
        int64_t top = g->lo >= 0 && g->hi < g->lo ? (int64_t)g->umax : g->hi;
        for (int k = 0; k < nr; k++) {
            uint32_t page = r[k].a >> 16, n = r[k].b >= r[k].a ? r[k].b - r[k].a + 1 : 1;
            int64_t last = nr == 1 ? top : (int64_t)part.lo + n - 1;
            part.hi = (int32_t)(last < top ? last : top); part.umax = (uint32_t)part.hi;
            if (part.lo <= part.hi && (page == 7 || page == 0xC))
                add_field(m, &part, page == 7 ? HID_KEY : HID_MEDIA, at, g->count, r[k].a & 0xFFFF, 0, 1);
            part.lo += (int32_t)n;
        }
        return;
    }
    uint32_t left = g->count;
    for (int k = 0; k < nr && left; k++) {
        uint32_t page = r[k].a >> 16, u = r[k].a & 0xFFFF;
        uint32_t n = r[k].b >= r[k].a ? r[k].b - r[k].a + 1 : 1;
        if (n > left) n = left;
        if (page == 7) add_field(m, g, HID_KEY, at, n, u, 0, 0);
        else if (page == 9 && points) add_field(m, g, HID_BTN, at, n, u, 0, 0);
        else if (page == 0xC) {
            int any = 0;
            for (uint32_t i = 0; i < n; i++) any |= media_key(u + i);
            if (any) add_field(m, g, HID_MEDIA, at, n, u, 0, 0);
        } else if (page == 1 && points)
            for (uint32_t i = 0; i < n; i++) {
                int kind = u + i == 0x30 ? HID_X : u + i == 0x31 ? HID_Y : u + i == 0x38 ? HID_WHEEL : 0;
                if (kind) add_field(m, g, kind, at + i * g->size, 1, 0, rel, 0);
            }
        at += n * g->size; left -= n;
    }
}

int hid_learn(const uint8_t *d, int len, struct hidmap *m) {
    struct globals g, saved[4];
    struct range r[MAX_RANGES];   // usages waiting for the next field
    uint32_t cursor[MAX_IDS], app = 0;
    int nsaved = 0, depth = 0, nr = 0, half = 0;
    memset(m, 0, sizeof *m); memset(&g, 0, sizeof g); memset(cursor, 0, sizeof cursor);
    m->nid = 1;

    for (int i = 0; i < len; ) {
        uint8_t b = d[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }   // long item: skip
        int sz = b & 3; if (sz == 3) sz = 4;
        if (i + 1 + sz > len) break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        int32_t sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        i += 1 + sz;

        if ((b & 0x0C) == 0) {   // the usages belong to this one
            for (int k = 0; k < nr; k++) if (!r[k].full) { r[k].a |= g.page << 16; r[k].b |= g.page << 16; }
            half = 0;
        }
        switch (b & 0xFC) {
        case 0x04: g.page = v; break;
        case 0x14: g.lo = sv; break;
        case 0x24: g.hi = sv; g.umax = v; break;
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        case 0x84:
            if (!m->named) { m->named = 1; m->nid = 0; }
            g.id = id_slot(m, v);
            break;
        case 0xA4: if (nsaved < 4) saved[nsaved++] = g; break;
        case 0xB4: if (nsaved) g = saved[--nsaved]; break;
        // Which page they're on gets decided at the end: some keyboards name it after the usages. And some say "up to" before "from".
        case 0x08: if (nr < MAX_RANGES) { r[nr].a = r[nr].b = v; r[nr].full = sz == 4; nr++; } half = 0; break;
        case 0x18: if (half == 0x28) { r[nr - 1].a = v; half = 0; }
                   else if (nr < MAX_RANGES) { r[nr].a = r[nr].b = v; r[nr].full = sz == 4; nr++; half = 0x18; }
                   break;
        case 0x28: if (half == 0x18) { r[nr - 1].b = v; half = 0; }
                   else if (nr < MAX_RANGES) { r[nr].a = r[nr].b = v; r[nr].full = sz == 4; nr++; half = 0x28; }
                   break;
        case 0xA0: if (!depth++) app = nr ? r[0].a : 0; nr = 0; break;
        case 0xC0: if (depth) depth--; nr = 0; break;
        case 0x90: case 0xB0: nr = 0; break;   // lights and settings travel separately
        case 0x80:
            if (g.id >= 0 && g.count <= 4096 && g.size <= 4096) {
                uint32_t at = cursor[g.id];
                cursor[g.id] += g.count * g.size;
                if (cursor[g.id] > 65535) return 0;
                if (!(v & 1)) add_input(m, &g, v, at, r, nr, app);
            }
            nr = 0;
            break;
        }
    }

    int x = 0, y = 0;
    for (int i = 0; i < m->nf; i++) { x |= m->f[i].kind == HID_X; y |= m->f[i].kind == HID_Y; }
    m->ptr = x && y;
    for (int i = 0; i < m->nid; i++) {
        int bytes = (int)(cursor[i] + 7) / 8 + m->named;
        if (bytes > m->bytes) m->bytes = bytes;
    }
    return m->keys || m->ptr;
}

static uint32_t get_bits(const uint8_t *r, uint32_t at, uint32_t n) {
    uint32_t v = 0;
    for (uint32_t i = 0; i < n; i++) v |= (uint32_t)(r[(at + i) >> 3] >> ((at + i) & 7) & 1) << i;
    return v;
}

static void held_keys(const struct hidmap *m, uint32_t *all) {
    memset(all, 0, 32);
    for (int i = 0; i < MAX_IDS; i++) for (int k = 0; k < 8; k++) all[k] |= m->down[i][k];
}

static void set_keys(struct hidmap *m, int id, const uint32_t *now, hid_key_fn key) {
    uint32_t was[8], is[8];
    held_keys(m, was);
    memcpy(m->down[id], now, sizeof m->down[id]);
    held_keys(m, is);
    // Shift and friends first: they decide what the other keys in the same report mean.
    for (int pass = 0; pass < 2; pass++)
        for (int u = 4; u < 256; u++) {
            uint32_t bit = 1u << (u & 31);
            if ((u >= 0xE0 && u < 0xE8) == !pass && ((was[u >> 5] ^ is[u >> 5]) & bit))
                key((uint8_t)u, (is[u >> 5] & bit) != 0);
        }
}

static uint8_t holders[8];   // how many mice hold each button
static uint8_t set_buttons(struct hidmap *m, uint8_t now) {
    uint8_t all = 0;
    for (int i = 0; i < 8; i++) {
        int was = m->buttons >> i & 1, is = now >> i & 1;
        if (is && !was) holders[i]++;
        if (was && !is && holders[i]) holders[i]--;
        if (holders[i]) all |= (uint8_t)(1 << i);
    }
    m->buttons = now;
    return all;
}

void hid_feed(struct hidmap *m, const uint8_t *r, int len, hid_key_fn key, struct hid_move *mv) {
    int id = 0;
    memset(mv, 0, sizeof *mv);
    if (len < 1) return;
    if (m->named) {
        while (id < m->nid && m->ids[id] != r[0]) id++;
        if (id == m->nid) return;
        r++; len--;
    }

    uint32_t now[8] = { 0 }, end = (uint32_t)len * 8;
    int typed = 0, touched = 0, x = 0, y = 0, wheel = 0;
    uint8_t btn = m->buttons;
    const struct hid_field *fx = 0, *fy = 0;
    for (int i = 0; i < m->nf; i++) {
        const struct hid_field *f = &m->f[i];
        if (f->id != id) continue;
        for (uint32_t n = 0; n < f->n && f->at + (n + 1) * f->size <= end; n++) {
            uint32_t raw = get_bits(r, f->at + n * f->size, f->size);
            int32_t v = (int32_t)raw;
            if (f->lo < 0 && f->size < 32 && raw >> (f->size - 1)) v = (int32_t)(raw | ~0u << f->size);
            switch (f->kind) {
            case HID_KEY: case HID_MEDIA: {
                uint32_t u = f->use + n;
                typed = 1;
                if (f->array) {
                    if (v < f->lo || v > f->hi) break;
                    u = f->use + (uint32_t)(v - f->lo);
                } else if (!raw) break;
                if (f->kind == HID_MEDIA) u = media_key(u);
                else if (u == 1) return;   // too many keys at once, so it doesn't know either
                if (u >= 4 && u < 256) now[u >> 5] |= 1u << (u & 31);
                break;
            }
            case HID_BTN: {
                uint32_t k = f->use + n - 1;
                touched = 1;
                if (k < 8) btn = (uint8_t)(raw ? btn | 1u << k : btn & ~(1u << k));
                break;
            }
            case HID_X: x = v; fx = f; break;
            case HID_Y: y = v; fy = f; break;
            case HID_WHEEL: wheel = v; touched = 1; break;
            }
        }
    }

    if (typed) set_keys(m, id, now, key);
    if (!m->ptr || (!touched && !fx)) return;
    int clicked = btn != m->buttons;
    mv->buttons = set_buttons(m, btn);
    mv->wheel = wheel;
    if (fx && fy && !fx->rel) {
        int64_t w = (int64_t)fx->hi - fx->lo, h = (int64_t)fy->hi - fy->lo;
        if (w > 0 && h > 0 && x >= fx->lo && x <= fx->hi && y >= fy->lo && y <= fy->hi) {
            mv->x = (int)(((int64_t)x - fx->lo) * 32767 / w);
            mv->y = (int)(((int64_t)y - fy->lo) * 32767 / h);
            mv->any = mv->absolute = 1;
            return;
        }
        x = y = 0;   // the pen left the tablet
    }
    mv->x = x; mv->y = y;
    mv->any = x || y || wheel || clicked;
}

void hid_let_go(struct hidmap *m, hid_key_fn key, struct hid_move *mv) {
    uint32_t none[8] = { 0 };
    memset(mv, 0, sizeof *mv);
    for (int i = 0; i < MAX_IDS; i++) set_keys(m, i, none, key);
    if (m->buttons) { mv->buttons = set_buttons(m, 0); mv->any = 1; }
}
