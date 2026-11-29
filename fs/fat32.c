#include <stdint.h>
#include <stddef.h>
#include "fat32.h"
#include "blk.h"
#include "string.h"
#include "kprintf.h"
#include "boot.h"

#define SECSZ 512u
#define MAX_CLUSTER_BYTES (64 * 1024)
#define EOC 0x0FFFFFF8u

static struct {
    int       mounted;
    blkdev_t *dev;
    uint64_t  base;
    uint64_t  span;
    uint32_t  bytes_per_sec;
    uint32_t  sec_per_clus;
    uint32_t  reserved;
    uint32_t  num_fats;
    uint32_t  fat_size;
    uint32_t  root_clus;
    uint32_t  fat_start;
    uint32_t  data_start;
    uint32_t  total_clus;
    uint32_t  clus_bytes;
    uint32_t  next_free;
    uint32_t  fsinfo;
    int       fsinfo_stale;
    char      label[12];
} fs;

static uint8_t  fatcache[SECSZ];
static uint32_t fatcache_sec = 0xFFFFFFFFu;

static uint8_t  secbuf[SECSZ];
static uint8_t  clusbuf[MAX_CLUSTER_BYTES];

int fat32_mounted(void) { return fs.mounted; }
const char *fat32_label(void) { return fs.label; }

static int rd_sec(uint32_t lba, void *b) { return blk_read(fs.dev, fs.base + lba, 1, b); }
static int wr_sec(uint32_t lba, const void *b) { return blk_write(fs.dev, fs.base + lba, 1, b); }

static uint32_t clus_lba(uint32_t c) { return fs.data_start + (c - 2) * fs.sec_per_clus; }
static uint64_t clus_dev_lba(uint32_t c) { return fs.base + clus_lba(c); }

static int fat_next(uint32_t clus, uint32_t *out) {
    uint32_t off = clus * 4;
    uint32_t sec = fs.fat_start + off / SECSZ;
    if (sec != fatcache_sec) {
        if (rd_sec(sec, fatcache) != 0) { fatcache_sec = 0xFFFFFFFFu; return -1; }
        fatcache_sec = sec;
    }
    *out = (*(uint32_t *)(fatcache + off % SECSZ)) & 0x0FFFFFFFu;
    return 0;
}
static void fsinfo_unknown(void) {
    static uint8_t b[SECSZ];
    if (fs.fsinfo_stale || !fs.fsinfo) return;
    fs.fsinfo_stale = 1;
    if (rd_sec(fs.fsinfo, b) != 0) return;
    if (*(uint32_t *)b != 0x41615252u || *(uint32_t *)(b + 484) != 0x61417272u) return;
    if (*(uint32_t *)(b + 488) == 0xFFFFFFFFu) return;
    *(uint32_t *)(b + 488) = 0xFFFFFFFFu;
    wr_sec(fs.fsinfo, b);
}

static int fat_set(uint32_t clus, uint32_t val) {
    fsinfo_unknown();
    uint32_t off = clus * 4;
    uint32_t idx = off % SECSZ;
    fatcache_sec = 0xFFFFFFFFu;
    for (uint32_t f = 0; f < fs.num_fats; f++) {
        uint32_t sec = fs.fat_start + f * fs.fat_size + off / SECSZ;
        if (rd_sec(sec, secbuf) != 0) return -1;
        uint32_t *e = (uint32_t *)(secbuf + idx);
        *e = (*e & 0xF0000000u) | (val & 0x0FFFFFFFu);
        if (wr_sec(sec, secbuf) != 0) return -1;
    }
    return 0;
}

static uint32_t fat_alloc(void) {
    uint32_t last = fs.total_clus + 2;
    uint32_t start = (fs.next_free >= 2 && fs.next_free < last) ? fs.next_free : 2;

    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t from = pass ? 2 : start;
        uint32_t to   = pass ? start : last;
        for (uint32_t c = from; c < to; c++) {
            uint32_t v;
            if (fat_next(c, &v) != 0) return 0;
            if (v != 0) continue;
            if (fat_set(c, EOC) != 0) return 0;
            fs.next_free = c + 1;
            return c;
        }
    }
    return 0;
}

