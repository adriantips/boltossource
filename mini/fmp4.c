#include <stdint.h>
#include "fmp4.h"
#include "string.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

typedef struct { const uint8_t *p; uint32_t len; } span_t;

// Finds the first child box of that type in [p, p+len). Children only, no digging.
static int child(const uint8_t *p, uint32_t len, const char *type, span_t *out) {
    uint32_t o = 0;
    while (o + 8 <= len) {
        uint64_t sz = be32(p + o);
        uint32_t hdr = 8;
        if (sz == 1) { if (o + 16 > len) return 0; sz = be64(p + o + 8); hdr = 16; }
        else if (sz == 0) sz = len - o;
        if (sz < hdr || o + sz > len) return 0;
        if (!memcmp(p + o + 4, type, 4)) { out->p = p + o + hdr; out->len = (uint32_t)sz - hdr; return 1; }
        o += (uint32_t)sz;
    }
    return 0;
}

static int path(const uint8_t *p, uint32_t len, const char *const *types, int n, span_t *out) {
    span_t s = { p, len };
    for (int i = 0; i < n; i++) if (!child(s.p, s.len, types[i], &s)) return 0;
    *out = s;
    return 1;
}

// MPEG-4 descriptor length: up to four 7-bit bytes.
static int desc_len(const uint8_t *p, uint32_t len, uint32_t *at) {
    uint32_t n = 0;
    for (int i = 0; i < 4 && *at < len; i++) {
        uint8_t b = p[(*at)++];
        n = n << 7 | (b & 0x7F);
        if (!(b & 0x80)) return (int)n;
    }
    return -1;
}

static int esds_asc(const uint8_t *p, uint32_t len, fmp4_init_t *o) {
    uint32_t at = 4;
    while (at + 2 <= len) {
        uint8_t tag = p[at++];
        int n = desc_len(p, len, &at);
        if (n < 0 || at + (uint32_t)n > len) return -1;
        if (tag == 0x03) {
            uint8_t fl = p[at + 2];
            at += 3;
            if (fl & 0x80) at += 2;
            if (fl & 0x40) at += 1 + p[at];
            if (fl & 0x20) at += 2;
            continue;
        }
        if (tag == 0x04) { at += 13; continue; }
        if (tag == 0x05) {
            if (n > (int)sizeof o->asc) n = sizeof o->asc;
            memcpy(o->asc, p + at, (size_t)n);
            o->asc_len = n;
            return 0;
        }
        at += (uint32_t)n;
    }
    return -1;
}

int fmp4_init(const uint8_t *p, uint32_t len, fmp4_init_t *o) {
    memset(o, 0, sizeof *o);
    span_t moov, trak, s;
    if (!child(p, len, "moov", &moov)) return -1;
    uint32_t off = 0;
    for (;;) {
        if (!child(moov.p + off, moov.len - off, "trak", &trak)) return -1;
        static const char *const hd[] = { "mdia", "hdlr" };
        if (path(trak.p, trak.len, hd, 2, &s) && s.len >= 12 && !memcmp(s.p + 8, "soun", 4)) break;
        off = (uint32_t)(trak.p + trak.len - moov.p);
    }
    static const char *const md[] = { "mdia", "mdhd" };
    if (path(trak.p, trak.len, md, 2, &s) && s.len >= 24)
        o->timescale = s.p[0] == 1 ? be32(s.p + 20) : be32(s.p + 12);
    static const char *const sd[] = { "mdia", "minf", "stbl", "stsd" };
    if (!path(trak.p, trak.len, sd, 4, &s) || s.len < 8) return -1;
    span_t ent = { s.p + 8, s.len - 8 }, mp4a, esds;
    if (!child(ent.p, ent.len, "mp4a", &mp4a) || mp4a.len < 28) return -1;
    o->channels = mp4a.p[17];
    o->rate = (int)(be32(mp4a.p + 24) >> 16);
    if (!child(mp4a.p + 28, mp4a.len - 28, "esds", &esds) || esds_asc(esds.p, esds.len, o)) return -1;
    static const char *const el[] = { "edts", "elst" };
    if (path(trak.p, trak.len, el, 2, &s) && s.len >= 8 && be32(s.p + 4) >= 1) {
        int64_t mt = s.p[0] == 1 ? (int64_t)be64(s.p + 16) : (int32_t)be32(s.p + 12);
        if (mt > 0) o->skip = mt;
    }
    return 0;
}

int fmp4_frames(const uint8_t *p, uint32_t len, fmp4_frame_t *out, int max, uint64_t *first_dts) {
    int n = 0, got_dts = 0;
    uint32_t o = 0;
    while (o + 8 <= len) {
        uint64_t sz = be32(p + o);
        uint32_t hdr = 8;
        if (sz == 1) { if (o + 16 > len) break; sz = be64(p + o + 8); hdr = 16; }
        else if (sz == 0) sz = len - o;
        if (sz < hdr || o + sz > len) break;
        if (!memcmp(p + o + 4, "moof", 4)) {
            const uint8_t *moof = p + o;
            span_t traf, tfhd, trun, tfdt;
            if (!child(moof + hdr, (uint32_t)sz - hdr, "traf", &traf)) return -1;
            if (!child(traf.p, traf.len, "tfhd", &tfhd) || tfhd.len < 8) return -1;
            uint32_t ff = be32(tfhd.p) & 0xFFFFFF, at = 8, def_size = 0;
            uint64_t base = (uint64_t)(moof - p);
            if (ff & 0x01) { base = be64(tfhd.p + at); at += 8; }
            if (ff & 0x02) at += 4;
            if (ff & 0x08) at += 4;
            if (ff & 0x10) { def_size = be32(tfhd.p + at); at += 4; }
            if (!got_dts && child(traf.p, traf.len, "tfdt", &tfdt) && tfdt.len >= 8) {
                if (first_dts) *first_dts = tfdt.p[0] == 1 ? be64(tfdt.p + 4) : be32(tfdt.p + 4);
                got_dts = 1;
            }
            uint32_t toff = 0;
            while (child(traf.p + toff, traf.len - toff, "trun", &trun)) {
                if (trun.len < 8) return -1;
                uint32_t tf = be32(trun.p) & 0xFFFFFF, cnt = be32(trun.p + 4), k = 8;
                uint64_t data = base;
                if (tf & 0x001) { data = base + (uint64_t)(int32_t)be32(trun.p + k); k += 4; }
                if (tf & 0x004) k += 4;
                uint32_t per = ((tf & 0x100) ? 4 : 0) + ((tf & 0x200) ? 4 : 0) + ((tf & 0x400) ? 4 : 0) + ((tf & 0x800) ? 4 : 0);
                for (uint32_t i = 0; i < cnt; i++) {
                    if (k + per > trun.len) return -1;
                    uint32_t q = k + ((tf & 0x100) ? 4 : 0);
                    uint32_t size = (tf & 0x200) ? be32(trun.p + q) : def_size;
                    k += per;
                    if (!size || data + size > len) return -1;
                    if (n < max) { out[n].off = (uint32_t)data; out[n].size = size; }
                    n++;
                    data += size;
                }
                base = data;
                toff = (uint32_t)(trun.p + trun.len - traf.p);
            }
        }
        o += (uint32_t)sz;
    }
    return n;
}
