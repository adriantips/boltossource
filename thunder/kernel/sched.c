// Who runs next. Least-run-first, with a nudge towards the CPU a task was last on.
#include "k.h"

static lk_t rqlk;                          // the queue, and every task's state, onq and oncpu
static struct task *rq;                    // runnable and not on a CPU
static int nrq;
static u64 vmin;
#define SLICE 4000000ull

extern void switch_stacks(u64 *save, u64 next);

static void rq_add(struct task *t) { t->qn = rq; t->qp = 0; if (rq) rq->qp = t; rq = t; t->onq = 1; nrq++; }
static void rq_del(struct task *t) { if (t->qp) t->qp->qn = t->qn; else rq = t->qn; if (t->qn) t->qn->qp = t->qp; t->onq = 0; nrq--; }

static struct task *pick(int me) {
    struct task *b = 0; u64 bv = 0;
    for (struct task *t = rq; t; t = t->qn) {
        u64 v = t->vrun + (t->lastcpu != me ? 1000000 : 0);
        if (!b || v < bv) { b = t; bv = v; }
    }
    return b;
}
static u64 weight(struct task *t, u64 ns) { int n = t->nice; return n > 0 ? ns * (u64)(8 + n * 2) / 8 : n < 0 ? ns * 8 / (u64)(8 - n) : ns; }

void mm_use(struct mm *m) {
    struct cpu *c = cpu();
    if (c->mm == m) return;
    struct mm *o = c->mm; u64 g = 0;
    if (o && c->rssd) { __atomic_fetch_add(&o->rss, (u64)c->rssd, __ATOMIC_RELAXED); c->rssd = 0; }
    __atomic_store_n(&c->tseen, 0, __ATOMIC_SEQ_CST);      // says "not caught up" until the new tables are in
    if (m) { __atomic_fetch_or(&m->cpus, 1ull << c->id, __ATOMIC_SEQ_CST); g = __atomic_load_n(&m->tgen, __ATOMIC_SEQ_CST); }
    __asm__ volatile("mov %0, %%cr3" :: "r"(m ? m->pml4 : vmm_kernel_pml4()) : "memory");
    if (o) __atomic_fetch_and(&o->cpus, ~(1ull << c->id), __ATOMIC_SEQ_CST);
    c->mm = m; __atomic_store_n(&c->tseen, g, __ATOMIC_RELEASE);
}
// Only 32-bit code (Wine) cares about these. gs is loaded with the two bases swapped, or the kernel would lose its own.
void seg_save(struct task *t) { __asm__ volatile("mov %%fs, %0\n mov %%gs, %1\n mov %%ds, %2\n mov %%es, %3" : "=rm"(t->fs), "=rm"(t->gs), "=rm"(t->ds), "=rm"(t->es)); }
void seg_load(struct task *t) { __asm__ volatile("mov %0, %%fs\n mov %2, %%ds\n mov %3, %%es\n swapgs\n mov %1, %%gs\n swapgs" :: "r"(t->fs), "r"(t->gs), "r"(t->ds), "r"(t->es)); }
// First thing on the new stack. Only now is the old one free for others, and if somebody woke that task while it was on its way out, this is where it gets back in line.
static void place(int l, u64 vrun);
void arrive(void) {
    struct cpu *c = cpu(); struct task *p = c->prev, *n = c->curt; int again = 0, l = 0; u64 v = 0;
    if (!p) return;
    c->prev = 0; mm_use(n->mm);
    lk(&rqlk);
    __atomic_store_n(&p->oncpu, 0, __ATOMIC_RELEASE);
    if (p != c->idle && p->state == T_RUN && !p->onq) { rq_add(p); again = 1; l = p->lastcpu; v = p->vrun; }
    ulk(&rqlk);
    if (again) place(l, v);
    if (n->fpu) {
        fpu_load(n->fpu);
        for (int i = 0; i < 3; i++) c->gdt[12 + i] = n->tls32[i];
        seg_load(n); wrmsr(0xC0000100, n->fsb); wrmsr(0xC0000102, n->gsb);
    }
}
// Works with the big lock or without. If the caller has it, others get it while the caller is away.
void sched(void) {
    struct cpu *c = cpu();
    if (c->mheld || c->mread) panic("sleeping with an address space locked");
    if (*(u64 *)c->curt->kstack != 0x7468756E646572ull) panic("a kernel stack ran over");
    struct task *p = c->curt, *n; int big = bkl_mine(), stay;
    lk(&rqlk);
    u64 t = now_ns();
    if (p != c->idle) {
        u64 d = t - c->last; p->vrun += weight(p, d); p->ran += d;
        if (p->vrun > vmin + SLICE * 10) p->vrun = vmin + SLICE * 10;      // one long stretch, or a PC that stood still for a moment, and they'd wait for ages. Their locks too
    }
    c->last = t;
    n = pick(c->id); stay = p != c->idle && p->state == T_RUN;
    if (stay && (!n || p->vrun <= n->vrun + (n->lastcpu != c->id ? 1000000 : 0))) n = p;
    if (n && n != p) rq_del(n);
    if (n) { if (n->vrun > vmin) vmin = MAX(vmin, n->vrun - SLICE * 4 < n->vrun ? n->vrun - SLICE * 4 : 0); }
    else n = c->idle;
    c->slice_end = nrq || (stay && n != p) ? t + SLICE : t + 25 * SLICE;
    if (n == p) { ulk(&rqlk); return; }
    n->oncpu = 1; n->lastcpu = c->id;
    ulk(&rqlk);
    p->stime += t - p->mark; if (p != c->idle) c->sys_ns += t - p->mark;
    n->mark = t;       // asleep isn't system time
    if (p->fpu) { fpu_save(p->fpu); p->fsb = rdmsr(0xC0000100); p->gsb = rdmsr(0xC0000102); seg_save(p); }
    c->curt = n; c->prev = p;
    c->kstack = (u64)n->kstack + 32768; c->tss.rsp0 = c->kstack;
    if (big) bkl_unlock();
    switch_stacks(&p->rsp, n->rsp);
    arrive();
    if (big) bkl_lock();
}
int runnable(void) { return __atomic_load_n(&nrq, __ATOMIC_SEQ_CST); }
static void rouse(int i) { if (__atomic_exchange_n(&g_cpu[i].idling, 0, __ATOMIC_ACQ_REL) == 1) cpu_kick(i); }      // awake, or watching this very word in its sleep, and it's enough to write it
void sched_yield_now(void) { struct task *t = cur; if (t->vrun < vmin) t->vrun = vmin; sched(); }

