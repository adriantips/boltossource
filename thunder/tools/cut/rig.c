// Pulls the plug on the real disk code, thousands of times. block.c, disk.c, vfs.c, ext2.c and journal.c run here unchanged, on a pretend PC with a
// pretend disk that remembers every write. Then: what if the power had gone here? Whatever wasn't flushed may be there, half there or missing.
//   cut -x HURTS [-s FIRST] [-n DISKS] [-c ONE]: damaged disks. Files may be gone, but nothing may fall over
//   cut -f IMAGE -x HURTS ...: the same with a FAT or exFAT image. Number 0 stays whole
//   cut -l LIVES [-s FIRST] [-n STICKS]: only the USB edition's log, on sticks that die again and again
//   cut [-u] [-s FIRST] [-n SEEDS] [-j AT ONCE] [-k CUTS EACH] [-c ONE CUT] [-v]      -v says what the kernel says, -t SECONDS it may take
#include "k.h"
#include "block.h"
#include "journal.h"
#include "keep.h"
#include "disk.h"
#include "rig.h"
#include "look.h"

// ---- dice
static u64 rs; static u64 rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs * 0x2545F4914F6CDD1Dull; }
static void sow(u64 a, u64 b) { rs = (a + 1) * 0x9E3779B97F4A7C15ull ^ (b + 7) * 0xD6E8FEB86659FD93ull; for (int i = 0; i < 8; i++) rnd(); }
static u32 dice(u32 n) { return n ? (u32)((rnd() >> 20) % n) : 0; }
static int one_in(u32 n) { return dice(n) == 0; }

// ---- talking
static int loud; static char ring[1 << 16]; static u32 rn; static u64 vnow = 1000000000;
void kprintf(const char *f, ...) { char b[600]; __builtin_va_list a; __builtin_va_start(a, f); int n = h_vsn(b, 600, f, a); __builtin_va_end(a); if (loud) { h_out("    "); h_out(b); } for (char *p = b; *p; p++) ring[rn++ & 65535] = *p; (void)n; }
static void P(const char *f, ...) { char b[6000]; __builtin_va_list a; __builtin_va_start(a, f); h_vsn(b, 6000, f, a); __builtin_va_end(a); h_out(b); }
static void tail(void) { char b[1601]; u32 n = MIN(rn, 1600u); for (u32 i = 0; i < n; i++) b[i] = ring[(rn - n + i) & 65535]; b[n] = 0; P("---- the kernel's last words\n%s----\n", b); }
#define DIE(...) do { P(__VA_ARGS__); tail(); h_exit(9); } while (0)

// ---- memory
struct cpu g_cpu[MAXCPU]; int g_ncpu = 1; struct page *g_pages; u64 g_npages, g_free_pages, g_total_pages, g_cache_pages, g_pin_pages, g_memmin, g_memlow; void mem_wait(void) { } void sched_wake(struct task *t) { (void)t; } static u32 hint; static int tight;
void zero_page(void *p) { memset(p, 0, 4096); } void copy_page(void *d, const void *s) { memcpy(d, s, 4096); }
struct page *alloc_pages(int o, int fl) {
    if (!o && g_free_pages < g_total_pages / 32 + 64) page_reclaim(128);
    for (int go = 0; go < 4; go++) {
        u32 n = 1u << o; for (u64 k = 0; k < g_npages; k += n) { u32 at = (u32)((hint + k) & ~(u64)(n - 1)) % (u32)g_npages, j = 0; if (at + n > g_npages) continue; while (j < n && g_pages[at + j].flags & PGF_FREE) j++; if (j < n) continue; hint = at + n; struct page *p = &g_pages[at]; for (j = 0; j < n; j++) p[j].flags = 0; *p = (struct page){ .ref = 1, .order = (u8)o }; p->prev = p->next = (void *)0xDEAD; g_free_pages -= n; for (j = 0; j < n; j++) if (fl & A_ZERO) zero_page(pg_va(p + j)); else memset(pg_va(p + j), 0xA5, 4096); return p; }
        if (!page_reclaim(256u << go)) break;
    }
    return 0;
}
void free_pages(struct page *p, int o) { if (p->flags & PGF_FREE) DIE("page %llx freed twice\n", pg_pa(p)); if (p->ref > 1) DIE("page %llx freed with %u holding on\n", pg_pa(p), p->ref); for (int j = 0; j < 1 << o; j++) { p[j].flags = PGF_FREE; memset(pg_va(p + j), 0x5A, 4096); } p->ref = 0; g_free_pages += 1u << o; }
void pg_put(struct page *p) { if (!p->ref) DIE("page %llx put once too often\n", pg_pa(p)); if (--p->ref) return; if (p->flags & PGF_CACHE) DIE("cache page %llx lost its owner\n", pg_pa(p)); free_pages(p, 0); }
// Always at the same address, or the same seed wouldn't be the same run. And nothing gets used again right away, so holding on to it too long shows
static int only = -1; static u64 heap, hused, hkeep = 96ull << 20, slide; static u8 *hbase; static struct { u64 *first, *last; } bin[40]; static int bin_of(u64 n) { int k = 5; while (1ull << k < n + 16) k++; return k; }
void *kmalloc(u64 n) {
    int k = bin_of(n); u64 *p = hused > hkeep ? bin[k].first : 0; if (!hbase) hbase = h_map(0x0E0000000000ull + slide, 3ull << 30, 0);
    if (p) { if (!(bin[k].first = (u64 *)p[1])) bin[k].last = 0; } else { if (hused + (1ull << k) > 3ull << 30) DIE("out of heap\n"); p = (u64 *)(hbase + hused); hused += 1ull << k; }
    memset(p, 0xA5, n + 16); p[0] = n; heap += n; return p + 2;
} void *kzalloc(u64 n) { void *p = kmalloc(n); memset(p, 0, n); return p; }
void kfree(void *v) { if (!v) return; u64 *p = (u64 *)v - 2; int k = bin_of(p[0]); if (p[0] == 0x5A5A5A5A5A5A5A5Aull) DIE("freed twice\n"); heap -= p[0]; memset(p, 0x5A, p[0] + 16); p[1] = 0; if (bin[k].last) bin[k].last[1] = (u64)p; else bin[k].first = p; bin[k].last = p; } char *kstrdup(const char *s) { char *p = kmalloc(strlen(s) + 1); strcpy(p, s); return p; }

// ---- one CPU, tasks that take turns, and dice for who's next
struct co { struct task t; struct proc p; u64 rsp, at; u8 *stk; }; static struct co *cos[80]; static int nco; static u64 deepest; static struct co main_co;
#define STK (256 << 10)
#ifdef __aarch64__
#define FRAME 20
#define LR 11
__asm__(".globl _swtch\n.p2align 2\n_swtch: sub sp, sp, #160\nstp x19, x20, [sp]\nstp x21, x22, [sp, #16]\nstp x23, x24, [sp, #32]\nstp x25, x26, [sp, #48]\nstp x27, x28, [sp, #64]\nstp x29, x30, [sp, #80]\nstp d8, d9, [sp, #96]\nstp d10, d11, [sp, #112]\nstp d12, d13, [sp, #128]\nstp d14, d15, [sp, #144]\nmov x9, sp\nstr x9, [x0]\nmov sp, x1\nldp x19, x20, [sp]\nldp x21, x22, [sp, #16]\nldp x23, x24, [sp, #32]\nldp x25, x26, [sp, #48]\nldp x27, x28, [sp, #64]\nldp x29, x30, [sp, #80]\nldp d8, d9, [sp, #96]\nldp d10, d11, [sp, #112]\nldp d12, d13, [sp, #128]\nldp d14, d15, [sp, #144]\nadd sp, sp, #160\nret\n");
#else
#define FRAME 8
#define LR 6
__asm__(".globl _swtch\n_swtch: pushq %rbx; pushq %rbp; pushq %r12; pushq %r13; pushq %r14; pushq %r15; movq %rsp, (%rdi); movq %rsi, %rsp; popq %r15; popq %r14; popq %r13; popq %r12; popq %rbp; popq %rbx; ret\n");
#endif
void swtch(u64 *save, u64 to);
static struct timer *tms[64]; static int ntm, indoors;      // indoors: something an interrupt would do. That can't wait for anything
void timer_del(struct timer *t) { for (int i = 0; i < ntm; i++) if (tms[i] == t) tms[i] = tms[--ntm]; } void timer_add(struct timer *t, u64 at) { timer_del(t); if (ntm == 64) DIE("too many timers\n"); t->at = at; tms[ntm++] = t; }
static void ticktock(void) { for (int i = 0; i < ntm; i++) if (tms[i]->at <= vnow) { struct timer *t = tms[i]; tms[i] = tms[--ntm]; i = -1; indoors++; t->fn(t); indoors--; } }
static void who_waits(void); static void stuck_(void); static u64 moves;      // moves: whatever reaches a disk counts as life
static void pick(void) {
    static u64 was, at; if (moves != was) was = moves, at = vnow; else if (vnow - at > 1800000000000ull) stuck_();
    struct co *me = (struct co *)cur, *to = 0; if (indoors) DIE("%s waits, and nobody in here may\n", me->t.comm); vnow += dice(4000); ticktock();
    for (;;) {
        int n = 0; for (int i = 0; i < nco; i++) if (cos[i] && cos[i]->t.state == T_RUN && !dice((u32)++n)) to = cos[i];
        if (to) break;
        u64 best = FOREVER; for (int i = 0; i < nco; i++) if (cos[i] && cos[i]->t.state != T_DEAD && cos[i]->at < best) best = cos[i]->at;
        for (int i = 0; i < ntm; i++) best = MIN(best, tms[i]->at);
        if (best == FOREVER) { who_waits(); DIE("everybody waits for somebody else\n"); }
        if (best > vnow) vnow = best; ticktock();
        for (int i = 0; i < nco; i++) if (cos[i] && cos[i]->t.state != T_DEAD && cos[i]->at <= vnow) { cos[i]->t.timed = 1; cos[i]->at = FOREVER; cos[i]->t.state = T_RUN; }
    }
    for (int i = 0; i < nco; i++) if (cos[i] && cos[i]->at <= vnow && cos[i]->t.state != T_DEAD) { cos[i]->t.timed = 1; cos[i]->at = FOREVER; cos[i]->t.state = T_RUN; }
    if (to == me) return; g_cpu[0].curt = &to->t; swtch(&me->rsp, to->rsp);
}
static struct co *seat_for(struct co *c) { for (int i = 1; i < nco; i++) if (cos[i]->t.state == T_DEAD && &cos[i]->t != cur && cos[i]->t.kthread) { h_give(cos[i]->stk); h_give(cos[i]); return cos[i] = c; } if (nco == 80) DIE("too many tasks\n"); return cos[nco++] = c; }
static void co_start(void) { cur->kfn(cur->karg); struct co *c = (struct co *)cur; if (c->t.jn || c->t.held) DIE("%s left with %d changes and %d locks\n", c->t.comm, c->t.jn, c->t.held); u64 d = 0; while (d < STK && c->stk[d] == 0xCC) d++; if (STK - d > deepest) deepest = STK - d; c->t.state = T_DEAD; c->at = FOREVER; pick(); __builtin_trap(); }
struct task *task_new_kernel(void (*fn)(void *), void *arg, const char *name) {
    struct co *c = h_get(sizeof *c); memset(c, 0, sizeof *c); c->stk = h_get(STK + 64); memset(c->stk, 0xCC, STK); c->t.kfn = fn; c->t.karg = arg; c->t.p = &c->p; c->at = FOREVER; strcpy(c->t.comm, name); c->t.state = T_RUN; c->t.kthread = 1;
    u64 *sp = (u64 *)(((u64)c->stk + STK) & ~15ull); sp -= FRAME; for (int i = 0; i < FRAME; i++) sp[i] = 0; sp[LR] = (u64)co_start; c->rsp = (u64)sp; seat_for(c); return &c->t;
}
static void who_waits(void) {                                       // everybody, and where they stand
    for (int i = 0; i < nco; i++) { struct co *c = cos[i]; if (!c || c->t.state == T_DEAD) continue; P("  %s: %s, in a change: %d, locks: %d%s\n", c->t.comm, c->t.state == T_RUN ? "could go" : "waits", c->t.jn, c->t.held, c->at == FOREVER ? "" : ", has an alarm set"); if (&c->t == cur) continue;
#ifdef __aarch64__
        void *pc[12]; int n = 0; u64 *f = (u64 *)((u64 *)c->rsp)[10]; pc[n++] = (void *)((u64 *)c->rsp)[11]; while (n < 12 && f && f[1]) { pc[n++] = (void *)f[1]; f = (u64 *)f[0]; } h_names(pc, n);
#endif
    }
}
void rig_late(void) { P("it's been too long. At %llu s:\n", vnow / 1000000000); who_waits(); tail(); }
static void person(void (*fn)(void *), void *arg, const char *name) { task_new_kernel(fn, arg, name)->kthread = 0; }
static int patience = 600; static int alive(void) { int n = 0; for (int i = 0; i < nco; i++) n += cos[i] && cos[i] != &main_co && cos[i]->t.state != T_DEAD && !cos[i]->t.kthread; return n; }
void wq_add(struct waitq *q, struct wait *w) { w->q = q; w->prev = 0; w->next = q->head; if (q->head) q->head->prev = w; q->head = w; }
void wq_del(struct wait *w) { if (!w->q) return; if (w->prev) w->prev->next = w->next; else w->q->head = w->next; if (w->next) w->next->prev = w->prev; w->q = 0; }
void wq_wake(struct waitq *q, u32 ev) { (void)ev; for (struct wait *w = q->head; w; w = w->next) if (w->t->state != T_DEAD) { w->t->state = T_RUN; ((struct co *)w->t)->at = FOREVER; } }
static int nap(struct waitq *q, u64 dl) { struct task *t = cur; struct wait w = { .t = t }; if (dl != FOREVER && vnow >= dl) return -ETIMEDOUT; if (q) wq_add(q, &w); t->timed = 0; t->state = T_HARD; ((struct co *)t)->at = dl; pick(); if (q) wq_del(&w); return t->timed ? -ETIMEDOUT : 0; }
int sleep_on(struct waitq *q, u64 dl) { return nap(q, dl); } int sleep_till(struct waitq *q, u64 dl) { return nap(q, dl); } int sleep_hard(struct waitq *q) { return nap(q, FOREVER); } void sleep_for(u64 ns) { nap(0, vnow + ns); }
static void yield(void) { pick(); }
void bkl_lock(void) { if (one_in(3)) yield(); } void bkl_unlock(void) { } void bkl_breath(void) { if (one_in(3)) yield(); } int bkl_mine(void) { return 1; } void io_open(void) { } void io_close(void) { } void lk(lk_t *l) { (void)l; }
u64 now_ns(void) { return vnow += 20; } u64 wall_ns(void) { return 1766000000000000000ull + vnow; } u32 krand(void) { return (u32)rnd(); } void wasm_idle(void) { } void wasm_halt(void) { DIE("it stopped the CPU\n"); } u64 wasm_cycles(void) { return vnow; }

