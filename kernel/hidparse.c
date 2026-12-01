#include <stdint.h>
#include "hidparse.h"
#include "string.h"

#define MAX_IDS 16

// Walks the descriptor once, keeping a bit cursor per report ID, and settles on the first
// report that carries both X and Y from the Generic Desktop page.
int hid_parse_pointer(const uint8_t *d, int len, struct hid_pointer *out) {
    struct hid_pointer cand[MAX_IDS];
    uint16_t cursor[MAX_IDS];
    uint8_t ids[MAX_IDS];
    int nids = 1;
    memset(cand, 0, sizeof cand);
    memset(cursor, 0, sizeof cursor);
    ids[0] = 0;

    uint32_t page = 0, rsize = 0, rcount = 0;
    int32_t lmin = 0, lmax = 0;
    uint32_t usages[16], nusage = 0, umin = 0, umax = 0;
    int cur = 0, has_range = 0;

    for (int i = 0; i < len; ) {
        uint8_t b = d[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }  // long item: skip
        int sz = b & 3; if (sz == 3) sz = 4;
        if (i + 1 + sz > len) break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        int32_t sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        uint8_t tag = b & 0xFC;
        i += 1 + sz;

        switch (tag) {
        case 0x04: page = v; break;
        case 0x14: lmin = sv; break;
        case 0x24: lmax = sz == 1 && sv < 0 && lmin >= 0 ? (int32_t)(uint8_t)v : sv; break;
        case 0x74: rsize = v; break;
        case 0x94: rcount = v; break;
        case 0x84: {
            int k = 0;
            while (k < nids && ids[k] != (uint8_t)v) k++;
            if (k == nids && nids < MAX_IDS) { ids[nids] = (uint8_t)v; cand[nids].report_id = (uint8_t)v; nids++; }
            cur = k < MAX_IDS ? k : 0;
            break;
        }
        case 0x08: if (nusage < 16) usages[nusage++] = sz == 4 ? v : (page << 16) | v; break;
        case 0x18: umin = sz == 4 ? v : (page << 16) | v; has_range = 1; break;
        case 0x28: umax = sz == 4 ? v : (page << 16) | v; has_range = 1; break;
        case 0x80: {  // Input
            struct hid_pointer *p = &cand[cur];
            int constant = v & 1, relative = (v >> 2) & 1;
            for (uint32_t n = 0; n < rcount; n++) {
                uint32_t u = nusage ? usages[n < nusage ? n : nusage - 1]
                           : has_range ? umin + n : 0;
                uint16_t off = (uint16_t)(cursor[cur] + n * rsize);
                if (constant || !u) continue;
                struct hid_field f = { off, (uint16_t)rsize, 1, (uint8_t)(lmin < 0), lmin, lmax };
                if (u == 0x10030 && !p->x.valid) { p->x = f; p->absolute = !relative; }
                else if (u == 0x10031 && !p->y.valid) p->y = f;
                else if (u == 0x10038 && !p->wheel.valid) p->wheel = f;
                else if ((u >> 16) == 9 && rsize == 1 && !p->buttons.valid) {
                    p->buttons = f;
                    p->nbuttons = (uint8_t)(has_range && umax >= umin ? umax - umin + 1 : rcount);
                }
            }
            cursor[cur] = (uint16_t)(cursor[cur] + rsize * rcount);
            nusage = 0; has_range = 0;
            break;
        }
        case 0x90: case 0xB0: cursor[cur] = (uint16_t)(cursor[cur] + rsize * rcount); nusage = 0; has_range = 0; break;
        case 0xA0: case 0xC0: nusage = 0; has_range = 0; break;
        }
    }
    for (int k = 0; k < nids; k++)
        if (cand[k].x.valid && cand[k].y.valid) {
            *out = cand[k];
            return 1;
        }
    return 0;
}

int32_t hid_get(const uint8_t *r, int len, const struct hid_field *f, int id_byte) {
    if (!f->valid || !f->size || f->size > 32) return 0;
    uint32_t v = 0;
    uint32_t base = id_byte ? 8u : 0u;
    for (uint32_t i = 0; i < f->size; i++) {
        uint32_t bit = base + f->off + i;
        if ((int)(bit / 8) >= len) break;
        if (r[bit / 8] & (1u << (bit % 8))) v |= 1u << i;
    }
    if (f->sign && f->size < 32 && (v & (1u << (f->size - 1)))) v |= ~0u << f->size;
    return (int32_t)v;
}