// Something is waiting to run: find it a CPU.
static void place(int l, u64 vrun) {
    int me = cpu()->id;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);        // a CPU going idle looks at the queue after saying so, we do it the other way round
    if (l < g_ncpu && g_cpu[l].idling) { rouse(l); return; }
    for (int i = 0; i < g_ncpu; i++) if (g_cpu[i].idling) { rouse(i); return; }
    // Everyone's busy. Bump whoever has had the most, if it's worth the switch.
    int w = -1; u64 wv = vrun + 1500000;
    for (int i = 0; i < g_ncpu; i++) {
        struct task *o = g_cpu[i].curt;
        if (o == g_cpu[i].idle) return;                 // on its way through the idle loop already
        u64 v = o->vrun + weight(o, now_ns() - g_cpu[i].last);
        if (v > wv) { wv = v; w = i; }
    }
    if (w == me) g_cpu[w].curt->resched = 1;
    else if (w >= 0) { g_cpu[w].resched = 1; cpu_kick(w); }
    else {
        // Not worth it now, but nobody keeps a CPU for 100 ms while others wait.
        u64 lim = now_ns() + SLICE; w = 0;
        for (int i = 0; i < g_ncpu; i++) if (g_cpu[i].curt->vrun > g_cpu[w].curt->vrun) w = i;
        if (g_cpu[w].slice_end > lim) { g_cpu[w].slice_end = lim; cpu_kick(w); }
    }
}
void sched_wake(struct task *t) {
    lk(&rqlk);
    if (t->state == T_RUN || t->state == T_DEAD) { ulk(&rqlk); return; }
    t->state = T_RUN;
    if (t->oncpu || t->onq) { ulk(&rqlk); return; }     // still on its way out, arrive() will see
    if (t->vrun + SLICE * 2 < vmin) t->vrun = vmin - SLICE * 2;
    rq_add(t); int l = t->lastcpu; u64 v = t->vrun;
    ulk(&rqlk);
    place(l, v);
}
// There's news for a task: a signal, or the end. Wakes it, or has the CPU it's on take a look.
void prod(struct task *t) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    int s = t->state;
    if (s == T_SLEEP || s == T_STOP) sched_wake(t);
    else if (t->oncpu && t != cur) { int l = t->lastcpu; g_cpu[l].resched = 1; cpu_kick(l); }
}

