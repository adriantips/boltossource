// USB sticks and camera cards: FAT12/16/32, long names and all, and exFAT to read from.
// Everything goes through the disk's own page cache, so cluster size and alignment don't matter up here.
#include "k.h"
#include "block.h"

struct fsb { struct bdev *b; struct sb *s; int bits, ex; u32 csz, ncl, rootcl, hint, uid, gid, um; u64 info, fat0, fatsz, data0, root0, rootsz; int nfat, packed; long nfree, told; struct slock l; struct inode *h[256]; };
static long full(struct fsb *f) { return f->b->gone ? -EIO : -ENOSPC; }        // nothing free, or nobody there to ask
struct run { u32 at, c, n; };                                                           // clusters at.. of the file are c.. on the disk
struct fi { u32 first; struct run *r; int nr, room; int contig; u64 at, start, valid; int nent; u32 pdir; };       // at: where the short entry is on the disk. valid: exFAT, how much was really written
struct ent { char name[1060]; u16 w[261]; u8 raw[32]; u64 at, start, next; u32 cl; u64 size, valid; int nent, contig, dir; };
#define FB(i) ((struct fsb *)(i)->sb->priv)
#define FI(i) ((struct fi *)(i)->priv)
#define W16(p) (*(u16 *)(p))
#define W32(p) (*(u32 *)(p))
#define REAL(f, c) ((c) >= 2 && (c) < (f)->ncl + 2)                                     // damaged disks point anywhere
#define DIRMAX(f) ((f)->ex ? 256ull << 20 : 2ull << 20)                                 // no folder is bigger, unless it bites its own tail

static long dio(struct fsb *f, u64 off, void *buf, u64 n, int wr) {       // wr: 1 write, 2 write zeros
    struct inode *d = f->b->in; u8 *b = buf;
    while (n) {
        u64 x = off >> 12, o = off & 4095, k = MIN(4096 - o, n); struct page *p = cache_peek(d, x);
        if (!p) { if (wr && k == 4096 && !cache_has(d, x)) { p = cache_new(d, x, 1); if (IS_ERR(p)) p = 0; if (p) pg_get(p); } if (!p) { if (!wr) cache_ahead(d, x, 32); p = cache_get(d, x); } if (IS_ERR(p)) return PTR_ERR(p); }
        u8 *v = (u8 *)pg_va(p) + o; if (wr == 2) memset(v, 0, k); else if (wr) memcpy(v, b, k); else memcpy(b, v, k);
        if (wr) cache_dirty(p);
        pg_put(p); off += k; if (b) b += k; n -= k;
    }
    return 0;
}

// ---- the table. ~0 is the end of a chain, 1 is a disk that wouldn't say.
static u32 fget(struct fsb *f, u32 c) {
    u32 v = 0; if (!REAL(f, c)) return ~0u;
    if (f->bits == 32) { if (dio(f, f->fat0 + c * 4ull, &v, 4, 0)) return 1; if (!f->ex) v &= 0x0FFFFFFF; return v >= (f->ex ? 0xFFFFFFF7 : 0x0FFFFFF7) ? ~0u : v; }
    if (f->bits == 16) { if (dio(f, f->fat0 + c * 2ull, &v, 2, 0)) return 1; return v >= 0xFFF7 ? ~0u : v; }
    if (dio(f, f->fat0 + c + c / 2, &v, 2, 0)) return 1; v = c & 1 ? v >> 4 : v & 0xFFF; return v >= 0xFF7 ? ~0u : v;
}
static void fput(struct fsb *f, u32 c, u32 v) {
    if (!REAL(f, c)) return;
    for (int k = 0; k < f->nfat; k++) {
        u64 b = f->fat0 + f->fatsz * (u64)k; u32 o = 0;
        if (f->bits == 32) { dio(f, b + c * 4ull, &o, 4, 0); v = (v & 0x0FFFFFFF) | (o & 0xF0000000); dio(f, b + c * 4ull, &v, 4, 1); }
        else if (f->bits == 16) dio(f, b + c * 2ull, &v, 2, 1);
        else { dio(f, b + c + c / 2, &o, 2, 0); o = c & 1 ? (o & 15) | (v & 0xFFF) << 4 : (o & 0xF000) | (v & 0xFFF); dio(f, b + c + c / 2, &o, 2, 1); }
    }
}
static u32 falloc(struct fsb *f, u32 after) {
    if (f->packed) return 0;       // looked everywhere already, and nothing was deleted since
    for (u32 k = 0; k < f->ncl; k++) { u32 c = 2 + (f->hint + k) % f->ncl; if (fget(f, c)) continue; fput(f, c, 0x0FFFFFFF); if (after) fput(f, after, c); f->hint = c - 1; if (f->nfree > 0) f->nfree--; dio(f, f->data0 + (c - 2ull) * f->csz, 0, f->csz, 2); return c; }
    f->nfree = 0; f->packed = 1; return 0;
}
static void ffree(struct fsb *f, u32 c) { while (REAL(f, c)) { u32 n = fget(f, c); fput(f, c, 0); f->packed = 0; if (f->nfree >= 0) f->nfree++; if (n == ~0u) break; c = n; } }

