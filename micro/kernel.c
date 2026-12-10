// boltmicro: a small real-time microkernel in the style of MMURTL. Tasks
// talk through exchanges; drivers, the screen and the shell live in ring 3.
// Every kernel path runs with interrupts off and in bounded time: fixed pools,
// no allocation on the message path, an O(1) pick of the next task.
#include "kernel.h"

#define NTASK   24
#define NEXCH   96
#define NMSG    512
#define NRQ     64
#define NALARM  32
#define NSVC    16
#define NHANDLE 32
#define KSTACK  16384
#define SLICE   10                          // ms before an equal-priority task gets a turn
#define USTACK  0x80000000ull

#define R_SEND 1
#define R_RECV 2
#define PRIV_SVC 1                          // may register a service
#define PRIV_FB  2                          // may map the framebuffer

enum { T_FREE, T_READY, T_RUNNING, T_WAITING, T_DEAD };

typedef struct task {
    uint64_t rsp, cr3;
    int      state, prio, base, ring, slice, launch, restarts, priv;
    uint32_t id, irqs;
    struct task *next;
    struct { uint16_t ex, gen; uint8_t rights; } h[NHANDLE];
    uint8_t  iopb[128];
    uint64_t wait_va, runs, ms;
    char     name[16];
} task_t;

typedef struct kmsg { struct kmsg *next; msg_t m; } kmsg_t;

typedef struct {
    int      used;
    uint16_t gen;
    task_t  *owner;
    kmsg_t  *mh, *mt;                       // messages nobody has taken yet
    task_t  *wh, *wt;                       // or tasks waiting for one
} exch_t;

typedef struct {
    int      used;
    int      srv, resp;                     // exchanges, checked against gen
    uint16_t srv_gen, resp_gen;
    task_t  *from;
    uint64_t out_va;
    uint32_t out_cap, len;
    uint8_t  data[RQ_DATA];
} rq_t;

static task_t  tasks[NTASK];
static uint8_t kstacks[NTASK][KSTACK] __attribute__((aligned(16)));
static exch_t  exch[NEXCH];
static kmsg_t  mpool[NMSG], *mfree;
static rq_t    rqs[NRQ];
static struct { int used, ex; uint16_t gen; uint64_t due, period; } alarms[NALARM];
static struct { char name[16]; int ex; uint16_t gen; } svcs[NSVC];
static struct { task_t *owner; int ex; uint16_t gen; } irqs[16];

static task_t *cur, *idle, *rq_head[NPRIO], *rq_tail[NPRIO];
static uint32_t rq_bits, next_id = 1;
static int resched;
static uint64_t ticks, tsc_hz, switches;
static struct bootinfo *bi;

// --- the ready queues: one per priority and a bitmap, so picking is one bsf

static void rq_push(task_t *t, int front) {
    t->state = T_READY;
    t->next = 0;
    if (!rq_head[t->prio]) rq_head[t->prio] = rq_tail[t->prio] = t;
    else if (front) { t->next = rq_head[t->prio]; rq_head[t->prio] = t; }
    else { rq_tail[t->prio]->next = t; rq_tail[t->prio] = t; }
    rq_bits |= 1u << t->prio;
}

static task_t *rq_pop(void) {
    int p = __builtin_ctz(rq_bits);         // idle is always there, so never empty
    task_t *t = rq_head[p];
    if (!(rq_head[p] = t->next)) { rq_tail[p] = 0; rq_bits &= ~(1u << p); }
    t->next = 0;
    return t;
}

static int rq_best(void) { return rq_bits ? __builtin_ctz(rq_bits) : NPRIO; }

static void make_ready(task_t *t) {
    rq_push(t, 0);
    if (cur && t->prio < cur->prio) resched = 1;    // the whole point of real time
}

static uint64_t schedule(void) {
    if (cur && cur->state == T_RUNNING) {
        int best = rq_best();
        if (best > cur->prio || (best == cur->prio && cur->slice > 0 && !resched)) {
            if (cur->slice <= 0) cur->slice = SLICE;
            resched = 0;
            return cur->rsp;
        }
        int expired = cur->slice <= 0;
        if (expired) cur->slice = SLICE;
        rq_push(cur, !expired);             // preempted keeps its place, expired goes last
    }
    task_t *n = rq_pop();
    resched = 0;
    n->state = T_RUNNING;
    if (n != cur) {
        switches++;
        n->runs++;
        tss_switch((uint64_t)kstacks[n - tasks] + KSTACK, n->iopb);
        if (n->cr3 != read_cr3()) write_cr3(n->cr3);
        cur = n;
    }
    return n->rsp;
}

