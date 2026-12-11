#include <stdint.h>
#include "mini.h"
#include "string.h"

#define FDT_MAGIC      0xD00DFEEDu
#define FDT_BEGIN_NODE 1
#define FDT_END_NODE   2
#define FDT_PROP       3
#define FDT_NOP        4
#define FDT_END        9

static uint32_t be32(const void *p) {
    const uint8_t *b = (const uint8_t *)p;
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}

int fdt_valid(const void *fdt) {
    return fdt && ((uintptr_t)fdt & 3) == 0 && be32(fdt) == FDT_MAGIC;
}

static int comp_match(const char *name, const char *want, int wlen) {
    if (strncmp(name, want, (size_t)wlen) != 0) return 0;
    return name[wlen] == 0 || (name[wlen] == '@' && !memchr(want, '@', (size_t)wlen));
}

static const void *find_prop(const void *fdt, const char *path, const char *prop, int *len_out) {
    if (!fdt_valid(fdt)) return 0;
    const uint8_t *base = (const uint8_t *)fdt;
    const uint8_t *p = base + be32(base + 8);
    const char *strs = (const char *)base + be32(base + 12);

    const char *comps[8]; int clen[8]; int ncomp = 0;
    for (const char *s = path; *s && ncomp < 8; ) {
        while (*s == '/') s++;
        if (!*s) break;
        const char *e = s; while (*e && *e != '/') e++;
        comps[ncomp] = s; clen[ncomp] = (int)(e - s); ncomp++;
        s = e;
    }

    int depth = -1;
    int matched = 0;
    for (int guard = 0; guard < 200000; guard++) {
        uint32_t tok = be32(p); p += 4;
        if (tok == FDT_BEGIN_NODE) {
            const char *name = (const char *)p;
            size_t n = strlen(name);
            p += (n + 4) & ~3u;
            depth++;
            if (depth == 0) matched = 0;
            else if (matched == depth - 1 && depth <= ncomp &&
                     comp_match(name, comps[depth - 1], clen[depth - 1]))
                matched = depth;
        } else if (tok == FDT_END_NODE) {
            if (matched == depth) matched = depth - 1;
            depth--;
        } else if (tok == FDT_PROP) {
            uint32_t len = be32(p), nameoff = be32(p + 4);
            const uint8_t *val = p + 8;
            p += 8 + ((len + 3) & ~3u);
            if (depth == ncomp && matched == ncomp && strcmp(strs + nameoff, prop) == 0) {
                if (len_out) *len_out = (int)len;
                return val;
            }
        } else if (tok == FDT_NOP) {
        } else {
            break;
        }
    }
    return 0;
}

const char *fdt_prop_str(const void *fdt, const char *path, const char *prop) {
    int len = 0;
    const char *v = (const char *)find_prop(fdt, path, prop, &len);
    return (v && len > 0 && v[len - 1] == 0) ? v : 0;
}

const char *fdt_root_compat(const void *fdt) { return fdt_prop_str(fdt, "/", "compatible"); }
const char *fdt_model(const void *fdt)       { return fdt_prop_str(fdt, "/", "model"); }

int fdt_compat_has(const void *fdt, const char *s) {
    int len = 0;
    const char *v = (const char *)find_prop(fdt, "/", "compatible", &len);
    for (int i = 0; v && i < len; ) {
        if (strcmp(v + i, s) == 0) return 1;
        i += (int)strlen(v + i) + 1;
    }
    return 0;
}

int fdt_memory(const void *fdt, uint64_t *base, uint64_t *size) {
    int len = 0;
    const uint8_t *ac = find_prop(fdt, "/", "#address-cells", 0);
    const uint8_t *sc = find_prop(fdt, "/", "#size-cells", 0);
    uint32_t na = ac ? be32(ac) : 2, ns = sc ? be32(sc) : 1;
    const uint8_t *reg = find_prop(fdt, "/memory", "reg", &len);
    if (!reg || len < (int)(4 * (na + ns))) return 0;
    uint64_t b = 0, s = 0;
    for (uint32_t i = 0; i < na; i++) b = (b << 32) | be32(reg + 4 * i);
    for (uint32_t i = 0; i < ns; i++) s = (s << 32) | be32(reg + 4 * (na + i));
    *base = b; *size = s;
    return 1;
}

