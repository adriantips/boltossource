// When memory runs out. What nobody has touched for a while gets squeezed, usually to a third, and comes back the moment somebody wants it.
// Files go first if there are plenty in memory, they're still on the disk. Only when all of that isn't enough does something have to close: the biggest thing around, tabs before anything else.
#include "k.h"
int unlz4(const u8 *s, u32 n, u8 *d, u32 cap); void vfs_flush_soon(void);
u64 g_memmin, g_memlow, g_memhigh;        // below min people wait, below low the squeezer gets up, at high it lies down again

// ---- LZ4, a page at a time
static u16 tab[1 << 11];
static u32 r32(const u8 *p) { return *(const u32 *)p; }
static u32 more(u8 *d, u32 o, u32 l) { for (; l >= 255; l -= 255) d[o++] = 255; d[o++] = (u8)l; return o; }
static u32 lz4(const u8 *s, u8 *d, u32 cap) {
    u32 i = 1, a = 0, o = 0; memset(tab, 0, sizeof tab);
    while (i < PG_SZ - 12) {
        u32 v = r32(s + i), h = v * 2654435761u >> 21, m = tab[h]; tab[h] = (u16)i;
        if (r32(s + m) != v || m >= i) { i += 1 + (i - a) / 32; continue; }
        while (i > a && m && s[i - 1] == s[m - 1]) i--, m--;
        u32 l = 4, lit = i - a; while (i + l < PG_SZ - 5 && s[i + l] == s[m + l]) l++;
        if (o + lit + lit / 255 + l / 255 + 5 > cap) return 0;
        u8 *t = &d[o++]; *t = (u8)(MIN(lit, 15u) << 4 | MIN(l - 4, 15u)); if (lit >= 15) o = more(d, o, lit - 15);
        memcpy(d + o, s + a, lit); o += lit; d[o++] = (u8)(i - m); d[o++] = (u8)((i - m) >> 8); if (l >= 19) o = more(d, o, l - 19);
        i += l; a = i;
    }
    u32 lit = PG_SZ - a; if (o + lit + lit / 255 + 2 > cap) return 0;
    d[o++] = (u8)(MIN(lit, 15u) << 4); if (lit >= 15) o = more(d, o, lit - 15);
    memcpy(d + o, s + a, lit); return o + lit;
}