// --- exchanges

static exch_t *hget(task_t *t, int h, int right) {
    if (h < 0 || h >= NHANDLE || !(t->h[h].rights & right)) return 0;
    exch_t *e = &exch[t->h[h].ex];
    return e->used && e->gen == t->h[h].gen ? e : 0;
}

static int hput(task_t *t, int ex, int rights) {
    int spare = -1;
    for (int i = 0; i < NHANDLE; i++) {
        int live = t->h[i].rights && exch[t->h[i].ex].used && exch[t->h[i].ex].gen == t->h[i].gen;
        if (live && t->h[i].ex == ex) { t->h[i].rights |= (uint8_t)rights; return i; }
        if (!live && spare < 0) spare = i;
    }
    if (spare < 0) return E_FULL;
    t->h[spare].ex = (uint16_t)ex;
    t->h[spare].gen = exch[ex].gen;
    t->h[spare].rights = (uint8_t)rights;
    return spare;
}

static int exch_alloc(task_t *owner) {
    for (int i = 0; i < NEXCH; i++)
        if (!exch[i].used) {
            exch_t *e = &exch[i];
            e->used = 1; e->owner = owner;
            e->mh = e->mt = 0; e->wh = e->wt = 0;
            return i;
        }
    return E_FULL;
}

static int exch_send(exch_t *e, uint64_t w0, uint64_t w1) {
    msg_t m = { { w0, w1 } };
    if (e->wh) {                            // someone's waiting: straight into their hands
        task_t *t = e->wh;
        if (!(e->wh = t->next)) e->wt = 0;
        as_copy(t->cr3, t->wait_va, &m, sizeof m, 1);
        ((regs_t *)t->rsp)->rax = 0;
        make_ready(t);
        return 0;
    }
    kmsg_t *k = mfree;
    if (!k) return E_FULL;
    mfree = k->next;
    k->m = m; k->next = 0;
    if (e->mt) e->mt->next = k; else e->mh = k;
    e->mt = k;
    return 0;
}

static void rq_finish(int id, int64_t status, uint32_t len) {
    rq_t *q = &rqs[id];
    exch_t *e = &exch[q->resp];
    if (e->used && e->gen == q->resp_gen)
        exch_send(e, MK(TAG_REPLY, ((uint64_t)len << 32) | (uint32_t)id), (uint64_t)status);
    q->used = 0;
}

static void exch_free(int i) {
    exch_t *e = &exch[i];
    for (int r = 0; r < NRQ; r++)           // answer everything this exchange owed
        if (rqs[r].used && rqs[r].srv == i && rqs[r].srv_gen == e->gen) rq_finish(r, E_DIED, 0);
    while (e->mh) { kmsg_t *k = e->mh; e->mh = k->next; k->next = mfree; mfree = k; }
    e->mt = 0;
    e->used = 0;
    e->gen++;
}

// --- tasks

extern const uint8_t _binary_kbd_elf_start[], _binary_kbd_elf_end[];
extern const uint8_t _binary_screen_elf_start[], _binary_screen_elf_end[];
extern const uint8_t _binary_shell_elf_start[], _binary_shell_elf_end[];
extern const uint8_t _binary_rt_elf_start[], _binary_rt_elf_end[];
extern const uint8_t _binary_hog_elf_start[], _binary_hog_elf_end[];
extern const uint8_t _binary_oops_elf_start[], _binary_oops_elf_end[];

// who starts at boot, at what priority, with which ports and lines
static const struct launch {
    const char *name;
    const uint8_t *s, *e;
    int prio, priv;
    uint32_t irqs;
    uint16_t ports[2][2];
} boot_tasks[] = {
    { "rt",     _binary_rt_elf_start,     _binary_rt_elf_end,     0,  PRIV_SVC, 0, {{0}} },
    { "kbd",    _binary_kbd_elf_start,    _binary_kbd_elf_end,    1,  PRIV_SVC, 1u << 1, {{0x60, 0x60}, {0x64, 0x64}} },
    { "screen", _binary_screen_elf_start, _binary_screen_elf_end, 2,  PRIV_SVC | PRIV_FB, 0, {{0x3F8, 0x3FF}} },
    { "shell",  _binary_shell_elf_start,  _binary_shell_elf_end,  8,  0, 0, {{0}} },
    { "oops",   _binary_oops_elf_start,   _binary_oops_elf_end,   12, PRIV_SVC, 0, {{0}} },
    { "hog",    _binary_hog_elf_start,    _binary_hog_elf_end,    30, PRIV_SVC, 0, {{0}} },
};
#define NBOOT ((int)(sizeof boot_tasks / sizeof boot_tasks[0]))