static int read_cluster(uint32_t c, void *buf) {
    return blk_read(fs.dev, clus_dev_lba(c), fs.sec_per_clus, buf);
}
static int write_cluster(uint32_t c, const void *buf) {
    return blk_write(fs.dev, clus_dev_lba(c), fs.sec_per_clus, buf);
}

static void to_short(const char *name, char out[11]) {
    memset(out, ' ', 11);
    int i = 0, o = 0;
    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    while (name[i] && (dot ? &name[i] != dot : 1) && o < 8) {
        char c = name[i++];
        if (c == '.') break;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == ' ') continue;
        out[o++] = c;
    }
    if (dot) {
        const char *e = dot + 1;
        o = 8;
        for (int k = 0; e[k] && o < 11; k++) {
            char c = e[k];
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            out[o++] = c;
        }
    }
}

static void lfn_chars(const uint8_t *e, char *dst, int *n) {
    const int idx[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
    for (int i = 0; i < 13; i++) {
        uint16_t c = e[idx[i]] | (e[idx[i] + 1] << 8);
        if (c == 0 || c == 0xFFFF) return;
        if (*n < 255) dst[(*n)++] = (char)(c & 0xFF);
    }
}

static void short_to_name(const uint8_t *e, char *out) {
    int o = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) out[o++] = (char)e[i];
    int has_ext = e[8] != ' ';
    if (has_ext) {
        out[o++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++) out[o++] = (char)e[i];
    }
    out[o] = 0;
}

typedef struct { uint32_t clus; uint32_t idx; } dir_loc;

typedef int (*dir_cb)(const uint8_t *ent, const char *name,
                      const dir_loc *at, void *ctx);

static int walk_dir(uint32_t dir_clus, dir_cb cb, void *ctx) {
    char lfn[256]; int lfn_len = 0; int have_lfn = 0;
    uint32_t c = dir_clus;
    while (c >= 2 && c < EOC) {
        if (read_cluster(c, clusbuf) != 0) return -1;
        uint32_t entries = fs.clus_bytes / 32;
        for (uint32_t i = 0; i < entries; i++) {
            uint8_t *e = clusbuf + i * 32;
            if (e[0] == 0x00) return 0;
            if (e[0] == 0xE5) { have_lfn = 0; continue; }
            if (e[11] == 0x0F) {
                if (e[0] & 0x40) { lfn_len = 0; }
                char frag[16]; int fn = 0;
                lfn_chars(e, frag, &fn);
                char tmp[256];
                int seq = (e[0] & 0x3F);
                int pos = (seq - 1) * 13;
                for (int k = 0; k < fn && pos + k < 255; k++) lfn[pos + k] = frag[k];
                if (pos + fn > lfn_len) lfn_len = pos + fn;
                (void)tmp;
                have_lfn = 1;
                continue;
            }
            if (e[11] & FAT_ATTR_VOLID) { have_lfn = 0; continue; }
            char name[256];
            if (have_lfn) { for (int k = 0; k < lfn_len; k++) name[k] = lfn[k]; name[lfn_len] = 0; }
            else short_to_name(e, name);
            have_lfn = 0; lfn_len = 0;
            dir_loc at = { c, i };
            int r = cb(e, name, &at, ctx);
            if (r) return r;
        }
        if (fat_next(c, &c) != 0) return -1;
    }
    return 0;
}

struct find_ctx { const char *want; uint32_t clus; uint32_t size; uint8_t attr;
                  int found; dir_loc at; };
static int find_cb(const uint8_t *e, const char *name, const dir_loc *at, void *vctx) {
    struct find_ctx *fc = vctx;
    const char *a = name, *b = fc->want;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    if (*a || *b) return 0;
    fc->clus = ((uint32_t)(e[20] | (e[21] << 8)) << 16) | (e[26] | (e[27] << 8));
    fc->size = *(uint32_t *)(e + 28);
    fc->attr = e[11];
    fc->at = *at;
    fc->found = 1;
    return 1;
}