// Which cluster holds byte off of this file. grow: make it so.
// What has been walked is kept as runs, so jumping around in a big file doesn't mean walking its chain again. When that gets too much, only from here on.
static void learn(struct fi *v, u32 k, u32 c) {
    struct run *l = v->nr ? &v->r[v->nr - 1] : 0; if (l && l->c + l->n == c) { l->n++; return; }
    if (v->nr == v->room) { int n = v->room ? v->room * 2 : 4; struct run *q = n > 65536 ? 0 : kmalloc((u64)n * sizeof *q); if (!q && v->room) { v->r[0] = (struct run){ k, c, 1 }; v->nr = 1; return; } if (v->nr) memcpy(q, v->r, (u64)v->nr * sizeof *q); kfree(v->r); v->r = q; v->room = n; }
    v->r[v->nr++] = (struct run){ k, c, 1 };
}
static int been(struct fi *v, u32 c) { for (int k = 0; k < v->nr; k++) if (c - v->r[k].c < v->r[k].n) return 1; return 0; }      // a damaged folder can lead back to its own start, and then it ends there
static u32 clus(struct inode *i, u64 off, int grow) {
    struct fsb *f = FB(i); struct fi *v = FI(i); u32 want = (u32)(off / f->csz), k, c = v->first;
    if (off / f->csz >= f->ncl) return 0;                           // more than the whole disk: the chain goes in circles
    if (v->contig) return c && want < (i->size + f->csz - 1) / f->csz ? c + want : 0;
    if (!c) { if (!grow || !(c = falloc(f, 0))) return 0; v->first = c; v->nr = 0; inode_dirty(i); }
    if (!REAL(f, c)) return 0;
    if (!v->nr || want < v->r[0].at) { v->nr = 0; learn(v, 0, c); }
    struct run *l = &v->r[v->nr - 1]; k = l->at + l->n - 1; c = l->c + l->n - 1;
    if (want <= k) { int a = 0, b = v->nr - 1; while (a < b) { int m = (a + b + 1) / 2; if (v->r[m].at <= want) a = m; else b = m - 1; } return v->r[a].c + want - v->r[a].at; }
    while (k < want) { u32 n = fget(f, c); if (n < 2 || n == ~0u) { if (n == 1 || !grow || !(n = falloc(f, c))) return 0; } if (S_ISDIR(i->mode) && been(v, n)) return 0; c = n; learn(v, ++k, c); }
    return c;
}
static long where(struct inode *i, u64 off, int grow, u64 *at) {
    struct fsb *f = FB(i); if (!FI(i)->first && i->ino == 1 && f->rootsz) { if (off >= f->rootsz) return -ENOSPC; *at = f->root0 + off; return 0; }
    u32 c = clus(i, off, grow); if (!c) return full(f); if (!REAL(f, c)) return -EIO; *at = f->data0 + (c - 2ull) * f->csz + off % f->csz; return 0;
}
static long f_fill(struct inode *i, u64 x, void *p) {
    struct fsb *f = FB(i); slock(&f->l); u64 o = 0, at; long r = 0;
    while (o < 4096 && !r) { u64 k = MIN(4096 - o, f->csz - (x * 4096 + o) % f->csz); if (x * 4096 + o >= i->size) memset((u8 *)p + o, 0, k); else if (where(i, x * 4096 + o, 0, &at)) r = -EIO; else r = dio(f, at, (u8 *)p + o, k, 0); o += k; }
    sunlock(&f->l); u64 z = FI(i)->valid; if (f->ex && z < x * 4096 + 4096) { o = z > x * 4096 ? z - x * 4096 : 0; memset((u8 *)p + o, 0, 4096 - o); }      // the rest was only set aside, never written
    return r;
}
static long f_store(struct inode *i, u64 x, void *p) {
    struct fsb *f = FB(i); slock(&f->l); u64 o = 0, at, e = MIN(i->size - x * 4096, 4096ull); long r = 0;
    while (o < e && !r) { u64 k = MIN(e - o, f->csz - (x * 4096 + o) % f->csz); r = where(i, x * 4096 + o, 1, &at); if (!r) r = dio(f, at, (u8 *)p + o, k, 1); o += k; }
    sunlock(&f->l); return r;
}
static long f_isync(struct inode *i) { return cache_flush(FB(i)->b->in); }
static int running(struct inode *i) { u32 p = FB(i)->b->pin; return p && FI(i)->first == p; }        // the ISO this very system lives in. Look, don't touch
static long f_open(struct inode *i, struct file *f) { return f->flags & O_ACC && running(i) ? -ETXTBSY : 0; }