// ---- where it goes: a squeezed page is a chain of 256 byte pieces, so nothing has to fit next to anything
struct bit { u32 next; union { struct { u16 len, ref; u32 sum; u8 b[244]; } h; u8 b[252]; }; };
_Static_assert(sizeof(struct bit) == 256, "bit");
#define BIT(id) ((struct bit *)((u8 *)pg_va(&g_pages[(id) >> 4]) + ((id) & 15) * 256))
#define MOST (244 + 11 * 252)             // three quarters of a page. Anything bigger isn't worth the trouble
static lk_t zl; static struct page part = { .prev = &part, .next = &part }; static u64 nz, nst, closed; static char last[16];
static void link(struct page *p) { p->next = part.next; p->prev = &part; part.next->prev = p; part.next = p; }
static void unlink(struct page *p) { p->prev->next = p->next; p->next->prev = p->prev; p->prev = p->next = 0; }
static u32 grab(void) {
    struct page *p = part.next; if (p == &part) { if (!(p = alloc_pages(0, A_TRY))) return 0; p->flags = PGF_SQZ; p->index = 0xFFFF; link(p); nst++; }
    u32 k = (u32)__builtin_ctzll(p->index); if (!(p->index &= p->index - 1)) unlink(p);
    return (u32)(p - g_pages) << 4 | k;
}
static void give(u32 id) { struct page *p = &g_pages[id >> 4]; if (!p->index) link(p); p->index |= 1u << (id & 15); if (p->index == 0xFFFF) { unlink(p); p->flags = 0; p->index = 0; nst--; free_pages(p, 0); } }
static void chain_off(u32 id) { while (id) { u32 n = BIT(id)->next; give(id); id = n; } }
static int blank(const u64 *p) { if (p[0] | p[200] | p[511]) return 0; for (int i = 0; i < 512; i += 8) if (p[i] | p[i + 1] | p[i + 2] | p[i + 3] | p[i + 4] | p[i + 5] | p[i + 6] | p[i + 7]) return 0; return 1; }
static u32 sum(const void *pg) { const u64 *p = pg; u64 a = 0x9E3779B97F4A7C15ull; for (int i = 0; i < 512; i++) a = (a ^ p[i]) * 0x9FB21C651E98DF25ull, a ^= a >> 29; return (u32)(a ^ a >> 32); }
// 0: it doesn't get smaller. SQ_ZERO: there's nothing on it at all.
u32 sq_put(const void *pg, int zok) {
    static u8 out[MOST + 8]; if (zok && blank(pg)) return SQ_ZERO;
    u32 n = lz4(pg, out, MOST), first = 0, *tail = &first, at = 0; if (!n) return 0;
    lk(&zl);
    while (at < n) {
        u32 id = grab(); if (!id) { chain_off(first); ulk(&zl); return 0; }
        struct bit *b = BIT(id); b->next = 0; *tail = id; tail = &b->next;
        if (!at) { b->h.len = (u16)n; b->h.ref = 1; b->h.sum = sum(pg); u32 k = MIN(n, 244u); memcpy(b->h.b, out, k); at = k; } else { u32 k = MIN(n - at, 252u); memcpy(b->b, out + at, k); at += k; }
    }
    nz++; ulk(&zl); return first;
}
int sq_get(u32 id, void *pg) {
    u8 in[MOST + 8]; struct bit *b = BIT(id); u32 n = b->h.len, at = MIN(n, 244u), was = b->h.sum; if (n > MOST) return -1;
    memcpy(in, b->h.b, at); for (u32 x = b->next; x && at < n; x = b->next) { b = BIT(x); u32 k = MIN(n - at, 252u); memcpy(in + at, b->b, k); at += k; }
    return at == n && unlz4(in, n, pg, PG_SZ) == PG_SZ && sum(pg) == was ? 0 : -1;
}
int sq_more(u32 id) { lk(&zl); struct bit *b = BIT(id); int ok = b->h.ref < 65535; b->h.ref = (u16)(b->h.ref + ok); ulk(&zl); return ok; }
void sq_drop(u32 id) { lk(&zl); if (!--BIT(id)->h.ref) { chain_off(id); nz--; } ulk(&zl); }
int sq_full(void) { return nst > g_total_pages / 2; }