// Node offsets below are from the start of the structure block, pointing at a node's BEGIN token.
static const uint8_t *sblock(const void *fdt) { return (const uint8_t *)fdt + be32((const uint8_t *)fdt + 8); }
static const char *strings(const void *fdt) { return (const char *)fdt + be32((const uint8_t *)fdt + 12); }

const void *fdt_node_prop(const void *fdt, int node, const char *prop, int *len) {
    if (!fdt_valid(fdt) || node < 0) return 0;
    const uint8_t *p = sblock(fdt) + node;
    if (be32(p) != FDT_BEGIN_NODE) return 0;
    p += 4;
    p += (strlen((const char *)p) + 4) & ~3u;
    for (int guard = 0; guard < 4096; guard++) {
        uint32_t tok = be32(p);
        if (tok == FDT_NOP) { p += 4; continue; }
        if (tok != FDT_PROP) return 0;
        uint32_t l = be32(p + 4), nameoff = be32(p + 8);
        if (strcmp(strings(fdt) + nameoff, prop) == 0) {
            if (len) *len = (int)l;
            return p + 12;
        }
        p += 12 + ((l + 3) & ~3u);
    }
    return 0;
}

const char *fdt_node_str(const void *fdt, int node, const char *prop) {
    int len = 0;
    const char *v = (const char *)fdt_node_prop(fdt, node, prop, &len);
    return (v && len > 0 && v[len - 1] == 0) ? v : 0;
}

static int in_list(const void *fdt, int node, const char *prop, const char *val) {
    int len = 0;
    const char *v = (const char *)fdt_node_prop(fdt, node, prop, &len);
    for (int i = 0; v && i < len; i += (int)strlen(v + i) + 1)
        if (strcmp(v + i, val) == 0) return 1;
    return 0;
}

// The next node after `from` (-1: from the top) whose string list `prop` holds `val`.
int fdt_find_node(const void *fdt, int from, const char *prop, const char *val, int *parent) {
    if (!fdt_valid(fdt)) return -1;
    const uint8_t *s = sblock(fdt), *p = s;
    int stack[16], depth = -1;
    for (int guard = 0; guard < 200000; guard++) {
        int off = (int)(p - s);
        uint32_t tok = be32(p); p += 4;
        if (tok == FDT_BEGIN_NODE) {
            depth++;
            if (depth < 16) stack[depth] = off;
            p += (strlen((const char *)p) + 4) & ~3u;
            if (off > from && depth < 16 && in_list(fdt, off, prop, val)) {
                if (parent) *parent = depth > 0 ? stack[depth - 1] : -1;
                return off;
            }
        } else if (tok == FDT_END_NODE) {
            depth--;
        } else if (tok == FDT_PROP) {
            p += 8 + ((be32(p) + 3) & ~3u);
        } else if (tok != FDT_NOP) {
            break;
        }
    }
    return -1;
}

int fdt_node_okay(const void *fdt, int node) {
    const char *st = fdt_node_str(fdt, node, "status");
    return !st || !strcmp(st, "okay") || !strcmp(st, "ok");
}

int fdt_node_u32(const void *fdt, int node, const char *prop, uint32_t *out) {
    int len = 0;
    const uint8_t *v = fdt_node_prop(fdt, node, prop, &len);
    if (!v || len < 4) return 0;
    *out = be32(v);
    return 1;
}

int fdt_node_reg(const void *fdt, int node, int parent, int idx, uint64_t *addr, uint64_t *size) {
    uint32_t na = 2, ns = 1;
    fdt_node_u32(fdt, parent, "#address-cells", &na);
    fdt_node_u32(fdt, parent, "#size-cells", &ns);
    int len = 0;
    const uint8_t *reg = fdt_node_prop(fdt, node, "reg", &len);
    if (!reg || na > 2 || ns > 2 || len < (int)(4 * (na + ns) * (uint32_t)(idx + 1))) return 0;
    reg += 4 * (na + ns) * (uint32_t)idx;
    uint64_t a = 0, z = 0;
    for (uint32_t i = 0; i < na; i++) a = (a << 32) | be32(reg + 4 * i);
    for (uint32_t i = 0; i < ns; i++) z = (z << 32) | be32(reg + 4 * (na + i));
    *addr = a;
    if (size) *size = z;
    return 1;
}