// ---- what the disk saw. One record for each write that finished, in order, and one for each flush
struct ev { u32 wr, n; u64 lba, off, upto; }; struct say { u32 kind, w, op, pad; u64 from, at, a, b; };       // upto: a flush covers everything before this one. A write was on its way since that one
enum { OP = 1, SAFE, SIZE, VERS, OVERW, KIND, TORN };       // TORN: the stick lost what it hadn't saved, and from here on nobody writes down what they do
#define MAXEV 200000
#define MAXSAY 200000
#define DATA (1200ull << 20)
static struct shared { u64 nev, nsay, ndata; u32 hurt[3]; struct ev ev[MAXEV]; struct say say[MAXSAY]; u8 data[]; } *sh; static int logging, full;
static u8 *disk; static u64 dsize; static int cfg_keep; static u8 *basei; static u64 bsize; static struct bdev *kb, *kd[2];      // cfg_keep: the USB edition. Our disk is the stick, and the filesystem is made of basei plus the log on the stick
 static u64 breaks = ~0ull; static int broken;      // from this write on, it says no
static void say_(u32 kind, u32 w, u32 op, u64 from, u64 a, u64 b) { moves++; if (!logging) return; if (sh->nsay == MAXSAY) { full = 1; return; } sh->say[sh->nsay++] = (struct say){ kind, w, op, 0, from, sh->nev, a, b }; }
static void wait_io(void) { if (one_in(8)) return; nap(0, vnow + 20000 + dice(180000)); }
// The disk picks the data up some time between start and end. If it changes in between, that shows.
static void sip(u8 *t, void **va, u64 z, u64 late, u64 now) { for (u64 s = 0; s < z; s++) if ((late >> (s & 63) & 1) == now) memcpy(t + s * 512, (u8 *)va[s / 8] + s % 8 * 512, 512); }
static void pour(int which, u64 lba, u64 z, void **va) { moves++; for (u64 s = 0; s < z; s++) memcpy((u8 *)va[s / 8] + s % 8 * 512, (which ? basei : disk) + (lba + s) * 512, 512); }
static void wrote(u64 lba, u64 z, const u8 *t, u64 from) {
    moves++; memcpy(disk + lba * 512, t, z * 512); if (!logging) return; if (sh->nev == MAXEV || sh->ndata + z * 512 > DATA) { full = 1; logging = 0; return; }
    memcpy(sh->data + sh->ndata, t, z * 512); sh->ev[sh->nev++] = (struct ev){ 1, (u32)z, lba, sh->ndata, from }; sh->ndata += z * 512;
}
static void flushed(u64 from) { if (logging && sh->nev < MAXEV) sh->ev[sh->nev++] = (struct ev){ 0, 0, 0, 0, from }; }
static void sane(int which, u64 lba, u64 z, int wr) { if (which && wr) DIE("somebody writes to the packed system: block %llu\n", lba / 8); if ((lba + z) * 512 > (which ? bsize : dsize)) DIE("block %llu is past the end\n", lba / 8); if (!z) DIE("nothing to do at %llu\n", lba); }
// Kind one: takes many orders and does them in any order it likes. Some of these never ring, and some have fits.
static int cfg_kind, cfg_deep, cfg_most, cfg_mute, cfg_fits, cfg_slow, cfg_4k, stuck[2]; static struct seat { struct trip *t; u8 *b; u64 late, from; int home, lazy; } seats[2][64]; static struct waitq armq;
static void p_end(struct seat *s) {
    struct trip *t = s->t; int e = 0; if (t->how != READ && sh->nev >= breaks) broken = e = 1;
    else if (t->how == FLUSH) flushed(s->from); else if (t->how == WRITE) { sip(s->b, t->va, t->secs, s->late, 1); wrote(t->lba, t->secs, s->b, s->from); } else if (s->late & 1) pour(!!t->w->drv, t->lba, t->secs, t->va);
    if (s->b) h_give(s->b); *s = (struct seat){ 0 }; indoors++; trip_back(t, e); indoors--;
}
static void arm(void *a) {
    struct seat *s = seats[(u64)a]; int *st = &stuck[(u64)a];         // lazy: this many others get to go first. A bad spot can take a disk a while
    for (;;) {
        int n = 0, k = -1; for (int lazy = 0; lazy < 2 && k < 0; lazy++) for (int i = 0; i < 64; i++) if (s[i].t && !s[i].home && (lazy || !s[i].lazy) && !dice((u32)++n)) k = i; if (k < 0 || *st) { nap(&armq, FOREVER); continue; }
        if (!one_in(8)) nap(0, vnow + (20000 + dice(180000)) / (u64)n); if (*st) continue; if (cfg_fits && one_in((u32)cfg_fits)) { *st = 1; continue; }
        for (int i = 0; i < 64; i++) if (s[i].lazy) s[i].lazy--;
        if (cfg_mute) s[k].home = 1; else { s[k].t->w->nirq++; p_end(&s[k]); }
    }
}
static void p_meet(struct bdev *w) { w->deep = cfg_deep; w->most = cfg_most; w->poll = cfg_mute == 1; }      // 2: it says it rings, and then it doesn't
static int p_go(struct bdev *w, struct trip *t) {
    struct seat *s = seats[!!w->drv]; int k = 0; while (k < 64 && s[k].t) k++; if (k >= cfg_deep) DIE("too much at once: %d\n", k); s += k; if (t->how != FLUSH) sane(!!w->drv, t->lba, t->secs, t->how); if (t->n > cfg_most) DIE("%d pages at once\n", t->n);
    *s = (struct seat){ .t = t, .late = rnd() & rnd(), .from = sh->nev, .lazy = one_in(40) ? (int)dice(400) : 0 }; if (t->how == WRITE) { s->b = h_get(t->secs * 512ull); sip(s->b, t->va, t->secs, s->late, 0); } if (t->how == READ && !(s->late & 1)) pour(!!w->drv, t->lba, t->secs, t->va); wq_wake(&armq, 1); return 0;
}
static void p_look(struct bdev *w) { struct seat *s = seats[!!w->drv]; for (int i = 0; i < 64; i++) if (s[i].t && s[i].home) p_end(&s[i]); }
static void p_help(struct bdev *w) {      // it starts over, and gets everything again. Even what it had done already
    int d = !!w->drv; if (!stuck[d]) DIE("%s was fine\n", w->name); nap(0, vnow + 3000000); for (int i = 0; i < 64; i++) { struct seat *s = &seats[d][i]; if (!s->t || s->t->how != WRITE || !one_in(2) || sh->nev >= breaks) continue; sip(s->b, s->t->va, s->t->secs, s->late, 1); wrote(s->t->lba, s->t->secs, s->b, s->from); s->from = sh->nev; } stuck[d] = 0; wq_wake(&armq, 1);
}
const struct dops nvme_ops = { .max = 256, .patience = 10, .meet = p_meet, .go = p_go, .look = p_look, .help = p_help }, sata_ops = { .max = 168, .patience = 35, .alone = 1, .meet = p_meet, .go = p_go, .look = p_look, .help = p_help };
// Kind two: one thing at a time
static int o_read(blkdev_t *d, u64 l, u32 n, void *p) { void *v[32]; for (int i = 0; i < 32; i++) v[i] = (u8 *)p + i * 4096; sane(!!d->drv, l, n, 0); int late = one_in(2); if (late) wait_io(); pour(!!d->drv, l, n, v); if (!late) wait_io(); return 0; }
static int o_write(blkdev_t *d, u64 l, u32 n, const void *p) {
    void *v[32]; for (int i = 0; i < 32; i++) v[i] = (u8 *)p + i * 4096; sane(!!d->drv, l, n, 1); if (sh->nev >= breaks) { broken = 1; wait_io(); return -1; }
    u8 *t = h_get(n * 512ull); u64 late = rnd() & rnd(), from = sh->nev; sip(t, v, n, late, 0); wait_io(); sip(t, v, n, late, 1); wrote(l, n, t, from); h_give(t); return 0;
}
static int o_flush(blkdev_t *d) { (void)d; if (sh->nev >= breaks) { broken = 1; return -1; } u64 up = sh->nev; wait_io(); flushed(up); return 0; }
// Kind three: a USB stick, see plug.h
#include "plug.h"
static int home(void) { return g_root || kd[0] || (cfg_keep && g_nbdev > 1); }                     // somebody runs from it, so everybody waits until it's back
static void which_disk(void) { slide = (u64)dice(1 << 16) << 14; hkeep = one_in(2) ? 96ull << 20 : (u64)dice(4 << 20); cfg_kind = only >= 0 ? only : (int)dice(4); moods(); cfg_deep = one_in(3) ? 1 + (int)dice(4) : 8 + (int)dice(53); cfg_most = one_in(2) ? 168 : 8 + (int)dice(120); cfg_mute = one_in(4) ? 1 + (int)dice(2) : 0; cfg_fits = one_in(5) ? 100 + (int)dice(2000) : 0; cfg_slow = one_in(3); cfg_4k = one_in(4); }
static blkdev_t dev, dev2, onusb[8]; static int nusb; unsigned g_blkfresh; int blk_count(void) { return cfg_kind == 3 ? nusb : 1 + cfg_keep; } blkdev_t *blk_get(int i) { return cfg_kind == 3 ? &onusb[i] : i ? &dev2 : &dev; }
int blk_register(const blkdev_t *d) { int i = 0; while (i < nusb && (onusb[i].sectors || strcmp(onusb[i].name, d->name))) i++; if (i == 8) DIE("too many disks\n"); if (i == nusb) nusb++; onusb[i] = *d; g_blkfresh |= 1u << i; return i; } void blk_gone(const char *n) { for (int i = 0; i < nusb; i++) if (!strcmp(onusb[i].name, n)) onusb[i].sectors = 0; }
 int keep_can(void) { return 1; }