// ---- who decides
static struct task *sqt; static struct waitq roomq; static u64 hush; static int force;
static u64 files(void) { i64 n = (i64)(g_cache_pages - g_pin_pages - cache_waiting()); return n > 0 ? (u64)n : 0; }
void mem_short(void) { if (sqt && sqt->state == T_HARD && (g_free_pages < g_memmin || now_ns() > hush)) sched_wake(sqt); }
// Somebody wants a page and there's hardly one left. A moment, please. Whoever has the most waits first, small programs later, and the one that draws the screen last.
void mem_wait(void) {
    if (!sqt || cur == sqt || cur->kthread || !cur->p) return;
    struct mm *m = cur->mm; u64 lim = drm_owner(cur->p) ? g_memmin / 4 : m && m->rss + m->sqz > g_total_pages / 16 ? g_memmin : g_memmin / 2;
    // The longer the wait, the less room will do, or others always get there first.
    for (int go = 0; go < 500 && g_free_pages < lim - lim / 2 * (u64)MIN(go, 200) / 200; go++) { mem_short(); if (sleep_on(&roomq, now_ns() + 10000000) == -ERESTART) return; }
}
int mem_files(void) { return files() > g_total_pages / 16; }
static struct mm *mm_of(struct proc *p) { for (struct task *t = p->threads; t; t = t->tnext) if (t->mm && !t->killed) return t->mm; return 0; }
// The panel, the lock screen and the like. They came with the system, and only root could have put them there.
static int homely(struct mm *m) { char w[64]; struct dentry *d = m->exef ? m->exef->d : 0; return d && d->i && !d->i->uid && d_path_in(d, g_root, w, sizeof w) > 0 && (!strncmp(w, "/usr/bin/thunder-", 17) || !strncmp(w, "/usr/lib/thunder/", 17)); }
// Nothing left to squeeze and still no room. The biggest one goes. Never init, never whoever draws the screen.
static void let_go(void) {
    static int dying; static u64 until; struct proc *b = dying ? proc_find(dying) : 0; if (b && !b->zombie && now_ns() < until) return;
    i64 bs = -2000; b = 0;
    for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) {
        struct mm *m = p->pid == 1 || p->zombie || p->exiting || p->oom <= -1000 || drm_owner(p) ? 0 : mm_of(p); if (!m) continue;
        i64 s = (i64)((m->rss + m->sqz / 3) * 1000 / g_total_pages) + p->oom; int small = m->rss + m->sqz < g_total_pages / 16;
        if (small && ((!p->euid && !p->un) || homely(m))) s -= 300;       // services and the desktop. Somebody needs them, and they'd hardly make room anyway
        if (s > bs) { bs = s; b = p; }
    }
    if (!b) return;
    struct mm *m = mm_of(b); kprintf("[mem] full. Closing %s (%d), %lu MB\n", b->comm, b->pid, (m->rss + m->sqz) / 256);
    dying = b->pid; until = now_ns() + 3000000000ull; closed++; strlcpy(last, b->leader ? b->leader->comm : b->comm, 16); sig_send_proc(b, SIGKILL, 0);
}
static int at, got;
static int step(void) {              // a stretch of the next program's memory. 1: that was the last one
    struct proc *p = proc_find(at); if (!p) p = proc_next(at); if (!p) { at = 0; return 1; } at = p->pid;
    struct mm *m = p->zombie ? 0 : mm_of(p); if (!m || p->pid == 1) { at++; return 0; }
    int done = 0; m->ref++; bkl_unlock(); int g = mm_squeeze(m, &done); bkl_lock(); mm_put(m); got += g; if (done) at++;
    return 0;
}
static void squeezer(void *x) {
    (void)x;
    for (;;) {
        if (!force) { if (g_free_pages >= g_memlow) sleep_hard(0); else sleep_for(100000000); }
        for (int dull = 0, thin = 0, was = 0; force || g_free_pages < g_memhigh;) {
            if (files() > g_total_pages / 8) got += (int)page_reclaim(128);
            if (cache_waiting() > g_total_pages / 64) vfs_flush_soon();
            int turn = step(); wq_wake(&roomq, 1); IO_OPEN(); cpu_pause(); IO_CLOSE(); if (!turn) continue;      // once around can take seconds, so mouse and clock get a word in after every piece
            if (got < 64) got += (int)page_reclaim(256);
            // It's full when time and again two rounds don't even fill the reserve. How long anybody waited says nothing, that could be a slow PC.
            int bad = g_free_pages < g_memmin; dull = got < 64 ? dull + 1 : 0; thin = bad && (u64)(got + was) < g_memhigh ? thin + 1 : 0; was = got; got = 0;
            if (thin > 2) { thin = 0; let_go(); sleep_for(20000000); continue; }
            if (dull > 4 && !force) { hush = now_ns() + 1000000000; break; }        // this is as good as it gets
            sleep_for(bad ? 1000000 : 40000000);         // time for what's in use to say so
        }
        wq_wake(&roomq, 1);
    }
}
void squeeze_init(void) {
    extern char g_cmdline[256]; force = strstr(g_cmdline, "squeeze") != 0;
    g_memmin = MIN(g_total_pages / 64, 32768ull) + 256; g_memlow = g_memmin * 2; g_memhigh = g_memmin * 3; sqt = task_new_kernel(squeezer, 0, "squeeze");
}
static long mem_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; char b[256]; int n = snprintf(b, 256, "total=%lu\nfree=%lu\nsqueezed=%lu\ninto=%lu\nclosed=%lu\n", g_total_pages << 12, (g_free_pages + files()) << 12, nz << 12, nst << 12, closed); if (closed) n += snprintf(b + n, 256 - (u64)n, "last=%s\n", last);
    long r = *pos >= (u64)n ? 0 : uio_put(u, b + *pos, MIN((u64)n - *pos, u->left)); if (r > 0) *pos += (u64)r; return r;
}
const struct fops memory_fops = { .read = mem_rd };