static int resolve(const char *path, uint32_t *clus, uint32_t *size, uint8_t *attr,
                   uint32_t *parent, char *leaf, dir_loc *at) {
    uint32_t cur = fs.root_clus;
    uint32_t par = fs.root_clus;
    char comp[256];
    const char *p = path;
    if (*p == '/') p++;
    int is_dir = 1;
    if (leaf) leaf[0] = 0;
    uint32_t csize = 0; uint8_t cattr = FAT_ATTR_DIR;
    while (*p) {
        int n = 0;
        while (*p && *p != '/') { if (n < 255) comp[n++] = *p; p++; }
        comp[n] = 0;
        if (*p == '/') p++;
        if (n == 0) break;
        if (leaf) strcpy(leaf, comp);
        struct find_ctx fc = { comp, 0, 0, 0, 0, { 0, 0 } };
        par = cur;
        int wr = walk_dir(cur, find_cb, &fc);
        if (wr < 0) return -2;
        if (wr == 0 || !fc.found) {
            if (parent) *parent = cur;
            return -1;
        }
        cur = fc.clus ? fc.clus : fs.root_clus;
        csize = fc.size; cattr = fc.attr;
        if (at) *at = fc.at;
        is_dir = (fc.attr & FAT_ATTR_DIR) != 0;
    }
    (void)is_dir;
    if (clus) *clus = cur;
    if (size) *size = csize;
    if (attr) *attr = cattr;
    if (parent) *parent = par;
    return 0;
}

struct list_ctx { fat_dirent *out; int max; int n; };
static int list_cb(const uint8_t *e, const char *name, const dir_loc *at, void *vctx) {
    struct list_ctx *lc = vctx;
    (void)at;
    if (lc->n >= lc->max) return 1;
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) return 0;
    fat_dirent *d = &lc->out[lc->n++];
    strncpy(d->name, name, sizeof d->name - 1);
    d->name[sizeof d->name - 1] = 0;
    d->size = *(uint32_t *)(e + 28);
    d->attr = e[11];
    d->cluster = ((uint32_t)(e[20] | (e[21] << 8)) << 16) | (e[26] | (e[27] << 8));
    return 0;
}
int fat32_list(const char *path, fat_dirent *out, int max) {
    if (!fs.mounted) return -1;
    uint32_t clus; uint8_t attr;
    if (path[0] == 0 || (path[0] == '/' && path[1] == 0)) clus = fs.root_clus;
    else if (resolve(path, &clus, 0, &attr, 0, 0, 0) != 0) return -1;
    else if (!(attr & FAT_ATTR_DIR)) return -1;
    struct list_ctx lc = { out, max, 0 };
    if (walk_dir(clus, list_cb, &lc) < 0) return -1;
    return lc.n;
}

int64_t fat32_size(const char *path) {
    if (!fs.mounted) return -1;
    uint32_t clus, size; uint8_t attr;
    if (resolve(path, &clus, &size, &attr, 0, 0, 0) != 0) return -1;
    if (attr & FAT_ATTR_DIR) return -1;
    return (int64_t)size;
}

int fat32_read(const char *path, void *buf, uint32_t max) {
    if (!fs.mounted) return -1;
    uint32_t clus, size; uint8_t attr;
    if (resolve(path, &clus, &size, &attr, 0, 0, 0) != 0) return -1;
    if (attr & FAT_ATTR_DIR) return -1;
    uint8_t *out = buf;
    uint32_t got = 0;
    uint32_t c = clus;
    while (c >= 2 && c < EOC && got < size && got < max) {
        if (read_cluster(c, clusbuf) != 0) return -1;
        uint32_t chunk = fs.clus_bytes;
        if (got + chunk > size) chunk = size - got;
        if (got + chunk > max)  chunk = max - got;
        memcpy(out + got, clusbuf, chunk);
        got += chunk;
        if (fat_next(c, &c) != 0) return -1;
    }
    if (got < size && got < max) return -1;
    return (int)got;
}

static uint32_t dir_ent_lba(const dir_loc *at) {
    return clus_lba(at->clus) + (at->idx * 32) / SECSZ;
}

static uint8_t *dir_ent_begin(const dir_loc *at) {
    if (rd_sec(dir_ent_lba(at), secbuf) != 0) return 0;
    return secbuf + (at->idx * 32) % SECSZ;
}
static int dir_ent_commit(const dir_loc *at) { return wr_sec(dir_ent_lba(at), secbuf); }