// ---- things the rest of the kernel does
void sys_add(const char *p, const char *t) { if (loud && strstr(p, "thunder")) P("    %s: %s", p, t); } void sys_link(const char *p, const char *t) { (void)p; (void)t; } void dev_add(const char *p, u32 m, u64 r, const struct fops *o, void *v) { (void)p; (void)m; (void)r; (void)o; (void)v; } void dev_priv(u64 r, void *v) { (void)r; (void)v; }
const struct fops *dev_fops(u64 r, void **p, u32 m) { (void)r; (void)p; (void)m; return 0; } long dev_opened(struct file *f) { (void)f; return 0; } void ep_forget(struct file *f) { (void)f; } const struct fops fifo_fops; void locks_drop_file(struct file *f) { (void)f; } void locks_drop_posix(struct inode *i, int p) { (void)i; (void)p; }
void notify_at(struct dentry *x, u32 m) { (void)x; (void)m; } static int home(void); int mnt_of(u64 rdev, char *path, int cap) { (void)cap; if (!home() || !(cfg_keep || (g_bdev[0] && rdev == g_bdev[0]->rdev))) return 0; strcpy(path, "/"); return 1; } void flush_poll(struct cpu *c) { (void)c; } void mm_tidy(struct mm *m) { (void)m; } void mnt_free(struct mnt *m) { (void)m; } void notify_ev(struct inode *d, const char *n, u32 m, struct inode *s) { (void)d; (void)n; (void)m; (void)s; } struct proc *proc_next(int p) { (void)p; return 0; }
u32 uid_in(u32 v) { return v; } u32 gid_in(u32 v) { return v; } int copy_out(u64 u, const void *s, u64 n) { memcpy((void *)u, s, n); return 0; } int raw_copy(void *d, const void *s, u64 n) { memcpy(d, s, n); return 0; } long str_in(char *d, u64 u, u64 c) { return (long)strlcpy(d, (char *)u, c); }
void uio_one(struct uio *u, struct iov *v, void *p, u64 n, int kern) { *v = (struct iov){ (u64)p, n }; *u = (struct uio){ .v = v, .n = 1, .left = n, .kern = kern }; }
static void fault(struct uio *u) { if (!u->kern && one_in(10)) { if (one_in(2)) yield(); else nap(0, vnow + dice(900000)); } }      // the page wasn't there yet, and fetching it takes a moment
long uio_get(struct uio *u, void *d, u64 n) { fault(u); memcpy(d, (void *)(u->v->base + u->off), n); u->off += n; u->left -= n; return (long)n; } long uio_put(struct uio *u, const void *s, u64 n) { fault(u); memcpy((void *)(u->v->base + u->off), s, n); u->off += n; u->left -= n; return (long)n; }
#undef strlcpy
u64 strlcpy_(char *d, const char *s, u64 n) { u64 l = strlen(s); if (n) { u64 k = MIN(l, n - 1); memcpy(d, s, k); d[k] = 0; } return l; }

// The parts of sys.c that take names away and move them, the way it does it
static void d_move(struct dentry *x, struct dentry *np, const char *nn, struct dentry **slot) {
    struct inode *i = x->i; inode_get(i); struct dentry *n = d_attach(np, nn, i); d_drop(x); void d_reparent(struct dentry *k, struct dentry *np);
    while (x->kids) { struct dentry *k = x->kids; x->kids = k->sib; if (k->sib) k->sib->sibp = 0; k->sib = k->sibp = 0; d_reparent(k, n); } d_put(x); *slot = n;
}
static long rm(const char *p, int dir) {
    char last[260]; struct dentry *q = path_walk(0, p, LK_PARENT, last); if (IS_ERR(q)) return PTR_ERR(q); struct dentry *x = d_lookup(q, last); long r; if (IS_ERR(x)) { d_put(q); return PTR_ERR(x); }
    if (!x->i) r = -ENOENT; else if (dir != S_ISDIR(x->i->mode)) r = dir ? -ENOTDIR : -EISDIR; else if (d_ro(q)) r = -EROFS; else { r = q->i->op->unlink(q->i, last, x->i); if (!r) { d_drop(x); d_stale(q, last); } } d_put(x); d_put(q); return r;
}
static long ln(const char *a, struct dentry *s, const char *b) {
    char last[260]; if (a) s = path_walk(0, a, LK_NOFOLLOW, 0); else d_get(s); if (IS_ERR(s)) return PTR_ERR(s); struct dentry *t = path_walk(0, b, LK_PARENT, last); if (IS_ERR(t)) { d_put(s); return PTR_ERR(t); } struct dentry *x = d_lookup(t, last); long r;
    if (IS_ERR(x)) r = PTR_ERR(x); else { if (x->i) r = -EEXIST; else if (S_ISDIR(s->i->mode)) r = -EPERM; else if (d_ro(t)) r = -EROFS; else { r = t->i->op->link(t->i, last, s->i); if (!r) { inode_get(s->i); d_name(x, s->i); } } d_put(x); } d_put(s); d_put(t); return r;
}
static long mv(const char *a, const char *b) {
    char on[260], nn[260]; struct dentry *s = path_walk(0, a, LK_PARENT, on); if (IS_ERR(s)) return PTR_ERR(s); struct dentry *t = path_walk(0, b, LK_PARENT, nn); if (IS_ERR(t)) { d_put(s); return PTR_ERR(t); }
    struct dentry *x = d_lookup(s, on), *y = d_lookup(t, nn); long r = 0; if (IS_ERR(x)) { r = PTR_ERR(x); x = 0; } if (IS_ERR(y)) { r = PTR_ERR(y); y = 0; } if (r) goto out;
    r = -ENOENT; if (!x->i) goto out; if (x->i == y->i) { r = 0; goto out; } r = -EROFS; if (d_ro(s)) goto out; r = -EINVAL; for (struct dentry *k = t; k; k = k->parent) if (k == x) goto out;
    if (y->i) { r = -ENOTDIR; if (S_ISDIR(x->i->mode) && !S_ISDIR(y->i->mode)) goto out; r = -EISDIR; if (!S_ISDIR(x->i->mode) && S_ISDIR(y->i->mode)) goto out; }
    r = s->i->op->rename(s->i, on, t->i, nn, x->i, y->i); if (!r) { d_drop(y); d_move(x, t, nn, &x); d_stale(s, on); d_stale(t, nn); }
out: if (x) d_put(x); if (y) d_put(y); d_put(s); d_put(t); return r;
}

// ---- a fresh disk
static u64 blocks; static u32 cfg_j, cfg_log, cfg_isz = 256, cfg_max;
static void w32(u8 *p, u32 v) { *(u32 *)p = v; } static void w16(u8 *p, u32 v) { *(u16 *)p = (u16)v; } static void bit(u8 *m, u32 k) { m[k / 8] |= (u8)(1 << (k & 7)); }
static void mkfs(void) {
    u32 bpg = 4096, ipg = 512, isz = cfg_isz, ng = (u32)((blocks + bpg - 1) / bpg), it = ipg * isz / 4096, gdt = 1 + (ng * 32 + 4095) / 4096; memset(disk, 0, dsize); u8 *s = disk + 1024;
    u32 fb = 0, fi = 0; for (u32 g = 0; g < ng; g++) {
        u32 b0 = g * bpg, n = MIN(bpg, (u32)blocks - b0); u8 *d = disk + 4096 + g * 32, *bm = disk + (u64)(b0 + gdt) * 4096, *ib = bm + 4096; w32(d, b0 + gdt); w32(d + 4, b0 + gdt + 1); w32(d + 8, b0 + gdt + 2);
        for (u32 k = 0; k < gdt + 2 + it; k++) bit(bm, k); for (u32 k = n; k < 32768; k++) bit(bm, k); for (u32 k = ipg; k < 32768; k++) bit(ib, k); w16(d + 12, n - gdt - 2 - it); w16(d + 14, ipg); fb += n - gdt - 2 - it; fi += ipg;
    }
    u8 *d = disk + 4096, *bm = disk + (u64)*(u32 *)d * 4096, *ib = bm + 4096, *tb = ib + 4096; u32 at = gdt + 2 + it; for (u32 k = 0; k < 11; k++) bit(ib, k); w16(d + 14, ipg - 11); fi -= 11; w16(d + 16, 2);
#define NODE(n) (tb + ((n) - 1) * isz)
    for (int k = 0; k < 2; k++) { u8 *r = NODE(k ? 11 : 2), *p = disk + (u64)at * 4096; w16(r, S_IFDIR | 0755); w32(r + 4, 4096); w16(r + 26, k ? 2 : 3); w32(r + 28, 8); w32(r + 40, at); bit(bm, at++); w32(p, k ? 11 : 2); w16(p + 4, 12); p[6] = 1; p[7] = 2; p[8] = '.'; w32(p + 12, 2); w16(p + 16, k ? 4084 : 12); p[18] = 2; p[19] = 2; p[20] = p[21] = '.'; if (!k) { w32(p + 24, 11); w16(p + 28, 4072); p[30] = 10; p[31] = 2; memcpy(p + 32, "lost+found", 10); } fb--; }
    w16(d + 12, *(u16 *)(d + 12) - 2u);
    if (cfg_j) {        // the journal, spread over the groups like any other file
        u8 *r = NODE(8); u32 *lv = 0, blk = 0, g = 0, k = at; w16(r, S_IFREG | 0600); w16(r + 26, 1); w32(r + 4, cfg_j * 4096);
#define NEXT() ({ for (;;) { u32 b0 = g * bpg, n = MIN(bpg, (u32)blocks - b0); if (k < n && k < bpg / 2 + 1000) break; g++; k = gdt + 2 + it; } u8 *dd = disk + 4096 + g * 32; bit(disk + (u64)*(u32 *)dd * 4096, k); w16(dd + 12, *(u16 *)(dd + 12) - 1u); fb--; blk++; g * bpg + k++; })
        u32 *l2 = 0; for (u32 x = 0; x < cfg_j; x++) { u32 *slot; if (x < 12) slot = (u32 *)(r + 40) + x; else if (x < 12 + 1024) { if (!lv) { u32 b = NEXT(); w32(r + 88, b); lv = (u32 *)(disk + (u64)b * 4096); } slot = lv + (x - 12); } else { u32 y = x - 12 - 1024; if (!l2) { u32 b = NEXT(); w32(r + 92, b); l2 = (u32 *)(disk + (u64)b * 4096); } if (!l2[y / 1024]) l2[y / 1024] = NEXT(); slot = (u32 *)(disk + (u64)l2[y / 1024] * 4096) + y % 1024; } *slot = NEXT(); }
        w32(r + 28, blk * 8); w32(s + 92, 4); w32(s + 224, 8); void *f = disk + (u64)*(u32 *)(r + 40) * 4096; j_make(f, cfg_log, s + 104, (u32)rnd() >> 3);
    }
    w32(s, ng * ipg); w32(s + 4, (u32)blocks); w32(s + 12, fb); w32(s + 16, fi); w32(s + 24, 2); w32(s + 28, 2); w32(s + 32, bpg); w32(s + 36, bpg); w32(s + 40, ipg); w16(s + 54, 0xFFFF); w16(s + 56, 0xEF53); w16(s + 58, 1); w16(s + 60, 1); w32(s + 76, 1); w32(s + 84, 11); w16(s + 88, isz); w32(s + 96, 2); for (int k = 0; k < 16; k++) s[104 + k] = (u8)rnd(); strcpy((char *)s + 120, "THUNDER");
    for (u32 g = 1; g < ng; g++) { memcpy(disk + (u64)g * bpg * 4096, s, 1024); w16(disk + (u64)g * bpg * 4096 + 90, g); }      // copies, for e2fsck
}
static struct sb *root; void ext2_seal(struct sb *);
static void power_on(void) {                                        // the kernel, from nothing
    u64 pages = tight ? 3072 + (u64)cfg_keep * 640 : 24576; g_npages = g_total_pages = g_free_pages = pages; h_map(PHYS_BASE, pages << 12, 0); g_pages = h_map(0x0F0000000000ull + slide, pages * sizeof(struct page), 0); for (u64 k = 0; k < pages; k++) g_pages[k].flags = PGF_FREE;
    memset(&main_co, 0, sizeof main_co); main_co.t.p = &main_co.p; main_co.at = FOREVER; strcpy(main_co.t.comm, "main"); main_co.t.state = T_RUN; cos[0] = &main_co; nco = 1; g_cpu[0].curt = &main_co.t;
    vfs_init(); if (cfg_kind == 3) { kb = 0; nusb = 0; undos = 0; plug(); for (u64 end = vnow + 200000000000ull; g_nbdev < 1 + cfg_keep;) { if (vnow > end) DIE("it never showed up\n"); sleep_for(1000000); } return; }
    u32 z = cfg_kind < 2 && cfg_4k ? 4096 : 512; dev = (blkdev_t){ .sectors = dsize / z, .sector_size = z, .is_ssd = !cfg_slow, .read = o_read, .write = o_write, .flush = o_flush }; strcpy(dev.name, (const char *[]){ "nvme0n1", "sda", "vda" }[cfg_kind]); g_blkfresh = 1;
    if (cfg_keep) { dev2 = dev; dev2.sectors = bsize / z; dev2.drv = &dev2; strcpy(dev2.name, (const char *[]){ "nvme1n1", "sdb", "vdb" }[cfg_kind]); g_blkfresh = 3; } kb = 0; stuck[0] = stuck[1] = 0; if (cfg_kind < 2) for (u64 k = 0; k < 1 + (u64)cfg_keep; k++) task_new_kernel(arm, (void *)k, "arm"); bd_scan();
}
static long mount(int how) {
    struct bdev *on = g_bdev[0]; if (cfg_keep) { int news; on = kb = keep_open(on, g_bdev[1], &news); if (IS_ERR(on)) return PTR_ERR(on); if (!keep_ready() && keep_okay(3, 0)) return -EIO; }
    root = ext2_mount(on->in, how); if (IS_ERR(root)) return PTR_ERR(root); g_root = root->root; g_sbs = root; root->nm = 1; sb_watch(root); if (cfg_max) { struct jnl *j = on->j; if (j) j->max = cfg_max; } return 0; }