static regs_t *frame_for(task_t *t) {
    regs_t *r = (regs_t *)(kstacks[t - tasks] + KSTACK) - 1;
    memset(r, 0, sizeof *r);
    t->rsp = (uint64_t)r;
    return r;
}

static task_t *slot(void) {
    for (int i = 0; i < NTASK; i++)
        if (tasks[i].state == T_FREE) { memset(&tasks[i], 0, sizeof tasks[i]); return &tasks[i]; }
    return 0;
}

static void idle_loop(void) { for (;;) __asm__ volatile("sti; hlt"); }

static task_t *task_start(int li) {
    const struct launch *l = &boot_tasks[li];
    task_t *t = slot();
    if (!t) return 0;
    uint64_t entry;
    t->cr3 = as_new();
    if (!t->cr3) return 0;
    if (elf_load(t->cr3, l->s, (uint64_t)(l->e - l->s), &entry)) { as_free(t->cr3); return 0; }
    for (uint64_t va = USTACK - 8 * 4096; va < USTACK; va += 4096)
        if (as_map(t->cr3, va, 0, PTE_U | PTE_W)) { as_free(t->cr3); return 0; }
    t->id = next_id++;
    t->launch = li;
    t->prio = t->base = l->prio;
    t->ring = 3;
    t->priv = l->priv;
    t->irqs = l->irqs;
    t->slice = SLICE;
    for (int i = 0; l->name[i] && i < 15; i++) t->name[i] = l->name[i];
    memset(t->iopb, 0xFF, sizeof t->iopb);
    for (int p = 0; p < 2; p++)
        for (int port = l->ports[p][0]; l->ports[p][0] && port <= l->ports[p][1]; port++)
            t->iopb[port >> 3] &= (uint8_t)~(1u << (port & 7));
    regs_t *r = frame_for(t);
    r->rip = entry; r->cs = 0x23; r->ss = 0x1B; r->rflags = 0x202; r->rsp = USTACK;
    make_ready(t);
    return t;
}

// a task died: give back everything it held, answer whoever was waiting on
// it, and start a fresh copy, which is how a microkernel shrugs off a bad driver
static void task_kill(const char *why, uint64_t at) {
    task_t *t = cur;
    if (at != (uint64_t)-1) kprintf("[micro] %s died: %s at %lx\n", t->name, why, at);
    for (int i = 0; i < NEXCH; i++)
        if (exch[i].used && exch[i].owner == t) exch_free(i);
    for (int i = 0; i < 16; i++)
        if (irqs[i].owner == t) { irq_mask(i, 1); irqs[i].owner = 0; }
    write_cr3(boot_cr3);
    as_free(t->cr3);
    t->state = T_DEAD;                      // not reusable yet: we're on its stack
    if (at != (uint64_t)-1 && t->restarts < 20) {
        task_t *n = task_start(t->launch);
        if (n) {
            n->restarts = t->restarts + 1;
            kprintf("[micro] %s restarted (task %u)\n", n->name, n->id);
        }
    }
    t->state = T_FREE;
}

// --- syscalls, MMURTL's names where it had one

#define BLOCKED ((int64_t)0x7FFFFFFF)

static int64_t sys_waitmsg(int h, uint64_t va, int block) {
    exch_t *e = hget(cur, h, R_RECV);
    if (!e) return E_BADH;
    if (!as_ok(cur->cr3, va, sizeof(msg_t), 1)) return E_FAULT;
    if (e->mh) {
        kmsg_t *k = e->mh;
        if (!(e->mh = k->next)) e->mt = 0;
        as_copy(cur->cr3, va, &k->m, sizeof k->m, 1);
        k->next = mfree; mfree = k;
        return 0;
    }
    if (!block) return 1;
    cur->state = T_WAITING;
    cur->wait_va = va;
    cur->next = 0;
    if (e->wt) e->wt->next = cur; else e->wh = cur;
    e->wt = cur;
    return BLOCKED;
}