static int dir_put_entry(uint32_t dir_clus, const uint8_t ent[32]) {
    uint32_t c = dir_clus, last = dir_clus;
    int prev_lfn = 0;
    while (c >= 2 && c < EOC) {
        if (read_cluster(c, clusbuf) != 0) return -1;
        uint32_t entries = fs.clus_bytes / 32;
        for (uint32_t i = 0; i < entries; i++) {
            uint8_t *e = clusbuf + i * 32;
            if (e[0] == 0xE5 && e[11] != 0x0F && prev_lfn) { prev_lfn = 0; continue; }
            if (e[0] == 0x00 || e[0] == 0xE5) {
                dir_loc at = { c, i };
                uint8_t *slot = dir_ent_begin(&at);
                if (!slot) return -1;
                memcpy(slot, ent, 32);
                return dir_ent_commit(&at);
            }
            prev_lfn = (e[11] == 0x0F);
        }
        last = c;
        if (fat_next(c, &c) != 0) return -1;
    }
    uint32_t nc = fat_alloc();
    if (!nc) return -1;
    memset(clusbuf, 0, fs.clus_bytes);
    memcpy(clusbuf, ent, 32);
    if (write_cluster(nc, clusbuf) != 0 || blk_flush(fs.dev) != 0 ||
        fat_set(last, nc) != 0) { fat_set(nc, 0); return -1; }
    return 0;
}

static int free_chain(uint32_t c) {
    while (c >= 2 && c < EOC) {
        uint32_t nx;
        if (fat_next(c, &nx) != 0) return -1;
        if (fat_set(c, 0) != 0) return -1;
        c = nx;
    }
    return 0;
}

static int dir_repoint(const dir_loc *at, uint32_t first, uint32_t len) {
    uint8_t *e = dir_ent_begin(at);
    if (!e) return -1;
    e[20] = (uint8_t)(first >> 16); e[21] = (uint8_t)(first >> 24);
    e[26] = (uint8_t)(first);       e[27] = (uint8_t)(first >> 8);
    *(uint32_t *)(e + 28) = len;
    return dir_ent_commit(at);
}

int fat32_flush(void) {
    if (!fs.mounted) return 0;
    return blk_flush(fs.dev);
}

int fat32_write(const char *path, const void *data, uint32_t len) {
    if (!fs.mounted || boot_is_recovery()) return -1;
    uint32_t parent; char leaf[256]; dir_loc at = { 0, 0 };
    uint32_t old_clus, old_size; uint8_t old_attr;
    int rr = resolve(path, &old_clus, &old_size, &old_attr, &parent, leaf, &at);
    if (rr == -2) return -1;
    int exists = (rr == 0);
    if (exists && (old_attr & FAT_ATTR_DIR)) return -1;
    if (leaf[0] == 0) return -1;

    uint32_t first = 0, prev = 0, written = 0;
    const uint8_t *src = data;
    while (written < len) {
        uint32_t nc = fat_alloc();
        if (!nc) { if (first) free_chain(first); return -1; }
        if (!first) first = nc;
        if (prev && fat_set(prev, nc) != 0) { free_chain(first); return -1; }
        memset(clusbuf, 0, fs.clus_bytes);
        uint32_t chunk = len - written;
        if (chunk > fs.clus_bytes) chunk = fs.clus_bytes;
        memcpy(clusbuf, src + written, chunk);
        if (write_cluster(nc, clusbuf) != 0) { free_chain(first); return -1; }
        written += chunk;
        prev = nc;
    }
    if (blk_flush(fs.dev) != 0) { if (first) free_chain(first); return -1; }

    int rc;
    if (exists) {
        rc = dir_repoint(&at, first, len);
    } else {
        char sn[11]; to_short(leaf, sn);
        uint8_t ent[32]; memset(ent, 0, 32);
        memcpy(ent, sn, 11);
        ent[11] = 0x20;
        ent[20] = (uint8_t)(first >> 16); ent[21] = (uint8_t)(first >> 24);
        ent[26] = (uint8_t)(first);       ent[27] = (uint8_t)(first >> 8);
        *(uint32_t *)(ent + 28) = len;
        rc = dir_put_entry(parent, ent);
    }
    if (rc != 0) { if (first) free_chain(first); return -1; }
    if (blk_flush(fs.dev) != 0) return -1;

    if (exists && old_clus) { free_chain(old_clus); blk_flush(fs.dev); }
    return 0;
}

