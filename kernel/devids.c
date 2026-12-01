#include <stdint.h>
#include "devids.h"
#include "inflate.h"
#include "kheap.h"
#include "string.h"
#include "stdio.h"

// The blob is inflated on the first lookup and kept; 1.5 MB is cheaper than a slow Device Manager.
extern const uint8_t _binary_ids_bin_start[], _binary_ids_bin_end[];

struct vend { uint16_t id, pad; uint32_t name, first; };
struct dev  { uint16_t id, pad; uint32_t name; };
struct cls  { uint8_t c, s, p, pad; uint32_t name; };

static const uint8_t *db;
static int tried;
static const struct vend *vt[2];
static const struct dev  *dt[2];
static const struct cls  *ct[2];
static uint32_t nv[2], nd[2], nc[2];
static const char *str;
static uint32_t nstr;

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static int load(void) {
    if (db) return 1;
    if (tried) return 0;
    tried = 1;
    const uint8_t *z = _binary_ids_bin_start;
    uint32_t zlen = (uint32_t)(_binary_ids_bin_end - _binary_ids_bin_start);
    if (zlen < 8) return 0;
    uint32_t raw = rd32(z), got = 0;
    uint8_t *buf = kmalloc(raw);
    if (!buf) return 0;
    if (inflate_raw(z + 4, zlen - 4, buf, raw, &got) != 0 || got != raw || memcmp(buf, "BIDS", 4)) {
        kfree(buf);
        return 0;
    }
    const uint8_t *h = buf + 8;
    for (int i = 0; i < 2; i++, h += 24) {
        vt[i] = (const struct vend *)(buf + rd32(h));      nv[i] = rd32(h + 4);
        dt[i] = (const struct dev *)(buf + rd32(h + 8));   nd[i] = rd32(h + 12);
        ct[i] = (const struct cls *)(buf + rd32(h + 16));  nc[i] = rd32(h + 20);
    }
    str = (const char *)buf + rd32(h);
    nstr = rd32(h + 4);
    db = buf;
    return 1;
}

static const char *S(uint32_t off) { return off < nstr ? str + off : 0; }

static int find_vendor(int k, uint16_t id) {
    if (!load()) return -1;
    int lo = 0, hi = (int)nv[k] - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (vt[k][mid].id == id) return mid;
        if (vt[k][mid].id < id) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static const char *vendor(int k, uint16_t v) {
    int i = find_vendor(k, v);
    return i < 0 ? 0 : S(vt[k][i].name);
}

static const char *device(int k, uint16_t v, uint16_t d) {
    int i = find_vendor(k, v);
    if (i < 0) return 0;
    int lo = (int)vt[k][i].first, hi = (int)vt[k][i + 1].first - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (dt[k][mid].id == d) return S(dt[k][mid].name);
        if (dt[k][mid].id < d) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

// Most specific match wins: class/sub/prog, then class/sub, then class.
static const char *klass(int k, uint8_t c, uint8_t s, uint8_t p) {
    if (!load()) return 0;
    const char *best = 0;
    int depth = 0;
    for (uint32_t i = 0; i < nc[k]; i++) {
        const struct cls *e = &ct[k][i];
        if (e->c != c) continue;
        int d = e->s == 0xFF ? 1 : e->s != s ? 0 : e->p == 0xFF ? 2 : e->p == p ? 3 : 0;
        if (d > depth) { depth = d; best = S(e->name); }
    }
    return best;
}

const char *devid_pci_vendor(uint16_t v)                       { return vendor(0, v); }
const char *devid_pci_device(uint16_t v, uint16_t d)           { return device(0, v, d); }
const char *devid_pci_class(uint8_t c, uint8_t s, uint8_t p)   { return klass(0, c, s, p); }
const char *devid_usb_vendor(uint16_t v)                       { return vendor(1, v); }
const char *devid_usb_product(uint16_t v, uint16_t p)          { return device(1, v, p); }
const char *devid_usb_class(uint8_t c, uint8_t s, uint8_t p)   { return klass(1, c, s, p); }

static int ends_with(const char *s, int n, const char *tail) {
    int t = (int)strlen(tail);
    return n >= t && memcmp(s + n - t, tail, (size_t)t) == 0;
}

const char *devid_short(const char *v, char *buf, int cap) {
    if (!v || cap < 2) return v;
    const char *lb = strchr(v, '[');
    const char *rb = lb ? strchr(lb, ']') : 0;
    if (lb && rb && rb - lb > 1 && rb - lb < cap) {
        memcpy(buf, lb + 1, (size_t)(rb - lb - 1));
        buf[rb - lb - 1] = 0;
        return buf;
    }
    int n = (int)strlen(v);
    if (n >= cap) n = cap - 1;
    memcpy(buf, v, (size_t)n);
    buf[n] = 0;
    static const char *const junk[] = {
        " Corporation", " Corp.", " Corp", " Inc.", " Inc", ",", " Co., Ltd.", " Co., Ltd", " Co.,Ltd.",
        " Ltd.", " Ltd", " Technology", " Technologies", " Semiconductor", " International", " Electronics",
        " GmbH", " AG", " S.A.", " B.V.", " AB", " Limited", " Incorporated", " Computer", " Systems",
    };
    for (int again = 1; again; ) {
        again = 0;
        for (unsigned i = 0; i < sizeof junk / sizeof *junk; i++)
            if (ends_with(buf, n, junk[i]) && n > (int)strlen(junk[i]) + 1) {
                n -= (int)strlen(junk[i]);
                buf[n] = 0;
                again = 1;
            }
    }
    return buf;
}

static void name(int k, uint16_t v, uint16_t d, char *out, int cap) {
    char sv[40];
    const char *vn = vendor(k, v), *dn = device(k, v, d);
    if (vn && dn) snprintf(out, (size_t)cap, "%s %s", devid_short(vn, sv, sizeof sv), dn);
    else if (vn)  snprintf(out, (size_t)cap, "%s device %04x", devid_short(vn, sv, sizeof sv), d);
    else          snprintf(out, (size_t)cap, "Device %04x:%04x", v, d);
}

void devid_pci_name(uint16_t v, uint16_t d, char *out, int cap) { name(0, v, d, out, cap); }
void devid_usb_name(uint16_t v, uint16_t p, char *out, int cap) { name(1, v, p, out, cap); }

int devid_counts(int *pv, int *pd, int *uv, int *ud) {
    if (!load()) return 0;
    if (pv) *pv = (int)nv[0];
    if (pd) *pd = (int)nd[0];
    if (uv) *uv = (int)nv[1];
    if (ud) *ud = (int)nd[1];
    return 1;
}