// ---- names
static int utf(const u16 *w, int n, char *o) { int k = 0; for (int i = 0; i < n && w[i] && w[i] != 0xFFFF; i++) { u32 c = w[i]; if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) c = 0x10000 + ((c & 0x3FF) << 10) + (w[++i] & 0x3FF); if (c < 0x80) o[k++] = (char)c; else if (c < 0x800) { o[k++] = (char)(0xC0 | c >> 6); o[k++] = (char)(0x80 | (c & 63)); } else if (c < 0x10000) { o[k++] = (char)(0xE0 | c >> 12); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); } else { o[k++] = (char)(0xF0 | c >> 18); o[k++] = (char)(0x80 | (c >> 12 & 63)); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); } } o[k] = 0; return k; }
static int wide(const char *s, u16 *w) { int n = 0; const u8 *p = (const u8 *)s; while (*p) { u32 c = *p++; int m = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3; if (m) c &= 0x3Fu >> m; while (m-- && *p) c = c << 6 | (*p++ & 63); if (n > 253) return -1; if (c > 0xFFFF) { c -= 0x10000; w[n++] = (u16)(0xD800 | c >> 10); c = 0xDC00 | (c & 0x3FF); } w[n++] = (u16)c; } return n; }
static char lo(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static int same(const char *a, const char *b) { while (*a && lo(*a) == lo(*b)) { a++; b++; } return lo(*a) == lo(*b); }
static u8 csum(const u8 *n) { u8 s = 0; for (int i = 0; i < 11; i++) s = (u8)((s >> 1) + (s << 7) + n[i]); return s; }
static const u8 lpos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

// 255 bytes is as long as a name gets around here, and 85 Japanese letters are more. Then the middle goes, but not what kind of file it is.
static void tidy(char *n) {
    for (char *p = n; *p; p++) if (*p == '/' || (u8)*p < 32) *p = '_';
    int l = (int)strlen(n), at = l; if (l <= 255) return; for (int k = l - 1; k > l - 20; k--) if (n[k] == '.') { at = k; break; } int e = l - at, k = 255 - e; while (k && (n[k] & 0xC0) == 0x80) k--; memmove(n + k, n + at, (u64)e + 1);
}
// The next thing in a directory at or after *pos. 0 at the end.
static int next(struct inode *d, u64 pos, struct ent *e) {
    struct fsb *f = FB(d); u16 *w = e->w; int have = 0, n = 0; u8 sum = 0; u8 r[32]; u64 at; e->start = pos;
    for (;; pos += 32) {
        if (pos >= DIRMAX(f) || where(d, pos, 0, &at) || dio(f, at, r, 32, 0) || !r[0]) return 0;
        if (f->ex) {
            if (r[0] != 0x85) continue;
            u8 cnt = r[1]; memcpy(e->raw, r, 32); e->at = at; e->start = pos; n = have = 0; e->dir = r[4] >> 4 & 1; e->nent = cnt; e->contig = 0; e->cl = 0; e->size = e->valid = 0;
            for (int k = 1; k <= cnt; k++) { if (where(d, pos + (u64)k * 32, 0, &at) || dio(f, at, r, 32, 0)) return 0; if (r[0] == 0xC0) { e->contig = r[1] >> 1 & 1; have = r[3]; e->cl = W32(r + 20); e->valid = *(u64 *)(r + 8); e->size = *(u64 *)(r + 24); } else if (r[0] == 0xC1) for (int j = 0; j < 15 && n < 255; j++) w[n++] = W16(r + 2 + j * 2); }
            e->next = pos + (cnt + 1ull) * 32; if (!utf(w, MIN(n, have), e->name)) { pos += cnt * 32ull; continue; } tidy(e->name); return 1;
        }
        if (r[0] == 0xE5) { have = 0; continue; }
        if (r[11] == 15) { int q = r[0] & 63; if (r[0] & 64) { have = q; memset(w, 0xFF, sizeof e->w); sum = r[13]; e->start = pos; n = q; } if (q && q <= 20 && have == q && r[13] == sum) { for (int j = 0; j < 13; j++) w[(q - 1) * 13 + j] = W16(r + lpos[j]); have--; } else have = -1; continue; }
        if (r[11] & 8) { have = 0; n = 0; continue; }
        int lfn = n && !have && sum == csum(r); n = lfn ? n : 0;
        if (lfn && utf(w, MIN(n * 13, 255), e->name)) tidy(e->name);
        else { int k = 0; e->start = pos; for (int j = 0; j < 8 && r[j] != ' '; j++) e->name[k++] = r[12] & 8 ? lo((char)r[j]) : (char)r[j]; if (r[8] != ' ') { e->name[k++] = '.'; for (int j = 8; j < 11 && r[j] != ' '; j++) e->name[k++] = r[12] & 16 ? lo((char)r[j]) : (char)r[j]; } e->name[k] = 0; if (e->name[0] == 5) e->name[0] = (char)0xE5; if (!k) continue; tidy(e->name); }
        memcpy(e->raw, r, 32); e->at = at; e->next = pos + 32; e->nent = n; e->contig = 0; e->dir = r[11] >> 4 & 1; e->cl = W16(r + 26) | (f->bits == 32 ? (u32)W16(r + 20) << 16 : 0); e->size = W32(r + 28); return 1;
    }
}
static int find(struct inode *d, const char *n, struct ent *e) { for (u64 p = 0; next(d, p, e); p = e->next) if (same(e->name, n)) return 1; return 0; }

// ---- time, in whole pairs of seconds since 1980
static i64 days(i64 y, i64 m, i64 d) { y -= m <= 2; i64 e = y / 400, a = y - e * 400, b = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; return e * 146097 + a * 365 + a / 4 - a / 100 + b - 719468; }
static tspec unpack(u16 d, u16 t) { tspec s = { 0, 0 }; if (d) *(i64 *)&s = days(1980 + (d >> 9), d >> 5 & 15 ? d >> 5 & 15 : 1, d & 31 ? d & 31 : 1) * 86400 + (t >> 11) * 3600 + (t >> 5 & 63) * 60 + (t & 31) * 2; return s; }
static void packt(tspec s, u8 *o) {
    i64 t = (i64)s.sec, z = t / 86400 + 719468, e = z / 146097, a = z - e * 146097, y = (a - a / 1460 + a / 36524 - a / 146096) / 365, b = a - (365 * y + y / 4 - y / 100), m = (5 * b + 2) / 153, d = b - (153 * m + 2) / 5 + 1; m += m < 10 ? 3 : -9; y += e * 400 + (m <= 2); if (y < 1980) { y = 1980; m = d = 1; }
    t %= 86400; W16(o) = (u16)(t / 3600 << 11 | t / 60 % 60 << 5 | t % 60 / 2); W16(o + 2) = (u16)((y - 1980) << 9 | m << 5 | d);
}

// ---- inodes. FAT has none; the place of the short name on the disk stands in for a number.
static const struct iops f_dir, f_reg;
static struct inode *iget(struct inode *d, struct ent *e) {
    struct fsb *f = FB(d); u64 no = e->at / 32 + 2;
    for (struct inode *i = f->h[no & 255]; i; i = i->hnext) if (i->ino == no) { inode_get(i); return i; }
    struct inode *i = inode_new(f->s, (e->dir ? S_IFDIR : S_IFREG) | (0777 & ~f->um), e->dir ? &f_dir : &f_reg, e->dir ? &dir_fops : &reg_fops); struct fi *v = kzalloc(sizeof *v);
    i->priv = v; i->ino = no; i->uid = f->uid; i->gid = f->gid; i->nlink = e->dir ? 2 : 1; i->size = e->dir ? f->ex ? e->size : 4096 : e->size; i->blocks = (e->size + 511) / 512; v->first = e->cl; v->contig = e->contig; v->valid = e->valid; v->at = e->at; v->start = e->start; v->nent = e->nent; v->pdir = FI(d)->first;
    i->mt = i->ct = i->at = f->ex ? unpack(W16(e->raw + 14), W16(e->raw + 12)) : unpack(W16(e->raw + 24), W16(e->raw + 22)); i->hnext = f->h[no & 255]; f->h[no & 255] = i; return i;
}
static void unhash(struct inode *i) { struct inode **q = &FB(i)->h[i->ino & 255]; while (*q && *q != i) q = &(*q)->hnext; if (*q) *q = i->hnext; }
static long touch1(struct inode *i) {
    struct fsb *f = FB(i); struct fi *v = FI(i); if (i->ino == 1 || !v || !i->nlink || f->ex || i->sb->ro) return 0; u8 r[32]; long e = dio(f, v->at, r, 32, 0); if (e) return e;
    u8 o[32]; memcpy(o, r, 32); W16(r + 26) = (u16)v->first; if (f->bits == 32) W16(r + 20) = (u16)(v->first >> 16); if (!S_ISDIR(i->mode)) { W32(r + 28) = (u32)i->size; r[11] |= 32; } packt(i->mt, r + 22); return memcmp(o, r, 32) ? dio(f, v->at, r, 32, 1) : 0;
}
static long f_touch(struct inode *i) { slock(&FB(i)->l); long r = touch1(i); sunlock(&FB(i)->l); return r; }
static long f_lookup(struct inode *d, const char *n, struct inode **o) { struct ent *e = kmalloc(sizeof *e); slock(&FB(d)->l); long r = find(d, n, e) ? 0 : -ENOENT; if (!r) *o = iget(d, e); sunlock(&FB(d)->l); kfree(e); return r; }
static long f_readdir(struct file *g, struct dirctx *c) {
    struct inode *d = g->i; struct ent *e = kmalloc(sizeof *e); struct fsb *f = FB(d); slock(&f->l);
    if (g->pos == 0 && dir_emit(c, ".", 1, d->ino, 1, S_IFDIR)) g->pos = 1;
    if (g->pos == 1 && dir_emit(c, "..", 2, 1, 2, S_IFDIR)) g->pos = 2;
    while (g->pos >= 2 && next(d, g->pos - 2, e)) { if (strcmp(e->name, ".") && strcmp(e->name, "..") && !dir_emit(c, e->name, (int)strlen(e->name), e->at / 32 + 2, e->next + 2, e->dir ? S_IFDIR : S_IFREG)) break; g->pos = e->next + 2; }
    sunlock(&f->l); kfree(e); return 0;
}

// ---- making, renaming and removing
static int plain(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && strchr("$%'-_@~`!(){}^#&", c)); }
static long put(struct inode *d, const char *n, const u8 *raw, struct ent *out) {        // a new name for raw; out says where it landed
    struct fsb *f = FB(d); u16 *w = kmalloc(600); u8 s[32], r[32]; memcpy(s, raw, 32); memset(s, ' ', 11); long rc = -EINVAL; int wn = wide(n, w); if (wn < 0) { rc = -ENAMETOOLONG; goto out; } if (!wn) goto out;
    for (const char *p = n; *p; p++) if ((u8)*p < 32 || strchr("\\:*?\"<>|", *p)) goto out;
    const char *dot = 0; for (const char *p = n; *p; p++) if (*p == '.' && p != n) dot = p;
    int k = 0, x = 0, exact = 1; for (const char *p = n; *p && p != dot; p++) { char c = lo(*p) != *p ? *p : *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p; if (c != *p || !plain(c)) exact = 0; if (!plain(c)) { if (c == ' ' || c == '.') continue; c = '_'; } if (k < 8) s[k++] = (u8)c; else exact = 0; }
    if (dot) for (const char *p = dot + 1; *p; p++) { char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p; if (c != *p || !plain(c)) exact = 0; if (!plain(c)) c = '_'; if (x < 3) s[8 + x++] = (u8)c; else exact = 0; }
    if (!k) { s[0] = '_'; k = 1; exact = 0; }
    int need = 1; struct ent *e = out;
    if (!exact) {
        need += (wn + 12) / 13;
        for (u32 t = 1;; t++) {       // NAME~1.TXT, or something nobody has
            char q[12]; u32 v = t < 5 ? t : krand() % 900000 + 10000; int l = snprintf(q, 12, "~%u", v), at = MIN(k, 8 - l); for (int j = at; j < 8; j++) s[j] = j - at < l ? (u8)q[j - at] : ' ';
            int hit = 0; for (u64 p = 0; !hit && next(d, p, e); p = e->next) hit = !memcmp(e->raw, s, 11);
            if (!hit) break; if (t > 40) { rc = -ENOSPC; goto out; }
        }
    }
    u64 pos = 0, at, run = 0, first = 0; int end = 0;
    for (;; pos += 32) { if (pos >= DIRMAX(f) || where(d, pos, 1, &at)) { rc = -ENOSPC; goto out; } if (!end && (rc = dio(f, at, r, 32, 0))) goto out; if (!r[0]) end = 1; if (end || r[0] == 0xE5) { if (!run++) first = pos; if (run == (u64)need) break; } else run = 0; }
    u8 cs = csum(s); s[12] = 0; rc = 0;
    for (int j = need - 1; j > 0 && !rc; j--) { memset(r, 0, 32); r[0] = (u8)(j | (j == need - 1 ? 64 : 0)); r[11] = 15; r[13] = cs; for (int z = 0; z < 13; z++) { int q = (j - 1) * 13 + z; W16(r + lpos[z]) = q < wn ? w[q] : q == wn ? 0 : 0xFFFF; } where(d, first + (u64)(need - 1 - j) * 32, 0, &at); rc = dio(f, at, r, 32, 1); }
    where(d, first + (u64)(need - 1) * 32, 0, &at); if (!rc) rc = dio(f, at, s, 32, 1);
    memcpy(out->raw, s, 32); out->at = at; out->start = first; out->nent = need - 1; out->dir = s[11] >> 4 & 1; out->contig = 0; out->cl = W16(s + 26) | (f->bits == 32 ? (u32)W16(s + 20) << 16 : 0); out->size = W32(s + 28);
out: kfree(w); return rc;
}
static void wipe(struct inode *d, u64 start, int nent) { struct fsb *f = FB(d); u8 x = 0xE5; u64 at; for (int k = 0; k <= nent; k++) if (!where(d, start + (u64)k * 32, 0, &at)) dio(f, at, &x, 1, 1); }
static long f_create(struct inode *d, const char *n, u32 mode, u64 rdev, const char *l, struct inode **o) { if (!n) return -EOPNOTSUPP;
    struct fsb *f = FB(d); (void)rdev; if (f->ex) return -EROFS; if (l || !(S_ISDIR(mode) || S_ISREG(mode))) return -EPERM;
    struct ent *e = kmalloc(sizeof *e); u8 r[32] = { 0 }; u64 t = wall_ns(); tspec now = { t / 1000000000, 0 }; slock(&f->l); long rc = find(d, n, e) ? -EEXIST : 0; u32 c = 0;
    r[11] = S_ISDIR(mode) ? 16 : 32; packt(now, r + 22); W32(r + 14) = W32(r + 22); W16(r + 18) = W16(r + 24);
    if (!rc && S_ISDIR(mode)) { if (!(c = falloc(f, 0))) rc = full(f); else { W16(r + 26) = (u16)c; if (f->bits == 32) W16(r + 20) = (u16)(c >> 16); u8 q[64]; memcpy(q, r, 32); memset(q, ' ', 11); q[0] = '.'; memcpy(q + 32, q, 32); q[33] = '.'; u32 up = d->ino == 1 ? 0 : FI(d)->first; W16(q + 58) = (u16)up; W16(q + 52) = (u16)(up >> 16); rc = dio(f, f->data0 + (c - 2ull) * f->csz, q, 64, 1); } }
    if (!rc) rc = put(d, n, r, e);
    if (rc) { if (c) ffree(f, c); } else *o = iget(d, e);
    sunlock(&f->l); kfree(e); return rc;
}
static long f_link(struct inode *d, const char *n, struct inode *i) { (void)d; (void)n; (void)i; return -EPERM; }
static int bare(struct inode *d, struct ent *e) { for (u64 p = 0; next(d, p, e); p = e->next) if (strcmp(e->name, ".") && strcmp(e->name, "..")) return 0; return 1; }
static long f_unlink(struct inode *d, const char *n, struct inode *i) {
    struct fsb *f = FB(d); (void)n; if (f->ex) return -EROFS; if (running(i)) return -ETXTBSY; struct ent *e = kmalloc(sizeof *e); slock(&f->l); long r = S_ISDIR(i->mode) && !bare(i, e) ? -ENOTEMPTY : 0;
    if (!r) { wipe(d, FI(i)->start, FI(i)->nent); i->nlink = 0; unhash(i); if (S_ISDIR(i->mode)) i->dead = 1; } sunlock(&f->l); kfree(e); return r;
}
static long f_rename(struct inode *od, const char *on, struct inode *nd, const char *nn, struct inode *i, struct inode *v) {
    struct fsb *f = FB(od); (void)on; if (f->ex) return -EROFS; if (v && v != i) { long r = f_unlink(nd, nn, v); if (r) return r; }
    struct ent *e = kmalloc(sizeof *e); u8 raw[32]; slock(&f->l); touch1(i); long r = dio(f, FI(i)->at, raw, 32, 0); u64 os = FI(i)->start; int on2 = FI(i)->nent; if (!r) r = put(nd, nn, raw, e);
    if (!r) { wipe(od, os, on2); unhash(i); i->ino = e->at / 32 + 2; FI(i)->at = e->at; FI(i)->start = e->start; FI(i)->nent = e->nent; i->hnext = f->h[i->ino & 255]; f->h[i->ino & 255] = i; if (S_ISDIR(i->mode) && od != nd && REAL(f, FI(i)->first)) { u32 up = nd->ino == 1 ? 0 : FI(nd)->first; u64 at = f->data0 + (FI(i)->first - 2ull) * f->csz + 32; dio(f, at, raw, 32, 0); W16(raw + 26) = (u16)up; W16(raw + 20) = (u16)(up >> 16); dio(f, at, raw, 32, 1); } }
    sunlock(&f->l); kfree(e); return r;
}
static long f_trunc(struct inode *i, u64 n) {
    struct fsb *f = FB(i); struct fi *v = FI(i); if (f->ex) return -EROFS; if (running(i)) return -ETXTBSY; if (n > 0xFFFFFFFFull) return -EFBIG; long r = 0;
    if (n < i->size) { cache_drop(i, PG_UP(n) >> 12); if (n & 4095) { struct page *p = cache_get(i, n >> 12); if (!IS_ERR(p)) { memset((u8 *)pg_va(p) + (n & 4095), 0, 4096 - (n & 4095)); cache_dirty(p); pg_put(p); } } }
    slock(&f->l);
    if (!n) { ffree(f, v->first); v->first = 0; v->nr = 0; } else if (n < i->size) { u32 c = clus(i, n - 1, 0); v->nr = 0; if (c) { u32 x = fget(f, c); if (x != ~0u && x >= 2) { fput(f, c, 0x0FFFFFFF); ffree(f, x); } } } else if (!clus(i, n - 1, 1)) r = full(f);
    if (!r) { i->size = n; r = touch1(i); } sunlock(&f->l); return r;
}
long fat_room(struct inode *i, u64 end) { if (!i->sb || strcmp(i->sb->type, "vfat")) return 0; struct fsb *f = FB(i); if (f->ex) return -EROFS; if (end > 0xFFFFFFFFull) return -EFBIG; slock(&f->l); long r = clus(i, end - 1, 1) ? 0 : full(f); sunlock(&f->l); return r; }
// The last one out saves what's left. If a round saves nothing there's no room for it, and trying again won't make any.
static void f_evict(struct inode *i) {
    struct fsb *f = FB(i); if (!i->nlink && !f->ex) { slock(&f->l); ffree(f, FI(i)->first); sunlock(&f->l); } else { for (u32 was = ~0u; i->dirty && i->ref == 1 && i->nwet < was && !i->wmaps;) { was = i->nwet; cache_flush(i); } if (i->ref > 1) return; f_touch(i); }
    unhash(i); kfree(FI(i)->r); kfree(i->priv); i->priv = 0;
}
static const struct iops f_dir = { .lookup = f_lookup, .create = f_create, .link = f_link, .unlink = f_unlink, .rename = f_rename, .readdir = f_readdir, .touch = f_touch, .evict = f_evict };
static const struct iops f_reg = { .open = f_open, .fill = f_fill, .store = f_store, .sync = f_isync, .trunc = f_trunc, .touch = f_touch, .evict = f_evict };