// What the filesystem looks like to whoever mounts it, all of it in one piece
static void flatten(int again) {
    if (!cfg_keep) return; u64 nb = bsize >> 12; u8 *f = h_map(0, bsize, 0); for (u64 b = 0; b < nb; b++) { void *v = f + b * 4096; if (bd_rw(kb, b, &v, 1, 0)) DIE("can't read block %llu back\n", b); }
    if (again && !tight) { keep_stop(); int news; kb->keep = 0; struct bdev *k = keep_open(g_bdev[0], g_bdev[1], &news); if (broken) h_exit(0); if (IS_ERR(k)) DIE("won't open again: %ld\n", PTR_ERR(k)); if (news) DIE("a clean end, and it says %d\n", news); u8 t[4096]; void *v = t; for (u64 b = 0; b < nb; b++) { if (bd_rw(k, b, &v, 1, 0)) DIE("can't read block %llu the second time\n", b); if (memcmp(t, f + b * 4096, 4096)) DIE("block %llu is different the second time\n", b); } }
    disk = f;
}

// ---- files that can tell what they are. Every 512 bytes: whose they are, which ones, and how old
#define MARK 0x5EC7000000000000ull
static u64 mix(u64 a, u64 b, u64 c) { u64 x = a * 0x9E3779B97F4A7C15ull ^ b * 0xC2B2AE3D27D4EB4Full ^ c * 0x165667B19E3779F9ull; x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; return x ^ x >> 32; }
static void sector(u64 *w, u32 id, u32 ver, u64 s) { w[0] = MARK | id; w[1] = (u64)ver << 32 | s; for (int k = 2; k < 64; k++) w[k] = mix(id, (u64)ver << 32 | s, (u64)k); }
static long put(struct file *f, u32 id, u32 ver, u64 at, u64 n) {   // n bytes from at, all of version ver. Multiples of 8
    u64 a = at & ~511ull, z = (at + n + 511) & ~511ull; u8 *b = h_get(z - a); for (u64 s = a; s < z; s += 512) sector((u64 *)(b + s - a), id, ver, s / 512);
    struct iov v; struct uio u; uio_one(&u, &v, b + (at - a), n, one_in(3)); u64 pos = at; long r = f->op->write(f, &u, &pos); h_give(b); return r;
}
// ---- people using the disk. Everybody has a folder, and keeps a list of what should be in it
enum { FILE_ = 1, DIR_, LINK_ }; enum { GROWS, OVER, CUTS };        // what happens to a file: only longer, written over in place, or cut short now and then
#define NN 90
struct node { int ty, how, nl, live; u32 id, ver, safe; u64 size, want; }; struct name { int in, node; char n[84]; };      // node 0 is the folder itself
struct man { int w, op; struct node o[NN]; struct name e[NN]; int nn, ne; struct file *open[6]; int onode[6]; u32 *secv; };
static u32 ids; static int shared_dir, workers, opsn, crowded; static u64 written, nsyncs;
static u64 hs(const char *s) { u64 h = 1469598103934665603ull; while (*s) h = (h ^ (u8)*s++) * 1099511628211ull; return h; }
static u64 sum(struct man *m) {                                     // the whole tree in one number, whatever the order
    u64 t = 0; for (int k = 0; k < m->ne; k++) { u64 h = 0; int d = 0; for (int e = k; ; d++) { h = mix(h, hs(m->e[e].n), (u64)d + 1); int up = m->e[e].in, q = -1; if (!up) break; for (int j = 0; j < m->ne; j++) if (m->e[j].node == up) q = j; if (q < 0) DIE("the test lost a folder\n"); e = q; } struct node *o = &m->o[m->e[k].node]; t += mix(h, (u64)o->id << 8 | (u64)o->ty, (u64)o->nl); } return t;
}
static void path(struct man *m, int e, char *o) { if (m->e[e].in) { for (int j = 0; j < m->ne; j++) if (m->e[j].node == m->e[e].in) { path(m, j, o); break; } } else snprintf(o, 800, "/w%d", m->w); strcat(o, "/"); strcat(o, m->e[e].n); }
static void where(struct man *m, int dir, char *o) { if (!dir) { snprintf(o, 800, "/w%d", m->w); return; } for (int j = 0; j < m->ne; j++) if (m->e[j].node == dir) { path(m, j, o); return; } }
static int newnode(struct man *m, int ty) { for (int k = 1; k < NN; k++) if (!m->o[k].live) { m->o[k] = (struct node){ .ty = ty, .live = 1, .nl = ty == DIR_ ? 2 : 1, .id = ++ids }; return k; } return 0; }
static int addname(struct man *m, int in, int node, const char *n) { int k = m->ne++; m->e[k].in = in; m->e[k].node = node; strcpy(m->e[k].n, n); return k; }
static void cutname(struct man *m, int k) { m->e[k] = m->e[--m->ne]; }
static int isopen(struct man *m, int node) { for (int k = 0; k < 6; k++) if (m->open[k] && m->onode[k] == node) return 1; return 0; }
static void drop1(struct man *m, int node) { struct node *o = &m->o[node]; if (o->ty != DIR_ && --o->nl) return; o->nl = 0; if (!isopen(m, node)) o->live = 0; }
static int somedir(struct man *m) { int r = 0, n = 0; for (int k = 0; k < m->ne; k++) if (m->o[m->e[k].node].ty == DIR_ && !dice((u32)++n + 1)) r = m->e[k].node; return r; }
static int somename(struct man *m, int ty) { int r = -1, n = 0; for (int k = 0; k < m->ne; k++) if ((!ty || m->o[m->e[k].node].ty == ty) && !dice((u32)++n)) r = k; return r; }
static int kids(struct man *m, int node) { int n = 0; for (int k = 0; k < m->ne; k++) n += m->e[k].in == node; return n; }
static int below_(struct man *m, int d, int top) { while (d) { if (d == top) return 1; int up = 0; for (int j = 0; j < m->ne; j++) if (m->e[j].node == d) up = m->e[j].in; d = up; } return 0; }
static void freshname(struct man *m, int in, char *n) { static u32 c; do { snprintf(n, 84, "%c%u%s", 'a' + dice(26), c++ % 997, one_in(6) ? "_a_rather_long_name_to_fill_the_folder_with_something_for_a_change" : ""); int hit = 0; for (int k = 0; k < m->ne; k++) hit |= m->e[k].in == in && !strcmp(m->e[k].n, n); if (!hit) return; } while (1); }
#define TRY(what, r) do { long _r = (r); if (_r < 0 && !(broken && (_r == -EIO || _r == -EROFS)) && _r != -ENOSPC) DIE("worker %d op %d: %s said %ld\n", m->w, m->op, what, _r); if (_r < 0) return _r; } while (0)
static struct file *open_(const char *p, u32 fl) { return file_open(0, p, fl, 0666); }
static void safe(struct man *m) { say_(SAFE, (u32)m->w, (u32)m->op, 0, 0, 0); nsyncs++; }
static void kind(struct node *o, int how) { o->how = how; say_(KIND, o->id, (u32)how, 0, 0, 0); }
static void sized(struct man *m, struct node *o) { (void)m; say_(o->how == OVER ? VERS : SIZE, o->id, o->how == OVER ? o->ver : 0, 0, o->size, 0); }
static long act(struct man *m) {
    char p[900] = "", q[900] = "", n[84]; int k = (int)dice(100);
    if (k < 26 || !m->ne) {                                         // something new
        if (m->ne > NN - 8) goto less; int d = somedir(m), ty = one_in(6) ? DIR_ : one_in(9) ? LINK_ : FILE_, x = newnode(m, ty); if (!x) goto less; struct node *o = &m->o[x]; freshname(m, d, n); where(m, d, p); strcat(p, "/"); strcat(p, n); cur->p->euid = o->id;
        if (ty == DIR_) { long r = vfs_mknod(0, p, S_IFDIR | 0777, 0, 0); if (r) o->live = 0; TRY("mkdir", r); m->o[d].nl++; addname(m, d, x, n); return 1; }
        if (ty == LINK_) { char t[300]; int big = one_in(2), l = snprintf(t, 300, "%sto/%u/", big && one_in(2) ? "\xC0\x3B\x39\x98" : "", o->id); int full_ = big ? 64 + (int)dice(120) : (int)dice(40); while (l < full_) t[l++] = 'x'; t[l] = 0; long r = vfs_mknod(0, p, S_IFLNK | 0777, 0, t); if (r) o->live = 0; TRY("symlink", r); addname(m, d, x, n); return 1; }
        kind(o, one_in(5) ? OVER : one_in(3) ? CUTS : GROWS); struct file *f = open_(p, O_CREAT | O_EXCL | O_RDWR); if (IS_ERR(f)) { o->live = 0; TRY("create", PTR_ERR(f)); } addname(m, d, x, n); say_(OP, (u32)m->w, (u32)m->op, sh->nev, sum(m), 0); m->op++;
        u64 z = (o->how == OVER ? 512 * (1 + dice(40)) : one_in(12) ? 8 * dice(200000) : one_in(3) ? 0 : 8 * dice(3000)); if (z) { long r = put(f, o->id, 0, 0, z); if (r > 0) o->size = (u64)r; written += o->size; if (r < 0 && r != -ENOSPC && !broken) DIE("write said %ld\n", r); }
        if (o->how == OVER && o->size == z) { if (!vfs_fsync(f->i, 0)) { safe(m); sized(m, o); } }
        int s = (int)dice(6); if (one_in(3) && !m->open[s]) { m->open[s] = f; m->onode[s] = x; } else file_put(f); return 0;
    }
    if (k < 46) {                                                   // write to one we have, open or not
        struct file *f; int x; int s = (int)dice(6); if (m->open[s] && one_in(2)) { f = m->open[s]; x = m->onode[s]; file_get(f); } else { int e = somename(m, FILE_); if (e < 0) return 0; path(m, e, p); x = m->e[e].node; f = open_(p, O_RDWR | (one_in(12) ? 010000 : 0)); if (IS_ERR(f)) TRY("open", PTR_ERR(f)); }
        struct node *o = &m->o[x]; long r = 0; if (o->how == OVER) { if (o->size) { o->ver++; u64 a = dice((u32)(o->size / 512)), c = 1 + dice((u32)(o->size / 512 - a)); r = put(f, o->id, o->ver, a * 512, c * 512); if (r > 0) say_(OVERW, o->id, o->ver, 0, a, (u64)r / 512); if (r != (long)c * 512 && !broken) DIE("an overwrite of %llu came up short: %ld\n", c * 512, r); } }
        else if (o->how == CUTS && one_in(3)) { u64 z = o->size ? 8 * dice((u32)(o->size / 8 + 1)) : 0; r = vfs_trunc(f->i, z); if (!r) o->size = z; }
        else { u64 z = one_in(10) ? 8 * dice(100000) : 8 * (1 + dice(1500)); r = put(f, o->id, 0, o->size, z); if (r > 0) { o->size += (u64)r; written += (u64)r; } }
        if (r >= 0 && f->flags & 010000 && !broken) sized(m, o); if (r >= 0 && one_in(5)) { int lazy = one_in(2); long e = vfs_fsync(f->i, lazy); if (!e) { if (!lazy) safe(m); sized(m, o); } else if (!broken && e != -ENOSPC) DIE("fsync said %ld\n", e); }
        file_put(f); if (r < 0 && r != -ENOSPC && !broken) DIE("worker %d op %d: write or truncate said %ld\n", m->w, m->op, r); return 0;
    }
    if (k < 60) {                                                   // move
        int e = somename(m, 0), d = somedir(m); if (e < 0) return 0; int x = m->e[e].node; path(m, e, p); int e2 = one_in(3) ? somename(m, m->o[x].ty) : -1; if (e2 == e) return 0; if (e2 >= 0) { if (m->e[e2].node == x || (m->o[x].ty == DIR_ && (kids(m, m->e[e2].node) || below_(m, m->e[e2].in, x))) || below_(m, m->e[e].in, m->e[e2].node)) return 0; d = m->e[e2].in; strcpy(n, m->e[e2].n); } else { if (m->o[x].ty == DIR_ && below_(m, d, x)) return 0; freshname(m, d, n); }
        where(m, d, q); strcat(q, "/"); strcat(q, n); TRY("rename", mv(p, q)); int od = m->e[e].in; if (m->o[x].ty == DIR_ && od != d) { m->o[od].nl--; m->o[d].nl++; } m->e[e].in = d; strcpy(m->e[e].n, n); if (e2 >= 0) { int v = m->e[e2].node; if (m->o[v].ty == DIR_) m->o[d].nl--; cutname(m, e2); drop1(m, v); } return 1;
    }
    if (k < 66) { int e = somename(m, FILE_), d = somedir(m); if (e < 0 || m->ne > NN - 4) return 0; path(m, e, p); freshname(m, d, n); where(m, d, q); strcat(q, "/"); strcat(q, n); TRY("link", ln(p, 0, q)); m->o[m->e[e].node].nl++; addname(m, d, m->e[e].node, n); return 1; }
    if (k < 80) {
less:;  int e = somename(m, 0); if (e < 0) return 0; int x = m->e[e].node; if (m->o[x].ty == DIR_ && kids(m, x)) { path(m, e, p); long r = rm(p, 1); if (r != -ENOTEMPTY && !broken) DIE("removed a folder with something in it: %ld\n", r); return 0; }
        path(m, e, p); int d = m->e[e].in; TRY("remove", rm(p, m->o[x].ty == DIR_)); if (m->o[x].ty == DIR_) m->o[d].nl--; cutname(m, e); drop1(m, x); return 1;
    }
    if (k < 86) { int s = (int)dice(6); if (!m->open[s]) return 0; int x = m->onode[s]; struct file *f = m->open[s]; if (!m->o[x].nl && one_in(3) && m->ne < NN - 4) { int d = somedir(m); freshname(m, d, n); where(m, d, q); strcat(q, "/"); strcat(q, n); TRY("link back", ln(0, f->d, q)); m->o[x].nl = 1; addname(m, d, x, n); return 1; } m->open[s] = 0; file_put(f); if (!m->o[x].nl && !isopen(m, x)) m->o[x].live = 0; return 0; }
    if (k < 90) {                                                   // the way programs save: a new file, then over the old one
        int e = somename(m, FILE_); if (e < 0) return 0; int v = m->e[e].node, x = newnode(m, FILE_), d = m->e[e].in; if (!x) return 0; struct node *o = &m->o[x]; freshname(m, d, n); where(m, d, p); strcpy(q, p); strcat(p, "/"); strcat(p, n); u64 tmp = hs(n); cur->p->euid = o->id; kind(o, GROWS); struct file *f = open_(p, O_CREAT | O_EXCL | O_RDWR); if (IS_ERR(f)) { o->live = 0; TRY("create", PTR_ERR(f)); }
        int en = addname(m, d, x, n); say_(OP, (u32)m->w, (u32)m->op, sh->nev, sum(m), 0); m->op++; u64 z = 8 * (1 + dice(6000)); long r = put(f, o->id, 0, 0, z); if (r > 0) o->size = (u64)r; if (one_in(3) && !vfs_fsync(f->i, 0)) { safe(m); sized(m, o); } file_put(f); if (r != (long)z) return 0;
        strcat(q, "/"); strcat(q, m->e[e].n); TRY("save", mv(p, q)); say_(SIZE, o->id, 1, 0, z, tmp); strcpy(n, m->e[e].n); cutname(m, en); for (e = 0; !(m->e[e].in == d && !strcmp(m->e[e].n, n)); e++) {} m->e[e].node = x; drop1(m, v); return 1;
    }
    if (k < 93) {                                                   // a file with no name, that may get one
        struct dentry *dd; int d = somedir(m), x = newnode(m, FILE_); if (!x) return 0; where(m, d, p); dd = path_walk(0, p, 0, 0); if (IS_ERR(dd)) { m->o[x].live = 0; TRY("walk", PTR_ERR(dd)); } struct inode *ti = 0; cur->p->euid = m->o[x].id; kind(&m->o[x], GROWS); long r = dd->i->op->create(dd->i, 0, S_IFREG | 0600, 0, 0, &ti); if (r) { d_put(dd); m->o[x].live = 0; TRY("tmpfile", r); }
        struct dentry *nd = d_attach(0, "/tmp/#", ti); nd->sb = dd->sb; inode_get(ti); struct file *f = file_new(ti, nd, &reg_fops, O_RDWR); d_put(dd); m->o[x].nl = 0; u64 z = 8 * dice(3000); if (z) { r = put(f, m->o[x].id, 0, 0, z); if (r > 0) m->o[x].size = (u64)r; }
        if (one_in(2) && m->ne < NN - 4) { freshname(m, d, n); strcat(p, "/"); strcat(p, n); r = ln(0, nd, p); if (!r) { m->o[x].nl = 1; addname(m, d, x, n); file_put(f); return 1; } } file_put(f); m->o[x].live = 0; return 0;
    }
    if (k < 95) {                                                   // a big one with holes, for the maps
        int d = somedir(m), x = newnode(m, FILE_); if (!x || m->ne > NN - 4) { if (x) m->o[x].live = 0; return 0; } struct node *o = &m->o[x]; kind(o, CUTS); freshname(m, d, n); where(m, d, p); strcat(p, "/"); strcat(p, n); cur->p->euid = o->id; struct file *f = open_(p, O_CREAT | O_EXCL | O_RDWR); if (IS_ERR(f)) { o->live = 0; TRY("create", PTR_ERR(f)); } addname(m, d, x, n); say_(OP, (u32)m->w, (u32)m->op, sh->nev, sum(m), 0); m->op++;
        u64 at = 0; for (int i = 0; i < 40; i++) { at += (u64)(1 + dice(2000)) << 12; if (one_in(20)) at += 5ull << 30; long r = put(f, o->id, 0, at, 4096); if (r < 0) break; o->size = at + (u64)r; } if (one_in(2)) { vfs_fsync(f->i, 0); u64 z = (o->size >> 1) & ~7ull; if (!vfs_trunc(f->i, z)) o->size = z; } file_put(f); return 0;
    }
    if (k < 97) { u64 was = sh->nsay; (void)was; vfs_sync(); if (!broken) safe(m); return 0; }
    if (k < 98) { sleep_for(1000000000ull * (1 + dice(9))); return 0; }
    if (shared_dir) for (int i = 0; i < 6; i++) {                   // everybody at once in the same folder. Who wins is anyone's guess
        char a[40], b[40]; snprintf(a, 40, "/all/%u", dice(7)); snprintf(b, 40, "/all/%u", dice(7)); cur->p->euid = 1; long r = 0; switch (dice(7)) { case 0: { struct file *f = open_(a, O_CREAT | O_RDWR | (one_in(4) ? O_TRUNC : 0)); if (IS_ERR(f)) r = PTR_ERR(f); else file_put(f); break; } case 1: r = rm(a, 0); break; case 2: r = rm(a, 1); break; case 3: r = vfs_mknod(0, a, S_IFDIR | 0777, 0, 0); break; case 4: r = ln(a, 0, b); break; case 5: strcat(b, "/x"); r = mv(a, b); break; default: r = mv(a, b); }
        if (r < 0 && r != -ENOENT && r != -EEXIST && r != -EISDIR && r != -ENOTDIR && r != -ENOTEMPTY && r != -EINVAL && r != -EPERM && r != -ELOOP && r != -ENOSPC && !broken) DIE("in /all: %ld\n", r);
    }
    return 0;
}
static void worker(void *a) {
    struct man *m = a; for (int i = 0; i < opsn && !full && !broken; i++) { u64 from = sh->nev; cur->p->euid = 0; long r = act(m); if (broken) { u64 k = sh->nsay; say_(TORN, 0, 0, 0, 0, 0); if (sh->nsay > k) sh->say[k].at = from; break; } say_(OP, (u32)m->w, (u32)m->op, from, sum(m), 0); (void)r; m->op++; if (one_in(4)) yield(); }
    for (int k = 0; k < 6; k++) if (m->open[k]) { int x = m->onode[k]; struct file *f = m->open[k]; m->open[k] = 0; file_put(f); if (!m->o[x].nl && !isopen(m, x)) m->o[x].live = 0; } }

