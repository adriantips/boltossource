// Futexes. Waiters hang off a hash of (what, where), and every hook has its own lock. None of this needs the big one.
#include "k.h"
static struct hook { lk_t l; volatile u32 n; struct task *h; } __attribute__((aligned(64))) fh[1024];
extern u32 raw_atomic(u32 *u, u32 op, u32 arg, u32 *old), raw_cmpxchg(u32 *u, u32 old, u32 nw, u32 *seen);

static struct hook *hk(u64 k[2]) { u64 x = k[0] * 0x9E3779B97F4A7C15ull ^ k[1] * 0xC2B2AE3D27D4EB4Full; return &fh[(x >> 40) & 1023]; }
static void put(struct hook *b, struct task *t) { struct task **q = &b->h; while (*q) q = &(*q)->fxn; *q = t; t->fxn = 0; __atomic_fetch_add(&b->n, 1, __ATOMIC_SEQ_CST); }
static void cut(struct hook *b, struct task **q) { *q = (*q)->fxn; __atomic_fetch_sub(&b->n, 1, __ATOMIC_SEQ_CST); }
static struct hook *mine(struct task *t) { for (;;) { struct hook *b = hk(t->fx_key); lk(&b->l); if (hk(t->fx_key) == b) return b; ulk(&b->l); } }      // a requeue may move us
static int fq_del(struct task *t) { struct hook *b = mine(t); struct task **q = &b->h; while (*q && *q != t) q = &(*q)->fxn; int hit = *q != 0; if (hit) cut(b, q); ulk(&b->l); return hit; }