static int fat_chain_run(uint32_t first, uint32_t n) {
    fsinfo_unknown();
    fatcache_sec = 0xFFFFFFFFu;
    for (uint32_t c = first; c < first + n; ) {
        uint32_t off = c * 4, idx0 = off % SECSZ;
        uint32_t in_sec = (SECSZ - idx0) / 4, k = first + n - c < in_sec ? first + n - c : in_sec;
        for (uint32_t f = 0; f < fs.num_fats; f++) {
            uint32_t sec = fs.fat_start + f * fs.fat_size + off / SECSZ;
            if (rd_sec(sec, secbuf) != 0) return -1;
            for (uint32_t j = 0; j < k; j++) {
                uint32_t cl = c + j, *e = (uint32_t *)(secbuf + idx0 + j * 4);
                *e = (*e & 0xF0000000u) | ((cl == first + n - 1 ? 0x0FFFFFFFu : cl + 1) & 0x0FFFFFFFu);
            }
            if (wr_sec(sec, secbuf) != 0) return -1;
        }
        c += k;
    }
    return 0;
}

static uint32_t find_run(uint32_t n) {
    uint32_t run = 0, start = 0;
    for (uint32_t c = 2; c < fs.total_clus + 2; c++) {
        uint32_t v;
        if (fat_next(c, &v) != 0) return 0;
        if (v) { run = 0; continue; }
        if (!run) start = c;
        if (++run == n) return start;
    }
    return 0;
}

int fat32_write_contiguous(const char *path, const void *data, uint32_t len, uint64_t *dev_lba) {
    if (!fs.mounted || !len) return -1;
    uint32_t parent; char leaf[256]; dir_loc at = { 0, 0 };
    uint32_t old_clus, old_size; uint8_t old_attr;
    int rr = resolve(path, &old_clus, &old_size, &old_attr, &parent, leaf, &at);
    if (rr == -2 || !leaf[0]) return -1;
    int exists = rr == 0;
    if (exists && (old_attr & FAT_ATTR_DIR)) return -1;
    uint32_t n = (len + fs.clus_bytes - 1) / fs.clus_bytes;
    uint32_t first = find_run(n);
    if (!first) return -2;
    if (fat_chain_run(first, n) != 0) { free_chain(first); return -1; }
    const uint8_t *src = data;
    uint64_t lba = clus_dev_lba(first);
    uint32_t whole = len / fs.clus_bytes * fs.clus_bytes, done = 0;
    while (done < whole) {
        uint32_t chunk = whole - done > MAX_CLUSTER_BYTES ? MAX_CLUSTER_BYTES : whole - done;
        memcpy(clusbuf, src + done, chunk);
        if (blk_write(fs.dev, lba + done / SECSZ, chunk / SECSZ, clusbuf) != 0) { free_chain(first); return -1; }
        done += chunk;
    }
    if (done < len) {
        memset(clusbuf, 0, fs.clus_bytes);
        memcpy(clusbuf, src + done, len - done);
        if (write_cluster(first + n - 1, clusbuf) != 0) { free_chain(first); return -1; }
    }
    if (blk_flush(fs.dev) != 0) { free_chain(first); return -1; }
    int rc;
    if (exists) rc = dir_repoint(&at, first, len);
    else {
        char sn[11]; to_short(leaf, sn);
        uint8_t ent[32]; memset(ent, 0, 32);
        memcpy(ent, sn, 11);
        ent[11] = 0x20;
        ent[20] = (uint8_t)(first >> 16); ent[21] = (uint8_t)(first >> 24);
        ent[26] = (uint8_t)(first);       ent[27] = (uint8_t)(first >> 8);
        *(uint32_t *)(ent + 28) = len;
        rc = dir_put_entry(parent, ent);
    }
    if (rc != 0) { free_chain(first); return -1; }
    if (blk_flush(fs.dev) != 0) return -1;
    if (exists && old_clus) { free_chain(old_clus); blk_flush(fs.dev); }
    if (dev_lba) *dev_lba = lba;
    return 0;
}