// ---- was it worth it?
struct back { struct man *m; u64 t; int deep; u64 up; int bad; };
struct ent { struct back *b; u64 h[40]; int n; };
static u64 thash(u64 *h, int n) { u64 t = 0; for (int k = n - 1, d = 0; k >= 0; k--, d++) t = mix(t, h[k], (u64)d + 1); return t; }
static u64 *finfo, *fname; static u32 nfinfo; static char why[600];
static int contents(u32 ino, u32 id, u64 h) {                              // is it what it says it is, as far as it goes
    const u8 *r = look_ino(ino); u64 sz = look_size(r); u64 want[64];
    for (u64 s = 0; s * 512 < sz; s++) {
        u32 b = look_map(r, s / 8); const u64 *w = b ? (const u64 *)(disk + (u64)b * 4096 + s % 8 * 512) : 0; u64 n = MIN(sz - s * 512, 512ull) / 8; int z = 1; if (w) for (u64 k = 0; k < n; k++) z &= !w[k]; if (z) { if (finfo[id * 4] != CUTS + 1) { snprintf(why, 600, "file %u (inode %u): nothing at %llu of %llu", id, ino, s * 512, sz); return 1; } if (!w) s |= 7; continue; }
        u32 ver = n > 1 ? (u32)(w[1] >> 32) : 0; sector(want, id, ver, s); for (u64 k = 0; k < n; k++) if (w[k] != want[k] && (w[k] || finfo[id * 4] != CUTS + 1)) { snprintf(why, 600, "file %u (inode %u): the wrong thing at %llu of %llu, %llx", id, ino, s * 512 + k * 8, sz, w[k]); return 1; }
        u32 least = 0; if (finfo[id * 4 + 2]) for (u64 k = 0; k < sh->nsay; k++) { struct say *q = &sh->say[k]; if (q->kind == OVERW && q->w == id && q->op < finfo[id * 4 + 2] && s >= q->a && s < q->a + q->b) least = q->op; }
        if (ver < least) { snprintf(why, 600, "file %u: version %u at %llu, and %u had been saved", id, ver, s * 512, least); return 1; }
    }
    if (finfo[id * 4] == GROWS + 1 && sz < finfo[id * 4 + 1]) { snprintf(why, 600, "file %u: %llu bytes, and %llu had been saved", id, sz, finfo[id * 4 + 1]); return 1; }
    if (sz < finfo[id * 4 + 3] && h != fname[id]) { snprintf(why, 600, "file %u was saved over another with %llu bytes, and has %llu", id, finfo[id * 4 + 3], sz); return 1; }
    return 0;
}
static int gather(void *a, const char *n, int nl, u32 ino, u32 ty) {
    struct ent *e = a; struct back *b = e->b; if (n[0] == '.' && (nl == 1 || (nl == 2 && n[1] == '.'))) return 0; const u8 *r = look_ino(ino); u32 m = *(u16 *)r, id = *(u16 *)(r + 2) | (u32)*(u16 *)(r + 120) << 16; e->h[e->n] = hs(n);
    int t = S_ISDIR(m) ? DIR_ : S_ISLNK(m) ? LINK_ : FILE_; b->t += mix(thash(e->h, e->n + 1), (u64)id << 8 | (u64)t, *(u16 *)(r + 26)); (void)ty;
    if (t == FILE_ && id < nfinfo && !b->bad) b->bad = contents(ino, id, e->h[e->n]); if (t == LINK_) { char w[40]; snprintf(w, 40, "to/%u/", id); u64 sz = look_size(r); const char *s = sz < 60 ? (const char *)r + 40 : (const char *)disk + (u64)*(u32 *)(r + 40) * 4096; if (*(u32 *)s == 0x98393BC0u) s += 4, sz -= 4; if (memcmp(s, w, strlen(w)) || (sz > 40 && s[sz - 1] != 'x')) { snprintf(why, 600, "link %u points somewhere else", id); b->bad = 1; } }
    if (t == DIR_ && e->n < 38) { e->n++; look_dir(ino, gather, e); e->n--; } return 0;
}
static u32 child_of(u32 d, const char *n); struct fnd { const char *n; u32 r; }; static int fnd1(void *a, const char *n, int nl, u32 ino, u32 ty) { struct fnd *f = a; (void)nl; (void)ty; if (strcmp(n, f->n)) return 0; f->r = ino; return 1; } static u32 child_of(u32 d, const char *n) { struct fnd f = { n, 0 }; look_dir(d, fnd1, &f); return f.r; }
static int judge(u64 c, char *o) {                                  // 0 if everything that was promised by event c is there
    finfo = h_get((u64)(nfinfo = 1000000) * 32); memset(finfo, 0, (u64)nfinfo * 32); fname = h_get(nfinfo * 8ull); memset(fname, 0, nfinfo * 8ull); int nw = 0, torn_ = 0; u32 safe_[16] = { 0 };
    // which kind each file is comes from the run itself
    for (u64 k = 0; k < sh->nsay; k++) { struct say *s = &sh->say[k]; if (s->kind == KIND) finfo[s->w * 4] = s->op + 1ull; }
    for (u64 k = 0; k < sh->nsay; k++) { struct say *s = &sh->say[k]; if (s->kind == OP) { nw = MAX(nw, (int)s->w + 1); continue; } if (s->kind == SIZE && s->op && s->from == 0) { finfo[s->w * 4 + 3] = s->a; fname[s->w] = s->b; } if (s->at > c) continue; torn_ |= s->kind == TORN; if (s->kind == SAFE) safe_[s->w] = s->op; if (s->kind == SIZE && !s->op && finfo[s->w * 4] != CUTS + 1) finfo[s->w * 4 + 1] = s->a; if (s->kind == VERS) finfo[s->w * 4 + 2] = s->op + 1ull; }
    for (int w = 0; w < nw; w++) {
        char nm[8]; snprintf(nm, 8, "w%d", w); u32 d = child_of(2, nm); if (!d) { snprintf(o, 600, "/w%d is gone", w); return 1; } struct back b = { 0 }; struct ent e = { .b = &b }; look_dir(d, gather, &e); if (b.bad) { snprintf(o, 700, "/w%d: %s", w, why); return 1; }
        int ok = 0, lo = -1, hi = -1; for (u64 k = 0; k < sh->nsay; k++) { struct say *s = &sh->say[k]; if (s->kind != OP || s->w != (u32)w || s->op + 1 < safe_[w]) continue; if (s->from > c) break; if (lo < 0) lo = (int)s->op; hi = (int)s->op; if (s->a == b.t) ok = 1; }
        if (!ok && !torn_ && !(safe_[w] == 0 && b.t == 0)) { snprintf(o, 700, "/w%d isn't what it was at any time between op %d and %d", w, lo, hi); return 1; }
    }
    return 0;
}