static int64_t sys_request(regs_t *r) {
    exch_t *s = hget(cur, (int)r->rdi, R_SEND), *re = hget(cur, (int)r->rdx, R_RECV);
    uint32_t inlen = (uint32_t)r->r9, outcap = (uint32_t)(r->r9 >> 32);
    if (!s || !re) return E_BADH;
    if (inlen > RQ_DATA || outcap > RQ_DATA) return E_ARG;
    if (!as_ok(cur->cr3, r->r8, outcap, 1)) return E_FAULT;
    int id = -1;
    for (int i = 0; i < NRQ && id < 0; i++) if (!rqs[i].used) id = i;
    if (id < 0) return E_FULL;
    rq_t *q = &rqs[id];
    if (as_copy(cur->cr3, r->r10, q->data, inlen, 0)) return E_FAULT;
    q->srv = (int)(s - exch); q->srv_gen = s->gen;
    q->resp = (int)(re - exch); q->resp_gen = re->gen;
    q->from = cur; q->out_va = r->r8; q->out_cap = outcap; q->len = inlen;
    if (exch_send(s, MK(TAG_REQUEST, (uint32_t)id), r->rsi)) return E_FULL;
    q->used = 1;
    return id;
}

static rq_t *rq_mine(uint64_t id) {          // only the server it was sent to may touch it
    if (id >= NRQ || !rqs[id].used) return 0;
    exch_t *e = &exch[rqs[id].srv];
    return e->used && e->gen == rqs[id].srv_gen && e->owner == cur ? &rqs[id] : 0;
}

static int64_t sys_respond(uint64_t id, int64_t status, uint64_t va, uint64_t len) {
    rq_t *q = rq_mine(id);
    if (!q) return E_BADH;
    uint8_t buf[RQ_DATA];
    if (len > q->out_cap) len = q->out_cap;
    if (as_copy(cur->cr3, va, buf, len, 0)) return E_FAULT;
    exch_t *e = &exch[q->resp];
    if (e->used && e->gen == q->resp_gen)   // still alive: hand the answer over
        as_copy(q->from->cr3, q->out_va, buf, len, 1);
    rq_finish((int)id, status, (uint32_t)len);
    return 0;
}

static int64_t sys_name(uint64_t va, char *name) {
    memset(name, 0, 16);
    for (int i = 0; i < 15; i++) {
        if (as_copy(cur->cr3, va + i, &name[i], 1, 0)) return E_FAULT;
        if (!name[i]) return 0;
    }
    return 0;
}

static int svc_live(int i) { return svcs[i].name[0] && exch[svcs[i].ex].used && exch[svcs[i].ex].gen == svcs[i].gen; }

static int64_t sys_register(uint64_t va, int h) {
    char n[16];
    exch_t *e = hget(cur, h, R_RECV);
    if (!(cur->priv & PRIV_SVC)) return E_PERM;
    if (!e) return E_BADH;
    if (sys_name(va, n) || !n[0]) return E_ARG;
    int spot = -1;
    for (int i = 0; i < NSVC; i++) {
        int same = !memcmp(svcs[i].name, n, 16);
        if (same && svc_live(i)) return E_PERM;    // taken, and its owner is alive
        if (same || (spot < 0 && !svc_live(i))) spot = i;
        if (same) break;
    }
    if (spot < 0) return E_FULL;
    memcpy(svcs[spot].name, n, 16);
    svcs[spot].ex = (int)(e - exch);
    svcs[spot].gen = e->gen;
    return 0;
}

static int64_t sys_getsvc(uint64_t va) {
    char n[16];
    if (sys_name(va, n)) return E_FAULT;
    for (int i = 0; i < NSVC; i++)
        if (svc_live(i) && !memcmp(svcs[i].name, n, 16)) return hput(cur, svcs[i].ex, R_SEND);
    return E_NOSVC;
}

static int64_t sys_alarm(int h, uint64_t ms, uint64_t period) {
    exch_t *e = hget(cur, h, R_SEND | R_RECV);
    if (!e) return E_BADH;
    int ex = (int)(e - exch);
    if (!ms) {                              // Alarm(h, 0, 0): call them all off
        for (int i = 0; i < NALARM; i++) if (alarms[i].used && alarms[i].ex == ex) alarms[i].used = 0;
        return 0;
    }
    for (int i = 0; i < NALARM; i++)
        if (!alarms[i].used) {
            alarms[i].used = 1; alarms[i].ex = ex; alarms[i].gen = e->gen;
            alarms[i].due = ticks + ms; alarms[i].period = period;
            return 0;
        }
    return E_FULL;
}