int fat32_locate(const char *path, uint32_t *first, uint32_t *len, uint64_t *dev_lba) {
    if (!fs.mounted) return -1;
    uint32_t c, sz; uint8_t attr;
    if (resolve(path, &c, &sz, &attr, 0, 0, 0) != 0 || (attr & FAT_ATTR_DIR)) return -1;
    if (first) *first = c;
    if (len) *len = sz;
    if (dev_lba) *dev_lba = c >= 2 ? clus_dev_lba(c) : 0;
    return 0;
}

int fat32_contiguous(const char *path) {
    uint32_t c, sz;
    if (fat32_locate(path, &c, &sz, 0) != 0 || c < 2) return 0;
    for (uint32_t i = 1; i < (sz + fs.clus_bytes - 1) / fs.clus_bytes; i++) {
        uint32_t nx;
        if (fat_next(c, &nx) != 0 || nx != c + 1) return 0;
        c = nx;
    }
    return 1;
}

int fat32_take(const char *path, const char *from) {
    if (!fs.mounted) return -1;
    uint32_t c, sz, oc, osz; uint8_t attr, oattr; dir_loc at = { 0, 0 };
    if (resolve(from, &c, &sz, &attr, 0, 0, 0) != 0 || (attr & FAT_ATTR_DIR)) return -1;
    if (resolve(path, &oc, &osz, &oattr, 0, 0, &at) != 0 || (oattr & FAT_ATTR_DIR)) return -1;
    if (oc == c) return 0;
    if (dir_repoint(&at, c, sz) != 0 || blk_flush(fs.dev) != 0) return -1;
    if (oc >= 2) { free_chain(oc); blk_flush(fs.dev); }
    return 0;
}

int fat32_remove(const char *path, int free_clusters) {
    if (!fs.mounted) return -1;
    uint32_t c, sz; uint8_t attr; dir_loc at = { 0, 0 };
    if (resolve(path, &c, &sz, &attr, 0, 0, &at) != 0 || (attr & FAT_ATTR_DIR)) return -1;
    uint8_t *e = dir_ent_begin(&at);
    if (!e) return -1;
    e[0] = 0xE5;
    if (dir_ent_commit(&at) != 0 || blk_flush(fs.dev) != 0) return -1;
    if (free_clusters && c >= 2) { free_chain(c); blk_flush(fs.dev); }
    return 0;
}

int fat32_where(blkdev_t **dev, uint64_t *base, uint64_t *span) {
    if (!fs.mounted) return 0;
    if (dev) *dev = fs.dev;
    if (base) *base = fs.base;
    if (span) *span = fs.span;
    return 1;
}

int fat32_mkdir(const char *path) {
    if (!fs.mounted || boot_is_recovery()) return -1;
    uint32_t parent; char leaf[256];
    uint32_t cc, cs; uint8_t ca;
    if (resolve(path, &cc, &cs, &ca, &parent, leaf, 0) != -1) return -1;
    if (leaf[0] == 0) return -1;

    uint32_t nc = fat_alloc();
    if (!nc) return -1;
    memset(clusbuf, 0, fs.clus_bytes);
    uint8_t *dot = clusbuf, *dotdot = clusbuf + 32;
    memset(dot, ' ', 11); dot[0] = '.'; dot[11] = FAT_ATTR_DIR;
    dot[20] = (uint8_t)(nc >> 16); dot[21] = (uint8_t)(nc >> 24);
    dot[26] = (uint8_t)(nc); dot[27] = (uint8_t)(nc >> 8);
    memset(dotdot, ' ', 11); dotdot[0] = '.'; dotdot[1] = '.'; dotdot[11] = FAT_ATTR_DIR;
    uint32_t pc = (parent == fs.root_clus) ? 0 : parent;
    dotdot[20] = (uint8_t)(pc >> 16); dotdot[21] = (uint8_t)(pc >> 24);
    dotdot[26] = (uint8_t)(pc); dotdot[27] = (uint8_t)(pc >> 8);
    if (write_cluster(nc, clusbuf) != 0 || blk_flush(fs.dev) != 0) {
        fat_set(nc, 0);
        return -1;
    }

    uint8_t ent[32]; memset(ent, 0, 32);
    to_short(leaf, (char *)ent);
    ent[11] = FAT_ATTR_DIR;
    ent[20] = (uint8_t)(nc >> 16); ent[21] = (uint8_t)(nc >> 24);
    ent[26] = (uint8_t)(nc); ent[27] = (uint8_t)(nc >> 8);
    if (dir_put_entry(parent, ent) != 0) { fat_set(nc, 0); return -1; }
    return blk_flush(fs.dev);
}