// ---- wait queues
void wq_add(struct waitq *q, struct wait *w) {
    w->q = q; w->prev = 0; w->next = q->head;
    if (q->head) q->head->prev = w;
    q->head = w;
}
void wq_del(struct wait *w) {
    if (!w->q) return;
    if (w->prev) w->prev->next = w->next; else w->q->head = w->next;
    if (w->next) w->next->prev = w->prev;
    w->q = 0;
}
void wq_wake_n(struct waitq *q, u32 ev, int n) {
    // Newest first in the list; wake the oldest exclusive sleepers first.
    struct wait *w = q->head, *x;
    while (w && w->next) w = w->next;
    for (; w; w = x) {
        x = w->prev;
        if (w->fn) { w->fn(w, ev); continue; }
        if (w->excl && n-- <= 0) continue;
        w->t->wok = 1; sched_wake(w->t);
    }
}
void wq_wake(struct waitq *q, u32 ev) { if (q->head) wq_wake_n(q, ev, 1 << 30); }

void sleep_done(struct timer *t) { struct task *k = container_of(t, struct task, tm); k->timed = 1; sched_wake(k); }
static int do_sleep(struct waitq *q, u64 dl, int st) {
    struct task *t = cur;
    if (st == T_SLEEP && sig_waiting(t)) return -ERESTART;
    if (dl != FOREVER && now_ns() >= dl) return -ETIMEDOUT;
    struct wait w = { .t = t };
    if (q) wq_add(q, &w);
    t->timed = 0; __atomic_store_n(&t->state, st, __ATOMIC_SEQ_CST);
    if (dl != FOREVER) { t->tm.fn = sleep_done; timer_add(&t->tm, dl); }
    sched();
    if (q) wq_del(&w);
    if (dl != FOREVER) timer_del(&t->tm);
    if (st == T_SLEEP && sig_waiting(t)) return -ERESTART;
    return t->timed ? -ETIMEDOUT : 0;
}
// For someone who's already on a list, with or without the big lock. Whoever takes them off sets *woken first.
int doze(volatile int *woken, u64 dl) {
    struct task *t = cur;
    if (dl != FOREVER && now_ns() >= dl) return *woken ? 0 : -ETIMEDOUT;
    if (!bkl_mine() && !t->tail) { u64 n = now_ns(); t->utime += n - t->mark; t->mark = n; }
    t->tail = 1; t->timed = 0; __atomic_store_n(&t->state, T_SLEEP, __ATOMIC_SEQ_CST);
    if (dl != FOREVER) { t->tm.fn = sleep_done; timer_add(&t->tm, dl); }
    if (!*woken && !sig_waiting(t)) sched();
    else { lk(&rqlk); if (t->state == T_SLEEP) t->state = T_RUN; ulk(&rqlk); }
    if (dl != FOREVER) timer_del(&t->tm);
    return *woken ? 0 : sig_waiting(t) ? -ERESTART : t->timed ? -ETIMEDOUT : 0;
}
int sleep_on(struct waitq *q, u64 dl) { return do_sleep(q, dl, T_SLEEP); }
int sleep_hard(struct waitq *q) { return do_sleep(q, FOREVER, T_HARD); }
void sleep_for(u64 ns) { do_sleep(0, now_ns() + ns, T_HARD); }
int sleep_till(struct waitq *q, u64 dl) { return do_sleep(q, dl, T_HARD); }