static long wake_in(struct hook *b, u64 k[2], int n, u32 bits) {
    long c = 0;
    for (struct task **q = &b->h; *q && c < n;) {
        struct task *t = *q;
        if (t->fx_key[0] != k[0] || t->fx_key[1] != k[1] || !(t->fx_bits & bits)) { q = &t->fxn; continue; }
        cut(b, q); __atomic_store_n(&t->fx_woken, 1, __ATOMIC_SEQ_CST); sched_wake(t); c++;
    }
    return c;
}
static long wake(u64 k[2], int n, u32 bits) {
    struct hook *b = hk(k); __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!b->n) return 0;
    lk(&b->l); long c = wake_in(b, k, n, bits); ulk(&b->l); return c;
}
long futex_wake_addr(struct mm *m, u64 va, int n) {
    u64 k[2]; long c = 0;
    if (mm_futex_key(m, va, 1, k)) return 0;
    c = wake(k, n, ~0u);
    if (k[0] != (u64)m) { k[0] = (u64)m; k[1] = va; c += wake(k, n, ~0u); }
    return c;
}
static long wait(u64 va, u32 val, u64 dl, u64 k[2], u32 bits) {
    struct task *t = cur; u32 v; struct hook *b = hk(k);
    // Get in line before looking, so a waker that changed the value can't miss us.
    t->fx_key[0] = k[0]; t->fx_key[1] = k[1]; t->fx_bits = bits; t->fx_woken = 0;
    lk(&b->l); put(b, t); ulk(&b->l);
    int bad = GET(v, va);
    if (bad || v != val) return fq_del(t) ? bad ? -EFAULT : -EAGAIN : 0;
    int r = 0;
    while (!t->fx_woken) { r = doze(&t->fx_woken, dl); if (r) break; }
    // Taking the lock once more makes sure whoever woke us is done with us.
    return fq_del(t) ? r : 0;
}
long do_futex(u64 va, int opf, u32 val, u64 to, u64 va2, u32 val3) {
    int op = opf & 127, sh = !(opf & 128);
    u64 k[2], k2[2], dl = FOREVER;
    if (va & 3) return -EINVAL;
    if (to && (op == 0 || op == 9 || op == 6 || op == 11 || op == 13)) {
        tspec ts; if (GET(ts, to)) return -EFAULT;
        if (ts.nsec >= 1000000000) return -EINVAL;
        u64 n = ts.sec > 9000000000ull ? FOREVER / 2 : ts.sec * 1000000000ull + ts.nsec;
        if (op == 0) dl = now_ns() + n;
        else if ((opf & 256) || op == 6) { u64 w = wall_ns(); dl = n > w ? now_ns() + (n - w) : 0; }
        else dl = n;
    }
    if (op == 0) cur->until = dl = cur->redo ? cur->redo : dl;
    if (!uok(va, 4)) return -EFAULT;
    if (mm_futex_key(cur->mm, va, sh, k)) return op == 1 || op == 10 ? 0 : -EFAULT;
    switch (op) {
    case 0: val3 = ~0u; /* fall through */
    case 9: { if (!val3) return -EINVAL; long r = wait(va, val, dl, k, val3); return r == -ERESTART && dl != FOREVER ? -EINTR : r; }
    case 1: val3 = ~0u; /* fall through */
    case 10: return val3 ? wake(k, (int)val, val3) : -EINVAL;
    case 3: case 4: {
        if (op == 4) { u32 v; if (GET(v, va)) return -EFAULT; if (v != val3) return -EAGAIN; }
        if (mm_futex_key(cur->mm, va2, sh, k2)) return -EFAULT;
        struct hook *x = hk(k), *y = hk(k2); lk(x < y ? &x->l : &y->l); if (x != y) lk(x < y ? &y->l : &x->l);
        long c = wake_in(x, k, (int)val, ~0u); int lim = (int)to; if (k[0] == k2[0] && k[1] == k2[1]) lim = 0;
        for (struct task **q = &x->h; *q && lim > 0;) {
            struct task *t = *q;
            if (t->fx_key[0] != k[0] || t->fx_key[1] != k[1]) { q = &t->fxn; continue; }
            cut(x, q); t->fx_key[0] = k2[0]; t->fx_key[1] = k2[1]; put(y, t); lim--; c++;
        }
        ulk(&x->l); if (x != y) ulk(&y->l);
        return c;
    }
    case 5: {
        u32 o = val3 >> 28 & 7, cmp = val3 >> 24 & 15, a = (val3 >> 12) & 0xFFF, b = val3 & 0xFFF, old;
        if (val3 >> 31) a = 1u << (a & 31);
        if (o == 3) a = ~a;                       // ANDN
        if (!uok(va2, 4) || raw_atomic((u32 *)va2, o, a, &old)) return -EFAULT;
        if (mm_futex_key(cur->mm, va2, sh, k2)) return -EFAULT;
        long c = wake(k, (int)val, ~0u);
        i32 x = (i32)old, y = (i32)(b << 20) >> 20;
        int yes = cmp == 0 ? x == y : cmp == 1 ? x != y : cmp == 2 ? x < y : cmp == 3 ? x <= y : cmp == 4 ? x > y : x >= y;
        if (yes) c += wake(k2, (int)to, ~0u);
        return c;
    }
    case 6: case 13: case 8: {                    // LOCK_PI, minus the inheritance
        u32 me = (u32)cur->utid, seen, more = 0;
        for (;;) {
            // Once we've queued there may be others behind us, so keep the bit set.
            if (raw_cmpxchg((u32 *)va, 0, me | more, &seen)) return -EFAULT;
            if (!seen) return 0;
            if ((seen & 0x3FFFFFFF) == me) return -EDEADLK;
            if (seen & 0x40000000) { u32 s2; if (raw_cmpxchg((u32 *)va, seen, me | (seen & 0x80000000u), &s2)) return -EFAULT; if (s2 == seen) return 0; continue; }
            if (op == 8) return -EAGAIN;
            if (!(seen & 0x80000000u)) { u32 s2; if (raw_cmpxchg((u32 *)va, seen, seen | 0x80000000u, &s2)) return -EFAULT; if (s2 != seen) continue; seen |= 0x80000000u; }
            long r = wait(va, seen, dl, k, ~0u); more = 0x80000000u;
            if (r && r != -EAGAIN) return r;
        }
    }
    case 7: {
        u32 v, z = 0; if (GET(v, va)) return -EFAULT;
        if ((v & 0x3FFFFFFF) != (u32)cur->utid) return -EPERM;
        PUT(va, z); wake(k, 1, ~0u);
        return 0;
    }
    }
    return -ENOSYS;
}