uint64_t fat32_total_bytes(void) { return (uint64_t)fs.total_clus * fs.clus_bytes; }
uint64_t fat32_free_bytes(void) {
    if (!fs.mounted) return 0;
    uint64_t freec = 0;
    for (uint32_t c = 2; c < fs.total_clus + 2; c++) {
        uint32_t v;
        if (fat_next(c, &v) != 0) return 0;
        if (v == 0) freec++;
    }
    return freec * fs.clus_bytes;
}

int fat32_mount(blkdev_t *dev) {
    return dev ? fat32_mount_at(dev, 0, dev->sectors) : -1;
}

int fat32_mount_at(blkdev_t *dev, uint64_t base, uint64_t span) {
    if (!dev || base + 1 > dev->sectors) return -1;
    if (blk_read(dev, base, 1, secbuf) != 0) return -1;
    if (secbuf[510] != 0x55 || secbuf[511] != 0xAA) return -1;

    uint32_t bps = secbuf[11] | (secbuf[12] << 8);
    if (bps != SECSZ) return -1;
    uint32_t spc = secbuf[13];
    uint32_t fatsz = *(uint32_t *)(secbuf + 36);
    if (spc == 0 || spc * SECSZ > MAX_CLUSTER_BYTES || fatsz == 0) return -1;

    fs.dev           = dev;
    fs.base          = base;
    fs.span          = span ? span : dev->sectors - base;
    fs.bytes_per_sec = bps;
    fs.sec_per_clus  = spc;
    fs.reserved      = secbuf[14] | (secbuf[15] << 8);
    fs.num_fats      = secbuf[16];
    fs.fat_size      = fatsz;
    fs.root_clus     = *(uint32_t *)(secbuf + 44);
    fs.fat_start     = fs.reserved;
    fs.data_start    = fs.reserved + fs.num_fats * fs.fat_size;
    fs.clus_bytes    = spc * SECSZ;

    uint32_t total_sec = *(uint32_t *)(secbuf + 32);
    if (total_sec == 0) total_sec = (uint32_t)fs.span;
    uint32_t data_sec = total_sec - fs.data_start;
    fs.total_clus = data_sec / spc;

    memcpy(fs.label, secbuf + 71, 11); fs.label[11] = 0;
    for (int i = 10; i >= 0 && fs.label[i] == ' '; i--) fs.label[i] = 0;

    fs.next_free = 2;
    fs.fsinfo = secbuf[48] | (secbuf[49] << 8);
    if (fs.fsinfo == 0xFFFF || fs.fsinfo >= fs.reserved) fs.fsinfo = 0;
    fs.fsinfo_stale = 0;
    fatcache_sec = 0xFFFFFFFFu;
    fs.mounted = 1;
    if (base) kprintf("[ok] FAT32 mounted on %s@LBA%lu: '%s', %u clusters x %u B\n",
                      dev->name, (unsigned long)base, fs.label, fs.total_clus, fs.clus_bytes);
    else      kprintf("[ok] FAT32 mounted on %s: '%s', %u clusters x %u B\n",
                      dev->name, fs.label, fs.total_clus, fs.clus_bytes);
    return 0;
}

void fat32_unmount(void) { fs.mounted = 0; fs.dev = 0; fs.base = 0; }

int fat32_format(blkdev_t *dev, const char *label) {
    return dev ? fat32_format_at(dev, 0, dev->sectors, label) : -1;
}