static long f_sync(struct sb *s) { struct fsb *f = s->priv; if (f->b->in->dirty || f->told != f->nfree) { f->told = f->nfree; if (f->info) { u32 v[2] = { f->nfree < 0 ? ~0u : (u32)f->nfree, f->hint + 2 }; slock(&f->l); dio(f, f->info + 488, v, 8, 1); sunlock(&f->l); } cache_flush(f->b->in); return bd_barrier(f->b); } return 0; }
static long f_fsync(struct sb *s, struct inode *i, int lazy) { (void)lazy; if (s->ro) return 0; long r = cache_flush(i), k = f_sync(s), b = bd_barrier(((struct fsb *)s->priv)->b); return r ? r : k ? k : b; }
static void f_bye(struct sb *s) { struct fsb *f = s->priv; f->b->users--; for (int k = 0; k < 256; k++) if (f->h[k]) return; kfree(f); kfree(s); }      // if somebody still has a file of ours, it can stay
static long f_statfs(struct sb *s, u64 o[16]) { struct fsb *f = s->priv; if (f->nfree < 0) { slock(&f->l); long n = 0; for (u32 c = 2; c < f->ncl + 2; c++) n += !fget(f, c); f->nfree = n; sunlock(&f->l); } o[0] = f->ex ? 0x2011BAB0 : 0x4D44; o[1] = f->csz; o[2] = f->ncl; o[3] = o[4] = (u64)f->nfree; o[8] = 255; o[9] = f->csz; return 0; }
struct sb *fat_mount(struct inode *bi, int ro, const char *opts) {
    if (((struct bdev *)bi->priv)->excl) return ERR_PTR(-EBUSY); u8 s[512]; struct page *p = cache_get(bi, 0); if (IS_ERR(p)) return (void *)p; memcpy(s, pg_va(p), 512); pg_put(p); if (W16(s + 510) != 0xAA55) return ERR_PTR(-EINVAL);
    struct fsb *f = kzalloc(sizeof *f); struct sb *b = kzalloc(sizeof *b); f->b = bi->priv; f->s = b; f->nfree = f->told = -1; struct inode *i; u32 rs = 0;
    if (!memcmp(s + 3, "EXFAT   ", 8)) {
        if (s[108] < 9 || s[108] > 12 || s[109] > 25 - s[108]) goto no;
        u32 ss = 1u << s[108]; f->ex = 1; ro = 1; f->bits = 32; f->fat0 = (u64)W32(s + 80) * ss; f->fatsz = (u64)W32(s + 84) * ss; f->data0 = (u64)W32(s + 88) * ss; f->ncl = W32(s + 92); f->rootcl = W32(s + 96); f->csz = ss << s[109]; f->nfat = 0; f->nfree = f->told = 0;
    }
    else {
        u32 ss = W16(s + 11), sc = s[13], res = W16(s + 14), fz = W16(s + 22) ? W16(s + 22) : W32(s + 36), tot = W16(s + 19) ? W16(s + 19) : W32(s + 32); rs = (W16(s + 17) * 32u + ss - 1) / (ss ? ss : 1);
        if ((ss != 512 && ss != 1024 && ss != 2048 && ss != 4096) || !sc || (sc & (sc - 1)) || !s[16] || s[16] > 2 || !fz || !res || tot <= res + (u64)s[16] * fz + rs) goto no;
        f->fat0 = (u64)res * ss; f->fatsz = (u64)fz * ss; f->nfat = s[16]; f->root0 = f->fat0 + f->fatsz * f->nfat; f->rootsz = (u64)rs * ss; f->data0 = f->root0 + f->rootsz; f->csz = sc * ss; f->ncl = (tot - res - s[16] * fz - rs) / sc; f->bits = !W16(s + 22) ? 32 : f->ncl < 4085 ? 12 : 16; f->rootcl = f->bits == 32 ? W32(s + 44) : 0; f->info = f->bits == 32 && W16(s + 48) && W16(s + 48) < res && !ro ? (u64)W16(s + 48) * ss : 0;
        if (f->info) { u32 a = 0, c = 0; if (dio(f, f->info, &a, 4, 0) || dio(f, f->info + 484, &c, 4, 0) || a != 0x41615252 || c != 0x61417272) f->info = 0; }      // or it's something else, and we'd write into that
    }
    // It can say what it wants. No more clusters than the disk has room for, or the table.
    u64 all = f->b->nsec * 512; if (f->fat0 + f->fatsz > f->data0 || f->data0 + f->csz > all) goto no; f->ncl = (u32)MIN((u64)f->ncl, MIN((all - f->data0) / f->csz, f->fatsz * 8 / (u64)f->bits - 2)); if (!f->ncl || (f->rootcl && !REAL(f, f->rootcl)) || (f->bits == 32 && !f->rootcl)) goto no;
    f->um = 022; for (const char *o = opts; o && *o;) { if (!strncmp(o, "umask=", 6)) { f->um = 0; for (const char *q = o + 6; *q >= '0' && *q < '8'; q++) f->um = f->um * 8 + (u32)(*q - '0'); } if (!strncmp(o, "uid=", 4)) f->uid = (u32)atoi(o + 4); if (!strncmp(o, "gid=", 4)) f->gid = (u32)atoi(o + 4); while (*o && *o != ',') o++; if (*o) o++; }
    b->priv = f; b->type = f->ex ? "exfat" : "vfat"; snprintf(b->src, 64, "/dev/%s", f->b->name); b->dev = f->b->rdev; b->disk = f->b; b->ro = ro; b->nocache = 1; b->sync = f_sync; b->statfs = f_statfs; b->fsync = f_fsync; b->bye = f_bye; f->b->users++;
    i = inode_new(b, S_IFDIR | (0777 & ~f->um), &f_dir, &dir_fops); struct fi *v = kzalloc(sizeof *v); i->priv = v; i->ino = 1; i->nlink = 2; i->size = 1u << 30; i->uid = f->uid; i->gid = f->gid; v->first = f->rootcl; b->root = d_attach(0, "", i); b->root->sb = b; b->root->hash = 1; i->size = 4096; return b;
no: kfree(f); kfree(b); return ERR_PTR(-EINVAL);
}