static int64_t sys_mapfb(void) {
    if (!(cur->priv & PRIV_FB)) return E_PERM;
    if (!bi->fb_addr) return E_NOSVC;
    uint64_t n = (uint64_t)bi->fb_pitch * bi->fb_h;
    for (uint64_t o = 0; o < n; o += 4096)
        if (as_map(cur->cr3, FB_VA + o, (bi->fb_addr + o) & ~4095ull, PTE_U | PTE_W | PTE_DEV)) return E_FULL;
    return 0;
}

static int64_t sys_taskinfo(uint64_t i, uint64_t va) {
    if (i >= NTASK) return E_ARG;
    task_t *t = &tasks[i];
    if (t->state == T_FREE || t->state == T_DEAD) return 1;
    taskinfo_t ti;
    memset(&ti, 0, sizeof ti);
    memcpy(ti.name, t->name, 16);
    ti.prio = (uint8_t)t->prio; ti.ring = (uint8_t)t->ring; ti.state = (uint8_t)t->state;
    ti.restarts = (uint8_t)t->restarts; ti.id = t->id; ti.runs = t->runs; ti.ms = t->ms;
    return as_copy(cur->cr3, va, &ti, sizeof ti, 1);
}

static void syscall(regs_t *r) {
    int64_t ret = E_ARG;
    switch (r->rax) {
    case SYS_EXIT:        task_kill("exit", (uint64_t)-1); return;
    case SYS_ALLOCEXCH: {
        int ex = exch_alloc(cur);
        ret = ex < 0 ? ex : hput(cur, ex, R_SEND | R_RECV);
        if (ret < 0 && ex >= 0) exch_free(ex);
        break;
    }
    case SYS_DEALLOCEXCH: {
        exch_t *e = hget(cur, (int)r->rdi, R_RECV);
        ret = e && e->owner == cur && !e->wh ? (exch_free((int)(e - exch)), 0) : E_BADH;
        break;
    }
    case SYS_SENDMSG: {
        exch_t *e = hget(cur, (int)r->rdi, R_SEND);
        ret = !e ? E_BADH : (r->rsi >> 56) ? E_ARG : exch_send(e, r->rsi, r->rdx);
        break;
    }
    case SYS_WAITMSG:     ret = sys_waitmsg((int)r->rdi, r->rsi, 1); break;
    case SYS_CHECKMSG:    ret = sys_waitmsg((int)r->rdi, r->rsi, 0); break;
    case SYS_REQUEST:     ret = sys_request(r); break;
    case SYS_READREQ: {
        rq_t *q = rq_mine(r->rdi);
        uint64_t n = q && q->len < r->rdx ? q->len : r->rdx;
        ret = !q ? E_BADH : as_copy(cur->cr3, r->rsi, q->data, n, 1) ? E_FAULT : (int64_t)q->len;
        break;
    }
    case SYS_RESPOND:     ret = sys_respond(r->rdi, (int64_t)r->rsi, r->rdx, r->r10); break;
    case SYS_REGISTERSVC: ret = sys_register(r->rdi, (int)r->rsi); break;
    case SYS_GETSVC:      ret = sys_getsvc(r->rdi); break;
    case SYS_ALARM:       ret = sys_alarm((int)r->rdi, r->rsi, r->rdx); break;
    case SYS_ATTACHIRQ: {
        int irq = (int)r->rdi;
        exch_t *e = hget(cur, (int)r->rsi, R_RECV);
        if (irq < 1 || irq > 15 || !(cur->irqs & (1u << irq)) || (irqs[irq].owner && irqs[irq].owner != cur)) ret = E_PERM;
        else if (!e) ret = E_BADH;
        else { irqs[irq].owner = cur; irqs[irq].ex = (int)(e - exch); irqs[irq].gen = e->gen; irq_mask(irq, 0); ret = 0; }
        break;
    }
    case SYS_IRQDONE:
        ret = r->rdi < 16 && irqs[r->rdi].owner == cur ? (irq_mask((int)r->rdi, 0), 0) : E_PERM;
        break;
    case SYS_MAPFB:       ret = sys_mapfb(); break;
    case SYS_INFO: {
        int n = 0;
        for (int i = 0; i < NTASK; i++) n += tasks[i].state != T_FREE;
        sysinfo_t si = { ticks, tsc_hz, bi->fb_addr ? bi->fb_w : 0, bi->fb_h, bi->fb_pitch, (uint32_t)n, switches };
        ret = as_copy(cur->cr3, r->rdi, &si, sizeof si, 1);
        break;
    }
    case SYS_TASKINFO:    ret = sys_taskinfo(r->rdi, r->rsi); break;
    case SYS_YIELD:       cur->slice = 0; resched = 1; ret = 0; break;
    case SYS_SETPRIO:     // down only: nobody promotes themselves
        ret = (int64_t)r->rdi >= cur->base && r->rdi < NPRIO - 1 ? (cur->prio = (int)r->rdi, 0) : E_PERM;
        break;
    case SYS_DEBUG: {
        char b[129];
        uint64_t n = r->rsi < 128 ? r->rsi : 128;
        ret = as_copy(cur->cr3, r->rdi, b, n, 0);
        if (!ret) { b[n] = 0; kprintf("%s", b); }
        break;
    }
    }
    if (ret != BLOCKED) r->rax = (uint64_t)ret;
}