int fat32_format_at(blkdev_t *dev, uint64_t base, uint64_t span, const char *label) {
    if (!dev || boot_is_recovery() || base > dev->sectors ||
        span > dev->sectors - base) return -1;
    uint32_t total = (uint32_t)span;
    if (total < 70000) return -1;

    uint32_t reserved = 32;
    uint32_t num_fats = 2;
    uint32_t spc = 1;
    while (spc * SECSZ < MAX_CLUSTER_BYTES &&
           (total - reserved) / spc > 4194304u)
        spc *= 2;
    if ((total - reserved) / spc < 65525u) return -1;

    uint32_t fatsz = 0;
    for (int it = 0; it < 8; it++) {
        uint32_t datasec = total - reserved - num_fats * fatsz;
        uint32_t clusters = datasec / spc;
        uint32_t needed = ((clusters + 2) * 4 + SECSZ - 1) / SECSZ;
        if (needed == fatsz) break;
        fatsz = needed;
    }

    uint32_t data_start = reserved + num_fats * fatsz;
    uint32_t root_clus = 2;

    memset(secbuf, 0, SECSZ);
    secbuf[0] = 0xEB; secbuf[1] = 0x58; secbuf[2] = 0x90;
    memcpy(secbuf + 3, "MSWIN4.1", 8);
    secbuf[11] = SECSZ & 0xFF; secbuf[12] = SECSZ >> 8;
    secbuf[13] = (uint8_t)spc;
    secbuf[14] = reserved & 0xFF; secbuf[15] = reserved >> 8;
    secbuf[16] = (uint8_t)num_fats;
    secbuf[21] = 0xF8;
    secbuf[24] = 63; secbuf[26] = 255;
    *(uint32_t *)(secbuf + 32) = total;
    *(uint32_t *)(secbuf + 36) = fatsz;
    *(uint32_t *)(secbuf + 44) = root_clus;
    secbuf[48] = 1;
    secbuf[50] = 6;
    secbuf[66] = 0x29;
    *(uint32_t *)(secbuf + 67) = 0x12345678;
    memset(secbuf + 71, ' ', 11);
    for (int i = 0; label && label[i] && i < 11; i++) secbuf[71 + i] = (uint8_t)label[i];
    memcpy(secbuf + 82, "FAT32   ", 8);
    secbuf[510] = 0x55; secbuf[511] = 0xAA;
    if (blk_write(dev, base + 0, 1, secbuf) != 0) return -1;
    if (blk_write(dev, base + 6, 1, secbuf) != 0) return -1;

    memset(secbuf, 0, SECSZ);
    *(uint32_t *)(secbuf + 0)   = 0x41615252;
    *(uint32_t *)(secbuf + 484) = 0x61417272;
    *(uint32_t *)(secbuf + 488) = 0xFFFFFFFF;
    *(uint32_t *)(secbuf + 492) = 0xFFFFFFFF;
    secbuf[510] = 0x55; secbuf[511] = 0xAA;
    if (blk_write(dev, base + 1, 1, secbuf) != 0) return -1;

    memset(secbuf, 0, SECSZ);
    for (uint32_t f = 0; f < num_fats; f++)
        for (uint32_t s = 0; s < fatsz; s++)
            if (blk_write(dev, base + reserved + f * fatsz + s, 1, secbuf) != 0) return -1;

    *(uint32_t *)(secbuf + 0) = 0x0FFFFFF8;
    *(uint32_t *)(secbuf + 4) = 0x0FFFFFFF;
    *(uint32_t *)(secbuf + 8) = 0x0FFFFFFF;
    for (uint32_t f = 0; f < num_fats; f++)
        if (blk_write(dev, base + reserved + f * fatsz, 1, secbuf) != 0) return -1;

    memset(secbuf, 0, SECSZ);
    for (uint32_t s = 0; s < spc; s++)
        if (blk_write(dev, base + data_start + s, 1, secbuf) != 0) return -1;
    if (blk_flush(dev) != 0) return -1;

    kprintf("[fat32] formatted %s@LBA%lu: %u sectors, FAT %u sec, %u clusters\n",
            dev->name, (unsigned long)base, total, fatsz, (total - data_start) / spc);
    return fat32_mount_at(dev, base, span);
}