// ---- runs
struct plan { u64 seed; int cuts, one; }; static u64 sealed_at;
static void setup(u64 seed) {
    sow(seed, 0); cfg_j = one_in(8) ? 0 : 1024 + dice(900); cfg_log = one_in(3) ? cfg_j : 260 + dice(500); blocks = 12288 + dice(3) * 2048; dsize = blocks << 12; tight = one_in(3); cfg_max = cfg_j && one_in(3) ? 6 + dice(30) : 0; workers = 1 + (int)dice(5); shared_dir = one_in(2); crowded = one_in(4); opsn = 40 + (int)dice(one_in(6) ? 1500 : 260); cfg_isz = one_in(5) ? 128 : 256; which_disk(); disk = h_map(0, dsize, 0); mkfs();
    if (cfg_keep) { basei = disk; bsize = dsize; dsize = (u64)(1024 + 256 * (blocks / 200 + 26 + dice(40))) << 12; disk = h_map(0, dsize, 0); }
}
static void folders(void) { for (int w = 0; w < workers; w++) { char p[16]; snprintf(p, 16, "/w%d", w); long r = vfs_mknod(0, p, S_IFDIR | 0777, 0, 0); if (broken) h_exit(0); if (r) DIE("mkdir %s: %ld\n", p, r); } if (vfs_mknod(0, "/all", S_IFDIR | 0777, 0, 0) && !broken) DIE("mkdir /all\n"); vfs_sync();
    if (crowded) { struct file *f = open_("/fill", O_CREAT | O_RDWR); u64 st[16] = { 0 }, at = 0; root->statfs(root, st); u64 z = st[3] - 300 - dice(1500); while (at < z << 12) { long r = put(f, 2, 0, at, MIN((z << 12) - at, 1ull << 20)); if (broken) h_exit(0); if (r <= 0) DIE("can't fill the disk: %ld\n", r); at += (u64)r; } file_put(f); vfs_sync(); } }      // hardly any room left

static void stuck_(void) { if (broken && noted) h_exit(0); who_waits(); DIE("nothing has happened for half an hour\n"); }
static void till_done(void) { while (alive()) sleep_for(1000000); }
static void finish(void) { till_done(); vfs_sync(); logging = 0; sb_leave(root); ext2_seal(root); }
static u64 leaks0;
static void first_life(int brk) {                                   // the run that gets written down
    power_on(); long r = cfg_keep ? keep_make(g_bdev[0], g_bdev[1]) : 0; if (broken) h_exit(0); if (r) DIE("no log on a fresh stick: %ld\n", r); r = mount(0); if (broken) h_exit(0); if (r) DIE("a fresh disk won't mount: %ld\n", r); if (cfg_j && !(cfg_keep ? kb : g_bdev[0])->j) DIE("no journal\n"); folders(); if (broken) h_exit(0); memcpy(sh->data, disk, dsize); sh->ndata = dsize; sh->nev = sh->nsay = 0; logging = 1; (void)leaks0;
    if (brk) breaks = 50 + dice(3000);
    static struct man men[16]; for (int w = 0; w < workers; w++) { men[w].w = w; men[w].o[0] = (struct node){ .ty = DIR_, .live = 1, .nl = 2 }; char n[8]; snprintf(n, 8, "w%d", w); person(worker, &men[w], n); }
    ids = 100; finish(); if (broken) { h_exit(0); }
    if (loud && cfg_keep) keep_tell(kb); flatten(one_in(2)); char o[4100]; int e = look(disk, blocks, o, 0); if (e) DIE("after a clean end:\n%s", o);
    if (heap > (4ull << 20)) P("  %llu KB of memory never came back\n", heap >> 10);
    if (loud) P("  %llu events, %llu KB, deepest stack %llu\n", sh->nev, sh->ndata >> 10, deepest); if (deepest > 14000) P("  a stack %llu deep\n", deepest); h_exit(full ? 3 : 0);
}
static void apply(u64 k, int how) { struct ev *e = &sh->ev[k]; if (!e->wr) return; if (how == 2) { u64 keep = rnd(); for (u32 s = 0; s < e->n; s++) if (keep >> (s & 63) & 1) memcpy(disk + (e->lba + s) * 512, sh->data + e->off + s * 512ull, 512); } else memcpy(disk + e->lba * 512, sh->data + e->off, e->n * 512ull); }
static void strike(u64 up, u64 c, int mood) {                        // some made it, some only half, and some not at all. The same goes for what was still on its way
    for (u64 k = up; k < c; k++) { int how = mood == 0 ? 0 : mood == 1 ? 1 : (int)dice(3); if (how) apply(k, how); }
    for (u64 k = c; k < MIN(c + 400, sh->nev); k++) if (sh->ev[k].wr && sh->ev[k].upto <= c) { int how = mood == 0 ? one_in(8) ? 1 : 0 : (int)dice(3); if (how) apply(k, how); }
}
static void second_life(u64 seed, u64 c, int save) {                 // after the cut
    h_quick(120); sow(seed, c + 1); u64 up = 0; for (u64 k = 0; k < c; k++) if (!sh->ev[k].wr) up = sh->ev[k].upto; int mood = (int)dice(4);
    strike(up, c, mood);
    if (loud) for (u64 k = up > 12 ? up - 12 : 0; k < MIN(c + 3, sh->nev); k++) { struct ev *e = &sh->ev[k]; if (e->wr) P("  %s%llu: block %llu, %u sectors\n", k == c ? "CUT " : "", k, e->lba / 8, e->n); else P("  %s%llu: flush, up to %llu\n", k == c ? "CUT " : "", k, e->upto); }
    if (save) { char p[80]; snprintf(p, 80, "build/cut/s%llu-c%llu.img", seed, c); h_save(p, disk, dsize); P("  saved %s\n", p); }
    char o[4100], w[800]; tight = 0; cfg_max = 0;
    if (one_in(6)) {                                                 // and again, while it's picking up the pieces
        struct shared *was = sh; sh = h_map(0, sizeof *sh + DATA, 1); u8 *before_ = h_get(dsize); memcpy(before_, disk, dsize); int pid = h_fork(), st; if (!pid) { power_on(); logging = 1; if (mount(2) && !broken) h_exit(4); logging = 0; h_exit(0); } h_wait(&st); if (st) { P("  the second start failed (%d)\n", st); h_exit(4); }
        u64 c2 = dice((u32)sh->nev + 1), up2 = 0; for (u64 k = 0; k < c2; k++) if (!sh->ev[k].wr) up2 = sh->ev[k].upto; for (u64 k = 0; k < up2; k++) apply(k, 1); strike(up2, c2, 2); sh = was; h_give(before_);
    }
    power_on(); long r = mount(2); if (broken) h_exit(0); if (r) DIE("won't mount: %ld\n", r); if (root->ro) DIE("mounted, but only to read\n");
    if (one_in(4)) { struct man *m = h_get(sizeof *m); memset(m, 0, sizeof *m); (void)m; ids = 2000000; for (int i = 0; i < 20; i++) { char p[40]; snprintf(p, 40, "/all/new%d", i); struct file *f = open_(p, O_CREAT | O_RDWR); if (broken) h_exit(0); if (IS_ERR(f)) DIE("can't make a file afterwards: %ld\n", PTR_ERR(f)); put(f, 2000000 + (u32)i, 0, 0, 8 * dice(3000)); file_put(f); } vfs_sync(); }
    finish(); if (broken) h_exit(0); flatten(one_in(3)); if (save) { char p[80]; snprintf(p, 80, "build/cut/s%llu-c%llu.after.img", seed, c); h_save(p, disk, cfg_keep ? bsize : dsize); } int e = look(disk, blocks, o, 0); if (e) DIE("%s", o); if (judge(c, w)) DIE("%s\n", w); h_exit(0);
}
static int run(u64 seed, int cuts, long one, int brk, int save) {
    setup(seed); int st, pid = h_fork(); if (!pid) { h_quick(patience); first_life(brk); } h_wait(&st); if (st && st != 3) { P("seed %llu: failed (%d)\n", seed, st); return 1; }
    if (!cfg_j || !sh->nev) return 0; memcpy(disk, sh->data, dsize); int bad = 0; u64 at = 0, n = sh->nev; if (loud) P("seed %llu: %llu blocks, journal %u, max %u, %d people, %llu events, disk %d (%d at once, %d pages, mute %d, fits %d, slow %d)\n", seed, blocks, cfg_log, cfg_max, workers, n, cfg_kind, cfg_deep, cfg_most, cfg_mute, cfg_fits, cfg_slow);
    for (int i = 0; i < cuts || one >= 0; i++) {
        u64 c = one >= 0 ? (u64)one : n * (u64)i / (u64)cuts + (sow(seed ^ 0xC075, (u64)i), dice((u32)(n / (u64)cuts) + 1)); if (c > n) c = n; u64 up = at; for (u64 k = at; k < c; k++) if (!sh->ev[k].wr) up = sh->ev[k].upto; for (; at < up; at++) apply(at, 1);
        pid = h_fork(); if (!pid) second_life(seed, c, save); h_wait(&st); if (st) { P("seed %llu, cut %llu of %llu: %s (%d)\n", seed, c, n, st == 1014 ? "it never came back" : "broken", st); if (++bad > 3) break; } if (one >= 0) break;
    }
    return bad;
}
// ---- the log on its own: one stick that dies again and again. Every block can tell who it is and how old. After each cut everything has to be the way it was
// at one single moment, somewhere between the last promise and the cut
#define SLOTS 3000
#define CREW 3
struct step { u32 s, ver; u64 ev; }; static struct lives { u32 now[SLOTS], start[SLOTS], ver, nst[CREW], sure[CREW], hi[CREW]; u64 moved, marks, notes, newsys; int clean; struct step st[CREW][60000]; } *lv; static u32 stride; static int crewops;
static u64 slot_at(u32 s, int *d) { u32 g = s / 50; *d = g & 1; return (u64)(g / 2) * stride + s % 50; }
static int inbase(u32 s) { int d; u64 b = slot_at(s, &d); return !d && b < bsize / 4096; }
static u32 plain(u32 s) { int d; u64 b = slot_at(s, &d); if (!inbase(s)) return 1; u64 *p = (u64 *)(basei + b * 4096); return *p ? 0 : 1; }     // 0: as it came, 1: zeros
static void basic(u32 gen) { for (u64 b = 0; b < bsize / 4096; b++) { u64 *p = (u64 *)(basei + b * 4096); for (int k = 0; k < 512; k++) p[k] = b > 2 && b % 7 == 3 ? 0 : mix(b, gen, (u64)k) | 1; } }
static void block_of(u8 *o, u32 s, u32 ver) { for (u64 k = 0; k < 8; k++) if (ver > 1) sector((u64 *)(o + k * 512), s, ver, k); else memset(o + k * 512, 0, 512); if (!ver) { int d; u64 b = slot_at(s, &d); memcpy(o, basei + b * 4096, 4096); } }
static u32 read_slot(u32 s) { u8 *b = h_get(8192), *w = b + 4096; int d; u64 at = slot_at(s, &d); void *v = b; long r = bd_rw(kd[d], at, &v, 1, 0); if (r) DIE("slot %u can't be read: %ld\n", s, r);
    u64 *q = (u64 *)b; u32 ver = !*q ? 1 : (*q & 0xFFFF000000000000ull) == MARK && (u32)*q == s ? (u32)(q[1] >> 32) : 0; block_of(w, s, ver); if (memcmp(b, w, 4096)) DIE("slot %u (keep%d block %llu) isn't itself: %llx %llx\n", s, d, at, q[0], q[1]); h_give(b); return ver; }