static const char *const fault_names[32] = {
    "divide by zero", "debug", "NMI", "breakpoint", "overflow", "bound", "invalid opcode",
    "no FPU", "double fault", 0, "bad TSS", "segment missing", "stack fault",
    "general protection fault", "page fault", 0, "x87 error", "alignment check",
    "machine check", "SIMD error",
};

uint64_t isr_dispatch(regs_t *r) {
    uint64_t now = rdtsc();
    if (cur) cur->rsp = (uint64_t)r;
    if (r->vec < 32) {
        const char *what = fault_names[r->vec] ? fault_names[r->vec] : "CPU exception";
        if (!(r->cs & 3)) panic(what, r);
        task_kill(what, r->vec == 14 ? read_cr2() : r->rip);
    } else if (r->vec < 48) {
        int irq = (int)r->vec - 32;
        if (irq == 0) {
            ticks++;
            if (cur) { cur->ms++; if (cur != idle && --cur->slice <= 0) resched = 1; }
            for (int i = 0; i < NALARM; i++) {
                if (!alarms[i].used || alarms[i].due > ticks) continue;
                exch_t *e = &exch[alarms[i].ex];
                if (!e->used || e->gen != alarms[i].gen) { alarms[i].used = 0; continue; }
                exch_send(e, MK(TAG_ALARM, ticks), now);
                if (alarms[i].period) alarms[i].due += alarms[i].period;
                else alarms[i].used = 0;
            }
        } else if (irqs[irq].owner) {       // an interrupt is just a message to its driver
            exch_t *e = &exch[irqs[irq].ex];
            irq_mask(irq, 1);
            if (e->used && e->gen == irqs[irq].gen) exch_send(e, MK(TAG_IRQ, irq), now);
        }
        irq_eoi(irq);
    } else if (r->vec == 0x80) {
        syscall(r);
    }
    return schedule();
}

void isr_return(uint64_t rsp);

void kmain(struct bootinfo *b) {
    bi = b;
    cpu_init();
    frames_init(b);
    kprintf("\nboltmicro: a real-time microkernel after MMURTL\n");
    tsc_hz = tsc_calibrate();
    for (int i = 0; i < NMSG; i++) { mpool[i].next = mfree; mfree = &mpool[i]; }

    idle = slot();
    idle->state = T_READY; idle->prio = idle->base = NPRIO - 1; idle->cr3 = boot_cr3;
    memcpy(idle->name, "idle", 5);
    memset(idle->iopb, 0xFF, sizeof idle->iopb);
    idle->id = 0;
    regs_t *r = frame_for(idle);
    r->rip = (uint64_t)idle_loop; r->cs = 0x08; r->ss = 0x10; r->rflags = 0x202;
    r->rsp = (uint64_t)kstacks[idle - tasks] + KSTACK;
    rq_push(idle, 0);

    for (int i = 0; i < NBOOT; i++)
        if (!task_start(i)) kprintf("[micro] couldn't start %s\n", boot_tasks[i].name);
    kprintf("[micro] %d tasks in ring 3, TSC %lu MHz, %lu MiB free\n", NBOOT,
            tsc_hz / 1000000, frames_free() >> 8);
    isr_return(schedule());
}