// A thunderos.iso that somebody dropped on the stick, and we were started out of it. Find it by the time it was made, and say where on the disk the packed system in it lies.
static int isoname(const char *n) { u64 l = strlen(n); char t[10]; if (l < 13 || !same(n + l - 4, ".iso")) return 0; memcpy(t, n, 9); t[9] = 0; return same(t, "thunderos"); }
int fat_iso(struct bdev *b, const char *made, struct piece **pc, u64 *size, u32 *first) {
    struct sb *s = fat_mount(b->in, 1, 0); if (IS_ERR(s)) return 0;
    struct inode *d = s->root->i, *i = 0; struct ent *e = kmalloc(sizeof *e); u8 *q = kmalloc(4096); int n = 0, room = 0; struct piece *p = 0; *size = 0;
    for (u64 at = 0; !i && next(d, at, e); at = e->next) {
        if (e->dir || !isoname(e->name)) continue;
        i = iget(d, e); if (f_fill(i, 8, q) || memcmp(q + 1, "CD001", 5) || memcmp(q + 813, made, 14) || f_fill(i, 11, q)) { inode_put(i); i = 0; }
    }
    for (u32 o = 0; i && o < 2048 && q[o] >= 34; o += q[o]) if (!memcmp(q + o + 33, "LIVE.IMG", 8)) {
        u64 at = W32(q + o + 2) * 2048ull, z = W32(q + o + 10), x; if (at + z > i->size) break;
        for (u64 k = 0; k * 4096 < z; k++) {
            if (where(i, at + k * 4096, 0, &x)) { n = 0; break; }
            struct piece *l = n ? &p[n - 1] : 0; if (l && l->st + l->n * 8 == x / 512) { l->n++; continue; }
            if (n == room) { room = room ? room * 2 : 8; struct piece *t = kmalloc((u64)room * sizeof *t); if (n) memcpy(t, p, (u64)n * sizeof *t); kfree(p); p = t; }
            p[n++] = (struct piece){ k, x / 512, 1 };
        }
        if (n) { *size = z; *first = FI(i)->first; } break;
    }
    if (i) inode_put(i);
    kfree(e); kfree(q); struct dentry *r = s->root; s->root = 0; r->hash = 0; d_put(r); f_bye(s); if (!n) kfree(p); *pc = n ? p : 0; return n;
}