static void crewman(void *a) {
    int me = (int)(u64)a; u8 *b[40]; void *v[40]; for (int i = 0; i < 40; i++) v[i] = b[i] = h_get(4096);
    for (int op = 0; op < crewops && !broken && !full; op++) {
        u32 g = dice(SLOTS / 50 / CREW) * CREW + (u32)me, s = g * 50 + dice(50), n = MIN(1 + (one_in(3) ? dice(40) : dice(4)), 50 - s % 50), k = dice(20), d_; int d; u64 at = slot_at(s, &d); n = MIN(n, 40u); (void)d_;
        if (g * 50 >= SLOTS) continue;
        if (k < 11 && (keep_left(kd[0]) < 400 || one_in(12))) k = one_in(2) ? 11 : 12;
        if (k < 13 && lv->nst[me] + n < 60000) {                    // write, or write nothing but zeros, or say it's not needed
            for (u32 i = 0; i < n; i++) { u32 ver = k < 11 && !one_in(15) ? ++lv->ver : 1; if (ver == 1 || k >= 11) ver = 1; block_of(b[i], s + i, ver); lv->st[me][lv->nst[me]++] = (struct step){ s + i, ver, sh->nev }; lv->now[s + i] = ver; }
            if (k == 12) keep_drop(kd[d], at, n); else { long r = bd_rw(kd[d], at, v, (int)n, 1); if (r && !broken) DIE("a write said %ld\n", r); }
        } else if (k < 15) { u32 was[CREW]; for (int w = 0; w < CREW; w++) was[w] = w == me ? lv->nst[w] : lv->sure[w]; long r = bd_barrier(kd[d]); if (r && !broken) DIE("a barrier said %ld\n", r); if (!r) say_(SAFE, (u32)me, was[me], 0, 0, 0); }
        else if (k < 18) { for (u32 i = 0; i < n; i++) { u32 got = read_slot(s + i); if (got != lv->now[s + i] && !(got + lv->now[s + i] == 1 && plain(s + i) == 1)) DIE("slot %u is %u, and %u had been written\n", s + i, got, lv->now[s + i]); } }
        else if (k == 18) yield(); else sleep_for(1000000ull * (1 + dice(one_in(6) ? 30000 : 300)));
    }
    for (int i = 0; i < 40; i++) h_give(b[i]);
}
static void look_back(int news, int fresh_) {                       // which moment is this?
    static u32 is[SLOTS]; for (u32 s = 0; s < SLOTS; s++) is[s] = read_slot(s);
    for (int w = 0; w < CREW; w++) {
        static u32 m[SLOTS], near[SLOTS]; u32 off = 0, at = 0, ok = 0, least = ~0u, when = 0; for (u32 s = (u32)w * 50; s < SLOTS; s++) { if (s / 50 % CREW != (u32)w) continue; int d; slot_at(s, &d); m[s] = lv->start[s]; if (fresh_ && !d) { m[s] = plain(s); if (is[s] != m[s]) DIE("slot %u is still %u, with a new system\n", s, is[s]); continue; } off += m[s] != is[s]; }
        for (;; at++) {
            if (at >= lv->sure[w] && !off) { ok = 1; break; } if (at >= lv->sure[w] && off < least) least = off, when = at, memcpy(near, m, sizeof m); if (at >= lv->hi[w]) break; struct step *t = &lv->st[w][at]; int d; slot_at(t->s, &d); if (fresh_ && !d) continue;
            off -= m[t->s] != is[t->s]; m[t->s] = t->ver; off += m[t->s] != is[t->s];
        }
        if (!ok) { int said = 0; for (u32 s = 0; s < SLOTS && said < 12; s++) if (s / 50 % CREW == (u32)w && near[s] != is[s]) { said++; u32 last = 0, k_ = 0; for (u32 k = 0; k < lv->nst[w]; k++) if (lv->st[w][k].s == s && lv->st[w][k].ver == is[s]) last = k + 1, k_ = (u32)lv->st[w][k].ev; P("  slot %u is %u (step %u, event %u), and at step %u, the best fit with %u wrong, it was %u\n", s, is[s], last, k_, when, least, near[s]); } if (loud) for (u32 k = lv->sure[w] > 6 ? lv->sure[w] - 6 : 0; k < MIN(lv->hi[w] + 4, lv->nst[w]); k++) { struct step *t = &lv->st[w][k]; P("    %u: slot %u became %u at event %llu%s\n", k, t->s, t->ver, t->ev, is[t->s] == t->ver ? ", yes" : ""); } DIE("nobody remembers a moment like this (crew %d, between %u and %u of %u)\n", w, lv->sure[w], lv->hi[w], lv->nst[w]); }
        lv->nst[w] = lv->sure[w] = lv->hi[w] = 0;
    }
    memcpy(lv->now, is, sizeof is); memcpy(lv->start, is, sizeof is); if (lv->clean && news & 1) DIE("a clean end, and it says the power went\n");
}
static int lives(u64 seed, int many) {
    sow(seed, 77); lv = h_map(0, sizeof *lv, 1); cfg_keep = 1; tight = 0; bsize = 8ull << 20; basei = h_map(0, bsize, 1); dsize = (32ull << 20) + ((u64)dice(one_in(2) ? 4 : 60) << 20); disk = h_map(0, dsize, 1); u8 *was = h_map(0, dsize, 0); basic(0); lv->ver = 2; stride = 60 + dice(150); which_disk();
    u32 gen = 0; for (u32 s = 0; s < SLOTS; s++) lv->now[s] = lv->start[s] = plain(s); int fresh_ = 1, seen = 0;        // seen: a start got through with it, so it may have been written down already
    for (int life = 0; life < many; life++) {
        sow(seed, 1000 + (u64)life); crewops = one_in(4) ? (int)dice(900) : (int)dice(120); int tidy = one_in(4); sh->nev = sh->nsay = sh->ndata = 0; memcpy(was, disk, dsize); if (life && one_in(9)) { basic(++gen); fresh_ = 1; seen = 0; lv->newsys++; }
        int st, pid = h_fork(); if (!pid) {
            h_quick(300); power_on(); long r = life ? 0 : keep_make(g_bdev[0], g_bdev[1]); if (r) DIE("no log on a fresh stick: %ld\n", r); logging = life > 0; int news; struct bdev *k = keep_open(g_bdev[0], g_bdev[1], &news); if (IS_ERR(k)) DIE("won't open: %ld\n", PTR_ERR(k)); if (fresh_ && !seen && !(news & 2)) DIE("a new system, and it didn't see\n"); if (!fresh_ && news & 2) DIE("the same system, and it says it's new\n");
            kd[0] = k; for (int i = 0; i < g_nbdev; i++) if (!strcmp(g_bdev[i]->name, "keep1")) kd[1] = g_bdev[i]; look_back(news, news & 2); if (!keep_ready() && keep_okay(3, 0)) DIE("it can't be made ready\n"); logging = 1; for (u64 w = 0; w < CREW; w++) person(crewman, (void *)w, "crew"); till_done();
            lv->clean = tidy; if (tidy) keep_stop(); u64 o[4]; keep_tell_(kd[0], o); lv->moved += o[0]; lv->marks = o[1]; lv->notes = o[2]; h_exit(full ? 3 : 0);
        }
        h_wait(&st); if (st && st != 3) { P("seed %llu, life %d: failed (%d)\n", seed, life, st); return 1; }
        u64 c = tidy && one_in(2) ? sh->nev : dice((u32)sh->nev + 1), up = 0; lv->clean = tidy && c == sh->nev; if (life) memcpy(disk, was, dsize); else { if (loud) P("seed %llu: %llu MB, every %u\n", seed, dsize >> 20, stride); }
        if (!life) c = sh->nev; for (u64 k = 0; k < c; k++) if (!sh->ev[k].wr) up = sh->ev[k].upto; int mood = (int)dice(4);
        if (life) { if (lv->clean) up = c; for (u64 k = 0; k < up; k++) apply(k, 1); if (!lv->clean) strike(up, c, mood); }
        for (int w = 0; w < CREW; w++) { u32 n = 0; while (n < lv->nst[w] && lv->st[w][n].ev <= c) n++; lv->hi[w] = lv->clean ? lv->nst[w] : n; lv->sure[w] = lv->clean ? lv->nst[w] : 0; }
        for (u64 k = 0; k < sh->nsay; k++) if (sh->say[k].kind == SAFE && sh->say[k].at <= c) lv->sure[sh->say[k].w] = MAX(lv->sure[sh->say[k].w], sh->say[k].op);
        for (int w = 0; w < CREW; w++) lv->hi[w] = MAX(lv->hi[w], lv->sure[w]);        // zeros where there were zeros already: nothing to write, and safe right away
        if (loud) P("  life %d: %llu events, cut at %llu, %llu blocks moved, %llu marks\n", life, sh->nev, c, lv->moved, lv->marks);
        seen = 1; for (u32 w = 0; w < CREW; w++) if (lv->hi[w]) fresh_ = 0;
    }
    if (loud || seed % 10 == 0) P("seed %llu: %d lives on %llu MB, %llu blocks moved, %llu marks, %llu notes, %llu new systems\n", seed, many, dsize >> 20, lv->moved, lv->marks, lv->notes, lv->newsys); return 0;
}
// ---- disks that are damaged rather than half written: -x HURTS. Nobody expects the files back. It just mustn't fall over, hang or write where it shouldn't
static u32 nasty(u32 was) { switch (dice(9)) { case 0: return 0; case 1: return ~0u; case 2: return was ^ 1u << dice(32); case 3: return (u32)blocks - dice(3); case 4: return 1 + dice(20); case 5: return dice((u32)blocks); case 6: return was + dice(5) - 2; case 7: return 0x80000000u >> dice(20); default: return (u32)rnd(); } }
static void scratch(u32 b, u32 from, u32 n) {                      // something in this block isn't what it was
    if (b >= blocks) return; u8 *p = disk + (u64)b * 4096 + from; if (loud) P("  block %u, from %u: ", b, from); switch (dice(6)) {
    case 0: { u32 k = dice(n); p[k] ^= (u8)(1 << dice(8)); if (loud) P("a bit at %u\n", k); break; }
    case 1: { u32 k = dice(n / 512 + 1) * 512; k = MIN(k, n - 1); memset(p + k, one_in(2) ? 0 : 0xFF, MIN(512u, n - k)); if (loud) P("blank at %u\n", k); break; }
    case 2: { u32 k = dice(n / 2) * 2, v = nasty(*(u16 *)(p + k)); if (loud) P("16 bits at %u: %x, now %x\n", k, *(u16 *)(p + k), (u16)v); *(u16 *)(p + k) = (u16)v; break; }
    default: { u32 k = dice(n / 4) * 4, v = nasty(*(u32 *)(p + k)); if (loud) P("32 bits at %u: %x, now %x\n", k, *(u32 *)(p + k), v); *(u32 *)(p + k) = v; } }
}
static void hurt(void) {
    char o_[4100]; u8 *good = h_map(0, dsize, 0); memcpy(good, disk, dsize); look(good, blocks, o_, 1); u32 ino[200], n = 0, gdt = *(u32 *)(good + 4096); u32 isz = *(u16 *)(good + 1024 + 88), ipg = *(u32 *)(good + 1024 + 40), all = *(u32 *)(good + 1024); (void)gdt;
    for (u32 i = 1; i <= all; i++) { const u8 *r = look_ino(i); if (*(u16 *)r && (n < 200 || one_in(3))) ino[n < 200 ? n++ : dice(200)] = i; }
    for (int k = 1 + (int)dice(one_in(3) ? 12 : 3); k--;) {
        u32 i = ino[dice(n)], g = (i - 1) / ipg, t = *(u32 *)(good + 4096 + g * 32 + 8), o = (i - 1) % ipg * isz; const u8 *r = good + (u64)t * 4096 + o; if (t >= blocks) continue;
        switch (dice(9)) {
        case 0: scratch(0, 1024, one_in(2) ? 104 : 512); break;
        case 1: scratch(1, dice((u32)(blocks / 4096)) * 32, 32); break;
        case 2: scratch(*(u32 *)(good + 4096 + dice((u32)(blocks / 4096)) * 32 + 4 * dice(2)), 0, 4096); break;
        case 3: case 4: scratch(t + o / 4096, o % 4096, 128); break;
        case 5: case 6: for (int go = 0; go < 60; go++) { i = ino[dice(n)]; r = look_ino(i); if (S_ISDIR(*(u16 *)r)) { scratch(look_map(r, dice((u32)(look_size(r) >> 12) + 1)), dice(4) ? 0 : 1024, one_in(2) ? 64 : 1024); break; } } break;
        case 7: for (int go = 0; go < 60; go++) { r = look_ino(ino[dice(n)]); u32 b = *(u32 *)(r + 40 + 48 + 4 * dice(3)); if (b && b < blocks && !S_ISLNK(*(u16 *)r)) { scratch(b, 0, one_in(2) ? 256 : 4096); break; } } break;
        default: r = look_ino(8); { u32 b = look_map(r, one_in(3) ? 0 : dice(cfg_j + 1)); if (b) scratch(b, 0, one_in(2) ? 64 : 4096); } }
    }
}
static int seen_, deepest_; static char spots[300][400]; static int nspot;
static void prowl(const char *at, int deep) {                       // everything there is, the way a file manager and a backup would look at it
    struct file *d = file_open(0, at, 0, 0); if (IS_ERR(d)) return; if (!d->op->readdir) { file_put(d); return; } deepest_ = MAX(deepest_, deep); u8 *b = h_get(4096);
    for (int go = 0; go < 200 && seen_ < 3000; go++) {
        struct iov v; struct uio u; uio_one(&u, &v, b, 4096, 1); struct dirctx x = { &u, 4096, 0, 0, 0 }; long r = d->op->readdir(d, &x); if (r < 0 || u.left == 4096) break;
        for (u64 o = 0; o + 19 < 4096 - u.left;) {
            u16 l = *(u16 *)(b + o + 16); const char *n = (const char *)b + o + 19; if (l < 20 || o + l > 4096) DIE("a folder entry of %u bytes\n", l); o += l; if (!strcmp(n, ".") || !strcmp(n, "..")) continue; char p[1400]; if (strlen(at) + strlen(n) > 1000) continue; snprintf(p, 1400, "%s%s%s", at, at[1] ? "/" : "", n); seen_++;
            if (strlen(p) < 400) strcpy(spots[nspot < 300 ? nspot++ : (int)dice(300)], p);
            struct dentry *e = path_walk(0, p, LK_NOFOLLOW, 0); if (IS_ERR(e)) continue; struct inode *i = e->i; if (!i) { d_put(e); continue; } if (i->op->look) i->op->look(i); u32 m = i->mode; if (S_ISLNK(m)) { char to[4097]; if (i->op->readlink) i->op->readlink(i, to, 4096); } d_put(e);
            if (S_ISDIR(m)) { if (deep < 14) prowl(p, deep + 1); continue; } if (!S_ISREG(m)) continue;
            struct file *f = file_open(0, p, 0, 0); if (IS_ERR(f)) continue; u8 *z = h_get(65536); for (int k = 0; k < 12; k++) { u64 pos = k < 8 ? (u64)k * 65536 : k == 8 ? f->i->size - 4096 : rnd() % (f->i->size + 1); struct iov v2; struct uio u2; uio_one(&u2, &v2, z, 65536, 1); if (f->op->read(f, &u2, &pos) <= 0 && k < 7) k = 7; } h_give(z); file_put(f);
        }
    }
    h_give(b); file_put(d);
}
static void meddle(void) {                                          // and now somebody works with it
    char p[900], q[900]; for (int k = 0; k < 120; k++) {
        if (nspot && !one_in(6)) strcpy(p, spots[dice((u32)nspot)]); else snprintf(p, 900, "/n%u", dice(9)); if (one_in(3)) { char t[20]; snprintf(t, 20, "/m%u", dice(9)); strcat(p, t); } if (nspot && one_in(2)) strcpy(q, spots[dice((u32)nspot)]); else snprintf(q, 900, "/q%u", dice(9)); struct file *f;
        switch (dice(9)) {
        case 0: vfs_mknod(0, p, S_IFDIR | 0777, 0, 0); break; case 1: rm(p, 1); break; case 2: rm(p, 0); break; case 3: mv(p, q); break; case 4: ln(p, 0, q); break;
        case 5: f = file_open(0, p, O_RDWR, 0); if (!IS_ERR(f)) { if (f->i->op->trunc) vfs_trunc(f->i, one_in(3) ? 0 : dice(1u << 22)); file_put(f); } break;
        case 6: vfs_mknod(0, p, S_IFLNK | 0777, 0, "somewhere/else/that/is/a/bit/longer/than/sixty/characters/so/it/needs/a/block"); break;
        default: f = file_open(0, p, O_CREAT | O_RDWR | (one_in(4) ? 010000000 >> 9 : 0), 0666); if (!IS_ERR(f)) { if (S_ISREG(f->i->mode)) { put(f, 5, 0, one_in(3) ? 0 : 512ull * dice(9000), 8 * (1 + dice(9000))); if (one_in(4)) vfs_fsync(f->i, 0); } file_put(f); } }
        if (one_in(30)) vfs_sync();
    }
}
static int hurts(u64 seed, int many, long one) {
    cfg_keep = 0; only = only == 3 ? 0 : only; setup(seed); if (cfg_kind == 3) cfg_kind = 0; opsn = MIN(opsn, 300); crowded = 0; tight = 0; int st, pid = h_fork(); if (!pid) { h_quick(patience); first_life(0); } h_wait(&st); if (st && st != 3) { P("seed %llu: failed (%d)\n", seed, st); return 1; }
    memcpy(disk, sh->data, dsize); u64 at = 0, n = sh->nev; int bad = 0;
    for (int i = 0; i < many || one >= 0; i++) {
        int c = one >= 0 ? (int)one : i; u64 to = c & 1 ? n : n * (u64)c / (u64)MAX(many, c + 1); (void)at; pid = h_fork(); if (!pid) {
            h_quick(60); for (u64 k = 0; k < to; k++) apply(k, 1); sow(seed ^ 0xBAD, (u64)c); hurt(); cfg_slow = 0; power_on(); long r = mount((int)dice(3)); if (loud) P("  mount said %ld%s\n", r, !r && root->ro ? ", only to read" : ""); if (r) h_exit(5);
            prowl("/", 0); if (loud) P("  %d things, %d deep\n", seen_, deepest_); if (root->ro && one_in(2) && root->again) root->again(root, 2); meddle(); seen_ = 0; prowl("/", 0); u64 o[16]; root->statfs(root, o); vfs_sync(); sleep_for(3000000000ull); int ro = root->ro; sb_leave(root); ext2_seal(root); if (loud) P("  and at the end %d things%s\n", seen_, ro ? ", only to read" : ""); h_exit(ro ? 6 : 7);
        }
        h_wait(&st); if (st < 5 || st > 7) { P("seed %llu, hurt %d: %s (%d)\n", seed, c, st == 1014 ? "it never came back" : "fell over", st); if (++bad > 3) break; } else sh->hurt[st - 5]++; if (one >= 0) break;
    }
    if (loud || seed % 10 == 0) P("seed %llu: %u wouldn't mount, %u ended up read only, %u went on\n", seed, sh->hurt[0], sh->hurt[1], sh->hurt[2]); return bad;
}
// The same for sticks and camera cards: -f IMAGE -x HURTS. The image is a real one, FAT or exFAT
struct sb *fat_mount(struct inode *bi, int ro, const char *opts);
static int foldery(const u8 *p, int ex) {                          // does this sector look like part of a folder?
    int some = 0; for (int k = 0; k < 512; k += 32) { u8 t = p[k], a = p[k + 11]; if (!t) continue; some++; if (ex ? !(t == 0x85 || t == 0xC0 || t == 0xC1 || (t >= 0x81 && t <= 0x83) || t == 5 || t == 0x40 || t == 0x41) : a & 0xC0 || (a != 15 && a & 8 && a != 8 && a != 0x28)) return 0; } return some;
}
static void fhurt(int ex) {
    static u32 dirs[20000]; u32 nd = 0, fat0 = ex ? *(u32 *)(disk + 80) : *(u16 *)(disk + 14), fz = ex ? *(u32 *)(disk + 84) : *(u16 *)(disk + 22) ? *(u16 *)(disk + 22) : *(u32 *)(disk + 36); blocks = dsize >> 12;
    for (u32 k = fat0 + fz; k < dsize / 512 && nd < 20000; k++) if (foldery(disk + k * 512ull, ex)) dirs[nd++] = k;
    for (int k = 1 + (int)dice(one_in(3) ? 12 : 3); k--;) switch (dice(8)) {
        case 0: scratch(0, 0, 128); break;
        case 1: scratch(0, 0, one_in(2) ? 1024 : 4096); break;
        case 2: case 3: { u32 at = fat0 * 512 + dice(one_in(2) ? 4096 : 65536); scratch(at >> 12, 0, 4096); break; }
        default: if (nd) { u32 at = dirs[dice(nd)]; scratch(at / 8, at % 8 * 512, 512); } }
}
static int sticks(const char *img, u64 seed, int many, long one) {
    u64 z; u8 *good = h_load(img, &z); int ex = !memcmp(good + 3, "EXFAT", 5), bad = 0, st;
    for (int i = 0; i < many || one >= 0; i++) {
        int c = one >= 0 ? (int)one : i, pid = h_fork(); if (!pid) {
            h_quick(120); sow(seed ^ 0xFA7, (u64)c); cfg_keep = 0; tight = one_in(3); only = (int)dice(3); dsize = z; which_disk(); cfg_kind = only; cfg_slow = 0; cfg_4k = 0; disk = h_map(0, dsize, 0); memcpy(disk, good, z); if (c) fhurt(ex); u8 *was = h_get(ex ? z : 512); memcpy(was, disk, ex ? z : 512); logging = 0;
            power_on(); root = fat_mount(g_bdev[0]->in, one_in(5), "uid=1000,umask=022"); if (IS_ERR(root)) { if (loud) P("  won't mount\n"); h_exit(c ? 5 : 4); } g_root = root->root; g_sbs = root; root->nm = 1; sb_watch(root);
            prowl("/", 0); int n = seen_; meddle(); seen_ = 0; prowl("/", 0); u64 o[16]; root->statfs(root, o); vfs_sync(); sleep_for(3000000000ull); int ro = root->ro; sb_leave(root); vfs_sync(); if (loud) P("  %d things, and %d at the end\n", n, seen_);
            if (memcmp(was, disk, ex ? z : 512)) DIE("%s\n", ex ? "it wrote to an exFAT stick" : "it wrote over the first sector"); h_exit(ro ? 6 : 7);
        }
        h_wait(&st); if (st < 5 || st > 7) { P("%s, seed %llu, hurt %d: %s (%d)\n", img, seed, c, st == 1014 ? "it never came back" : "fell over", st); if (++bad > 3) break; } else sh->hurt[st - 5]++; if (one >= 0) break;
    }
    if (loud || seed % 10 == 0) P("%s, seed %llu: %u wouldn't mount, %u to read, %u to write\n", img, seed, sh->hurt[0], sh->hurt[1], sh->hurt[2]); h_give(good); return bad;
}
int rig_main(int c, char **v) {
    int life = 0, hurt_ = 0; const char *img = 0;
    int first = 1, n = 20, jobs = 5, cuts = 60, brk = 0, save = 0; long one = -1; for (int i = 1; i < c; i++) { if (!strcmp(v[i], "-v")) loud = 1; else if (!strcmp(v[i], "-b")) brk = 1; else if (!strcmp(v[i], "-w")) save = 1; else if (!strcmp(v[i], "-u")) cfg_keep = 1; else if (i + 1 < c) { int x = h_num(v[i + 1]); if (!strcmp(v[i], "-s")) first = x; if (!strcmp(v[i], "-n")) n = x; if (!strcmp(v[i], "-j")) jobs = x; if (!strcmp(v[i], "-k")) cuts = x; if (!strcmp(v[i], "-c")) one = x; if (!strcmp(v[i], "-l")) life = x; if (!strcmp(v[i], "-x")) hurt_ = x; if (!strcmp(v[i], "-f")) img = v[i + 1]; if (!strcmp(v[i], "-t")) patience = x; if (!strcmp(v[i], "-d")) only = x; i++; } }
    double t = h_time(); int bad = 0, up = 0, st; for (int s = first; s < first + n; s++) { if (up == jobs) { h_wait(&st); up--; bad += st != 0; } if (!h_fork()) { sh = h_map(0, sizeof *sh + DATA, 1); h_exit(life ? lives((u64)s, life) : img ? sticks(img, (u64)s, hurt_ ? hurt_ : 1, one) : hurt_ ? hurts((u64)s, hurt_, one) : run((u64)s, cuts, one, brk, save)); } up++; } while (up--) { h_wait(&st); bad += st != 0; }
    if (hurt_) { P("%s: %d disks, damaged %d ways each, %d fell over, %.0f s\n", bad ? "FAILED" : "ok", n, hurt_, bad, h_time() - t); return bad != 0; }
    if (life) P("%s: %d sticks, %d lives each, %d went wrong, %.0f s\n", bad ? "FAILED" : "ok", n, life, bad, h_time() - t); else P("%s: %d runs, %d cuts each, %d went wrong, %.0f s\n", bad ? "FAILED" : "ok", n, one >= 0 ? 1 : cuts, bad, h_time() - t); return bad != 0;
}
