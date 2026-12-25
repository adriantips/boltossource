// Per-CPU state, descriptor tables, traps, the big lock, IPIs and timers.
#include "k.h"
#include "acpi.h"
#include "apic.h"
#include "timeout.h"
#include "hw.h"
#include "smp.h"
#include "again.h"
#include "cpuspeed.h"
#include "guard.h"

struct cpu g_cpu[MAXCPU];
int g_ncpu = 1;
u32 g_xsize = 512;
u64 g_xmask; static int g_xopt;
u8 *g_fpu_clean;
extern char isr_stubs[], syscall_entry[], ap_tramp[], ap_tramp_end[], iret_user[];
extern char uc_a[], uc_abad[], uc_b[], uc_bbad[], uz_a[], uz_abad[], uz_b[], uz_bbad[], ua_a[], ua_bad[], ub_a[], uend[];

struct idte { u16 lo, sel; u8 ist, fl; u16 mid; u32 hi, z; } __attribute__((packed));
static struct idte idt[256];
struct dtr { u16 lim; u64 base; } __attribute__((packed));
static u8 dfstack[MAXCPU][8192] __attribute__((aligned(16)));

// ---- LAPIC, one-shot
static volatile u8 *lap;
static u64 lap_hz; u32 g_fsgs;
static u32 lr(u32 o) { return *(volatile u32 *)(lap + o); }
static void lw(u32 o, u32 v) { *(volatile u32 *)(lap + o) = v; }
static void ipi(u8 id, u32 v) {
    while (lr(0x300) & 0x1000) cpu_pause();
    lw(0x310, (u32)id << 24); lw(0x300, v | 0x4000);
}

// ---- time: TSC scaled to nanoseconds
u64 g_tsc0, g_tsc_mul;                     // ns = (tsc - tsc0) * mul >> 32
static u64 wall_off;
extern struct vdata { u32 seq, pad; u64 tsc0, mul, wall; } *g_vdata;
u64 now_ns(void) { return (u64)((unsigned __int128)(rdtsc() - g_tsc0) * g_tsc_mul >> 32); }
u64 wall_ns(void) { return now_ns() + wall_off; }
void wall_set(u64 ns) { wall_off = ns - now_ns(); if (g_vdata) { g_vdata->seq++; g_vdata->wall = wall_off; g_vdata->seq++; } }

void lapic_arm(u64 at) {
    struct cpu *c = cpu();
    if (at == c->timer_at) return;
    c->timer_at = at;
    if (at == FOREVER) { lw(0x380, 0); return; }
    u64 n = now_ns(), d = at > n ? at - n : 0;
    if (d > 1000000000ull) d = 1000000000ull;
    u64 t = d * (lap_hz / 1000) / 1000000;
    lw(0x380, t ? (u32)t : 1);
}

// ---- the big lock
static volatile u32 bk __attribute__((aligned(64))); static volatile int bk_hungry = -1, bk_owner = -1;
static void forget_all(void) { u64 v; __asm__ volatile("mov %%cr3, %0\n mov %0, %%cr3" : "=r"(v) :: "memory"); }
void tlb_catch_up(struct cpu *c) { struct mm *m = c->mm; u64 g = m ? __atomic_load_n(&m->tgen, __ATOMIC_SEQ_CST) : 0; forget_all(); if (m) __atomic_store_n(&c->tseen, g, __ATOMIC_RELEASE); }
void flush_poll(struct cpu *c) {
    u32 r = __atomic_load_n(&c->flush_req, __ATOMIC_ACQUIRE);
    if (r != c->flush_done) { tlb_catch_up(c); __atomic_store_n(&c->flush_done, r, __ATOMIC_RELEASE); }
}
int lk_try(lk_t *l) { return !l->v && !__atomic_exchange_n(&l->v, 1, __ATOMIC_ACQUIRE); }
void lk(lk_t *l) { u64 t = 0, sum = 0; for (u32 w = 1; !lk_try(l);) { if (w >= 32) { if (!t) t = rdtsc(); waited(&t, &sum); } flush_poll(cpu()); for (u32 k = 0; k < w; k++) cpu_pause(); if (w < 32) w *= 2; } }
int bkl_mine(void) { return bk_owner == cpu()->id; }
void bkl_lock(void) {
    // First come isn't first served: that gets slow the moment one of the waiters is asleep under a hypervisor. Whoever has waited far too long goes next.
    struct cpu *c = cpu(); int me = c->id; u64 t = 0, sum = 0;
    for (u32 n = 0, w = 1;; n++) {
        if (n > 300) { if (!t) t = rdtsc(); waited(&t, &sum); }
        int h = bk_hungry;
        if (!bk && (h < 0 || h == me) && !__atomic_exchange_n(&bk, 1, __ATOMIC_ACQUIRE)) { if (h == me) bk_hungry = -1; break; }
        flush_poll(c); for (u32 k = 0; k < w; k++) cpu_pause();
        if (w < 32) w *= 2;
        if (n > 300 && h < 0) { int none = -1; __atomic_compare_exchange_n(&bk_hungry, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); }
    }
    bk_owner = me;
}
void bkl_unlock(void) { bk_owner = -1; __atomic_store_n(&bk, 0, __ATOMIC_RELEASE); }
void bkl_breath(void) { IO_OPEN(); for (int k = 0; k < 8; k++) cpu_pause(); IO_CLOSE(); }

// Two CPUs can be asking for this at the same time, so everybody keeps answering while they wait.
static void nudge(u64 set) {
    struct cpu *me = cpu(); u32 want[MAXCPU];
    for (u64 s = set; s; s &= s - 1) { int i = __builtin_ctzll(s); want[i] = __atomic_add_fetch(&g_cpu[i].flush_req, 1, __ATOMIC_SEQ_CST); ipi(g_cpu[i].apic, VEC_FLUSH); }
    for (u64 s = set; s; s &= s - 1) { int i = __builtin_ctzll(s); while ((int)(__atomic_load_n(&g_cpu[i].flush_done, __ATOMIC_ACQUIRE) - want[i]) < 0) { flush_poll(me); cpu_pause(); } }
}
// Everyone who might have this mm's translations cached drops them, now. Caller holds the mm.
void tlb_flush_mm(struct mm *m, u64 a, u64 b) {
    struct cpu *me = cpu();
    if (me->mm == m) {
        if (b - a <= 32 * PG_SZ) for (; a < b; a += PG_SZ) __asm__ volatile("invlpg (%0)" :: "r"(a) : "memory");
        else tlb_catch_up(me);
    }
    nudge(__atomic_load_n(&m->cpus, __ATOMIC_SEQ_CST) & ~(1ull << me->id));
}
// Unmapping needn't stop anyone. Each CPU drops the lot on its way out of the kernel, and the pages wait until the last one has: tgen counts the removals, tseen is how far a CPU has got.
u64 tlb_late(struct mm *m, u64 gen) { u64 l = 0; for (u64 s = __atomic_load_n(&m->cpus, __ATOMIC_SEQ_CST); s; s &= s - 1) { int i = __builtin_ctzll(s); if (__atomic_load_n(&g_cpu[i].tseen, __ATOMIC_ACQUIRE) < gen) l |= 1ull << i; } return l; }
void tlb_shove(struct mm *m, u64 gen) { struct cpu *me = cpu(); if (me->mm == m && me->tseen < gen) tlb_catch_up(me); nudge(tlb_late(m, gen) & ~(1ull << me->id)); }
void tlb_all(void) { u64 s = 0; for (int i = 0; i < g_ncpu; i++) if (g_cpu[i].online) s |= 1ull << i; tlb_catch_up(cpu()); nudge(s & ~(1ull << cpu()->id)); }      // the kernel's own addresses, everywhere
void cpu_kick(int id) { if (id != cpu()->id) ipi(g_cpu[id].apic, VEC_RESCHED); }

// ---- tables
static void gate(int n, u64 h, int ist, int dpl) {
    idt[n] = (struct idte){ (u16)h, SEL_KCODE, (u8)ist, (u8)(0x8E | dpl << 5), (u16)(h >> 16), (u32)(h >> 32), 0 };
}
static void load_tables(struct cpu *c) {
    // Same selectors as Linux: Wine and friends hard-code 0x23, 0x2B and 0x33.
    u64 *g = c->gdt;
    g[2] = 0x00AF9B000000FFFFull; g[3] = 0x00CF93000000FFFFull;
    g[4] = 0x00CFFB000000FFFFull; g[5] = 0x00CFF3000000FFFFull; g[6] = 0x00AFFB000000FFFFull;
    u64 b = (u64)&c->tss, l = sizeof c->tss - 1;
    g[8] = l | (b & 0xFFFFFF) << 16 | 0x89ull << 40 | (b >> 24 & 0xFF) << 56; g[9] = b >> 32;
    c->tss.ist[0] = (u64)&dfstack[c->id][8192];
    c->tss.iomap = sizeof c->tss;
    struct dtr gd = { sizeof c->gdt - 1, (u64)g }, id = { sizeof idt - 1, (u64)idt };
    __asm__ volatile("lgdt %0\n lidt %1\n push %2\n lea 1f(%%rip), %%rax\n push %%rax\n lretq\n 1: mov %3, %%ds\n mov %3, %%es\n mov %3, %%ss\n mov %4, %%fs\n mov %4, %%gs\n ltr %5"
                     :: "m"(gd), "m"(id), "i"(SEL_KCODE), "r"(SEL_KDATA), "r"(0), "r"((u16)0x40) : "rax", "memory");
    wrmsr(0xC0000101, (u64)c); wrmsr(0xC0000102, 0);
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 0x801);
    wrmsr(0xC0000081, (u64)(SEL_UCODE32) << 48 | (u64)SEL_KCODE << 32);
    wrmsr(0xC0000082, (u64)syscall_entry);
    wrmsr(0xC0000084, 0x47700);
    wrmsr(0x277, 0x0007040600070106ull);
    u64 r; __asm__ volatile("mov %%cr0, %0" : "=r"(r)); r = (r & ~0xCull) | 0x10022; __asm__ volatile("mov %0, %%cr0" :: "r"(r));
    u32 a, bb, cc, d; cpuid(1, 0, &a, &bb, &cc, &d);
    __asm__ volatile("mov %%cr4, %0" : "=r"(r)); r |= 0x680 | (cc >> 26 & 1 ? 1 << 18 : 0); u32 x7, y7; cpuid(7, 0, &x7, &g_fsgs, &y7, &y7); g_fsgs &= 1; if (g_fsgs) r |= 1 << 16; __asm__ volatile("mov %0, %%cr4" :: "r"(r));
    if (cc >> 26 & 1) {
        cpuid(13, 0, &a, &bb, &cc, &d);
        u64 want = a & 0xE7; if (!(want & 4)) want &= 3; if ((want & 0xE0) != 0xE0) want &= 7;
        __asm__ volatile("xsetbv" :: "c"(0), "a"((u32)want), "d"(0));
        cpuid(13, 0, &a, &bb, &cc, &d);
        g_xmask = want; g_xsize = bb;
        cpuid(13, 1, &a, &bb, &cc, &d); g_xopt = a & 1;       // skips the parts nobody touched
    }
}
__attribute__((target("no-sse"))) void fpu_save(void *a) {
    if (g_xopt) __asm__ volatile("xsaveopt64 (%0)" :: "r"(a), "a"((u32)g_xmask), "d"(0) : "memory");
    else if (g_xmask) __asm__ volatile("xsave64 (%0)" :: "r"(a), "a"((u32)g_xmask), "d"(0) : "memory");
    else __asm__ volatile("fxsave64 (%0)" :: "r"(a) : "memory");
}
__attribute__((target("no-sse"))) void fpu_load(const void *a) {
    if (g_xmask) __asm__ volatile("xrstor64 (%0)" :: "r"(a), "a"((u32)g_xmask), "d"(0) : "memory");
    else __asm__ volatile("fxrstor64 (%0)" :: "r"(a) : "memory");
}

void lapic_nmi(u8 id) { ipi(id, 0x400); }
// Nothing may knock while the kernel gets replaced, and whatever we were in the middle of answering counts as answered.
void lapic_hush(void) { lw(0x320, 0x10000); lw(0x380, 0); lw(0x340, 0x10000); for (int i = 0; i < 24; i++) ioapic_mask_irq((u8)i, 1); for (int k = 0; k < 256; k++) { u32 b = 0; for (u32 o = 0x100; o < 0x180; o += 16) b |= lr(o); if (!b) break; lw(0xB0, 0); } }
static void lapic_on(void) {
    wrmsr(0x1B, rdmsr(0x1B) | 1 << 11);
    lw(0x80, 0); lw(0xF0, 0x1FF); lw(0x3E0, 3); lw(0x380, 0); lw(0x320, VEC_TIMER);
    cpu()->timer_at = FOREVER;
}
void cpu_init_bsp(void) {
    struct cpu *c = &g_cpu[0];
    c->self = c; c->online = 1; void mem_percpu(void);
    for (int i = 0; i < 256; i++) gate(i, (u64)isr_stubs + (u64)i * 16, i == 8 || i == 2 ? 1 : 0, i == 3 || i == 4 || i == 0x80 ? 3 : 0);
    load_tables(c); mem_percpu(); guard_init(); guard_core(); guard_lock();
    timeout_init();
    u64 hz = tsc_hz() ? tsc_hz() : 3000000000ull;
    g_tsc0 = rdtsc(); g_tsc_mul = (u64)(((unsigned __int128)1000000000ull << 32) / hz);
    g_fpu_clean = pg_va(alloc_pages(2, A_ZERO));
    *(u16 *)g_fpu_clean = 0x37F; *(u32 *)(g_fpu_clean + 24) = 0x1F80;
}
void cpu_init_irq(void) {
    lap = P2V(acpi_get()->lapic_addr);
    apic_init();
    u64 lapic_measure(volatile u32 *init, volatile u32 *cnt); lw(0x3E0, 3); lw(0x320, 1 << 16 | VEC_TIMER); lap_hz = lapic_measure((u32 *)(lap + 0x380), (u32 *)(lap + 0x390));
    g_cpu[0].apic = lapic_id();
    lapic_on(); power_init();
}

NORETURN static void ap_main(u64 id) {
    struct cpu *c = &g_cpu[id];
    load_tables(c); guard_core();
    lapic_on(); power_core();
    c->apic = lapic_id();
    __atomic_store_n(&c->online, 1, __ATOMIC_SEQ_CST);
    while (g_ncpu <= (int)id) cpu_pause();      // counted, or nobody would send us anything
    idle_loop();
}
struct task *idle_task(int id);
void cpu_init_aps(void) {
    const struct acpi_info *ai = acpi_get();
    memcpy(P2V(0x8000), ap_tramp, (u64)(ap_tramp_end - ap_tramp));
    volatile u64 *pr = P2V(0x8F00);
    for (int i = 0; i < ai->cpu_count && g_ncpu < MAXCPU; i++) {
        u8 id = ai->cpu_lapic_id[i];
        if (id == g_cpu[0].apic) continue;
        struct cpu *c = &g_cpu[g_ncpu];
        c->self = c; c->id = g_ncpu;
        c->idle = idle_task(g_ncpu); c->curt = c->idle;
        pr[0] = vmm_kernel_pml4(); pr[1] = (u64)c->idle->kstack + 32768 - 16; pr[2] = (u64)ap_main; pr[3] = (u64)c->id;
        lapic_send_init(id); delay_us(10000);
        for (int k = 0; k < 2 && !c->online; k++) { lapic_send_sipi(id, 8); u64 t = now_us() + (k ? 200000 : 2000); while (!c->online && now_us() < t) cpu_pause(); }
        if (c->online) g_ncpu++; else kprintf("[smp] CPU %u never answered\n", id);
    }
    kprintf("[smp] %d CPUs\n", g_ncpu); void guard_done(void); guard_done();
}

// ---- timers, one heap per CPU
static void th_set(struct cpu *c, int i, struct timer *t) { c->theap[i] = t; t->idx = i; }
static void th_up(struct cpu *c, int i) {
    struct timer *t = c->theap[i];
    while (i && c->theap[(i - 1) / 2]->at > t->at) { th_set(c, i, c->theap[(i - 1) / 2]); i = (i - 1) / 2; }
    th_set(c, i, t);
}
static void th_down(struct cpu *c, int i) {
    struct timer *t = c->theap[i];
    for (;;) {
        int k = i * 2 + 1;
        if (k >= c->tn) break;
        if (k + 1 < c->tn && c->theap[k + 1]->at < c->theap[k]->at) k++;
        if (c->theap[k]->at >= t->at) break;
        th_set(c, i, c->theap[k]); i = k;
    }
    th_set(c, i, t);
}
static void th_cut(struct cpu *c, struct timer *t) {
    int i = t->idx; t->cpu = 0;
    struct timer *l = c->theap[--c->tn];
    if (l == t) return;
    th_set(c, i, l); th_up(c, i); th_down(c, l->idx);
}
void timer_del(struct timer *t) {
    for (int k; (k = __atomic_load_n(&t->cpu, __ATOMIC_ACQUIRE));) {
        struct cpu *c = &g_cpu[k - 1]; lk(&c->tlk); int hit = t->cpu == k; if (hit) th_cut(c, t); ulk(&c->tlk);
        if (hit) return;
    }
    // It may be going off right now on the CPU it was on. sleep_done runs under that lock, so taking it once is enough to know it's over.
    if (t->was) { struct cpu *c = &g_cpu[t->was - 1]; lk(&c->tlk); ulk(&c->tlk); }
}
void timer_add(struct timer *t, u64 at) {
    timer_del(t);
    struct cpu *c = cpu(); lk(&c->tlk);
    if (c->tn == c->tcap) { c->tcap = c->tcap ? c->tcap * 2 : 64; c->theap = krealloc(c->theap, (u64)c->tcap * 8); }
    t->at = at; t->cpu = t->was = c->id + 1;
    th_set(c, c->tn, t); th_up(c, c->tn++); ulk(&c->tlk);
}
// Ending a sleep is quick and needs nobody. Everything else that goes off wants the big lock.
void timers_run(void) {
    void sleep_done(struct timer *t);
    struct cpu *c = cpu(); int big = bkl_mine(), took = 0;
    u64 n = now_ns();
    lk(&c->tlk);
    while (c->tn && c->theap[0]->at <= n) {
        struct timer *t = c->theap[0];
        if (t->fn == sleep_done) { th_cut(c, t); t->fn(t); continue; }
        if (!big) { ulk(&c->tlk); bkl_lock(); big = took = 1; lk(&c->tlk); continue; }
        th_cut(c, t); ulk(&c->tlk); t->fn(t); lk(&c->tlk);
    }
    ulk(&c->tlk);
    if (took) bkl_unlock();
}
static void rearm(void) {
    struct cpu *c = cpu();
    lk(&c->tlk); u64 at = c->tn ? c->theap[0]->at : FOREVER; ulk(&c->tlk);
    if (c->curt != c->idle && c->slice_end < at) at = c->slice_end;
    lapic_arm(at);
}

// ---- interrupts, with the hooks the BoltOS drivers install into
static irq_handler_t irqh[16][5], msih[16], ours[32];
static void nobody(struct registers *r) { (void)r; }
int word(const char *w);
int msi_new(irq_handler_t h) { static int n; if (n == 32 || word("nomsi")) return 0; ours[n] = word("mute") ? nobody : h; return 0x90 + n++; }       // a number of its own, for a device that can call us directly. 0x80 is taken, that's 32-bit programs
void irq_install(int i, irq_handler_t h) { if (i >= 0 && i < 16) irqh[i][0] = h; }
void irq_install_pci(int q, irq_handler_t h) {
    if (q < 0 || q >= 16) return;
    for (int i = 0; i < 5; i++) if (!irqh[q][i] || irqh[q][i] == h) { irqh[q][i] = h; break; }
    void pci_intx(int line); pci_intx(q); ioapic_route_pci_irq((u8)q, (u8)(32 + q));
}
void msi_install(u8 v, irq_handler_t h) { if (v >= MSI_VECTOR_BASE && v < MSI_VECTOR_BASE + 16) msih[v - MSI_VECTOR_BASE] = h; }
void irq_set_tick_hook(tick_hook_t h) { (void)h; }

void backtrace(u64 bp) {
    for (int i = 0; i < 24 && bp > PHYS_BASE && !(bp & 7); i++) {
        u64 *f = (u64 *)bp;
        if (f[1] < KERNEL_VBASE) break;
        kprintf("  [%lx]\n", f[1]);
        if (f[0] <= bp) break;
        bp = f[0];
    }
}

static int own_irq(u64 v) { return v == VEC_TIMER || v == VEC_RESCHED; }      // between CPUs and their clocks. No devices, no big lock
static void device_irq(struct registers *r) {
    int v = (int)r->int_no;
    struct cpu *c = cpu();
    c->irqs++; void krand_stir(u64); if (v != VEC_TIMER) krand_stir(rdtsc());
    if (v == VEC_TIMER) { c->timer_at = FOREVER; lapic_eoi(); dog(); power_tick(); timers_run(); return; }
    if (v == VEC_RESCHED) { lapic_eoi(); return; }
    if (v >= 32 && v < 48) { for (int i = 0; i < 5; i++) if (irqh[v - 32][i]) irqh[v - 32][i](r); }
    else if (v >= MSI_VECTOR_BASE && v < MSI_VECTOR_BASE + 16 && msih[v - MSI_VECTOR_BASE]) msih[v - MSI_VECTOR_BASE](r);
    else if (v >= 0x90 && v < 0xB0 && ours[v - 0x90]) ours[v - 0x90](r);
    void bottom_half(int v); bottom_half(v);
    lapic_eoi();
}

// From ring 0: an interrupt while idle or during disk I/O, or a fault on user memory.
void trap_kernel(struct registers *r) {
    if (r->int_no == 2) { nmi(r); return; }
    if (r->int_no == VEC_FLUSH) { flush_poll(cpu()); lapic_eoi(); return; }
    if (own_irq(r->int_no)) { device_irq(r); rearm(); return; }
    if (r->int_no >= 32) {
        if (bkl_mine()) die("interrupt under the lock", r);
        bkl_lock(); device_irq(r); rearm(); bkl_unlock();
        return;
    }
    u64 ip = r->rip, va = read_cr2();
    if (r->int_no == 14 && va < USER_TOP && cur && cur->mm && !cpu()->nofault) {
        struct task *t = cur; int had = bkl_mine(), w = (r->err_code >> 1) & 1;
        if (r->err_code & 16) die("the kernel tried to run a program's memory", r);
        if (g_smap && !(r->rflags & 1 << 18)) die("the kernel touched a program's memory without asking", r);
        if (cpu()->mheld || cpu()->mread) die("user memory touched with an address space locked", r);
        if (fault_quick(t->mm, va, w, 0)) return;
        if (!had) { bkl_lock(); if (!t->tail) { u64 n = now_ns(); t->utime += n - t->mark; t->mark = n; t->tail = 1; } }
        int e = mm_fault(t->mm, va, w, 0); if (!had) bkl_unlock();
        if (!e) return;
    }
    if (r->int_no == 14 || r->int_no == 13) {
        if (ip == (u64)uc_a) { r->rip = (u64)uc_abad; return; }
        if (ip == (u64)uc_b) { r->rip = (u64)uc_bbad; return; }
        if (ip == (u64)uz_a) { r->rip = (u64)uz_abad; return; }
        if (ip == (u64)uz_b) { r->rip = (u64)uz_bbad; return; }
        if (ip >= (u64)ua_a && ip < (u64)uend) { r->rip = (u64)ua_bad; return; }
    }
    die("fault in the kernel", r);
}

static void leave(struct registers *r, int insys) {
    struct task *t = cur;
    for (;;) {
        if (t->resched || cpu()->resched) { t->resched = 0; cpu()->resched = 0; sched_yield_now(); continue; }
        if (sig_waiting(t) || t->restoremask) { sig_deliver(r, insys); insys = 0; if (t->resched) continue; }
        break;
    }
    if (t->tiret) { t->tiret = 0; r->int_no = 0x101; }        // the tracer moved things: sysret would lose rcx and r11
    if (t->flt) { t->p->minflt += t->flt; t->flt = 0; }
    t->tail = 0;
    u64 n = now_ns();
    t->stime += n - t->mark; cpu()->sys_ns += n - t->mark; t->mark = n;
    rearm();
}
static inline void tlb_exit(void) { struct cpu *c = cpu(); struct mm *m = c->mm; if (m && c->tseen != m->tgen) tlb_catch_up(c); }

// The way out for those without the big lock. Signals still need it, a turn for somebody else doesn't.
static void again(struct registers *r) { r->rax = r->err_code; r->rip -= 2; r->rcx = r->rip; }
static void tail(struct registers *r, int insys) {
    struct task *t = cur;
    for (;;) {
        if (sig_waiting(t) || t->restoremask || t->tiret) { bkl_lock(); leave(r, insys); bkl_unlock(); break; }
        if (!t->resched && !cpu()->resched) { t->tail = 0; u64 n = now_ns(); t->stime += n - t->mark; cpu()->sys_ns += n - t->mark; t->mark = n; rearm(); break; }
        t->resched = 0; cpu()->resched = 0; sched_yield_now();
    }
    if (insys && (long)r->rax == -ERESTART) again(r);      // another thread took the signal that woke us
}
void trap_user(struct registers *r) {
    if (r->int_no == 2) { nmi(r); return; }
    if (r->int_no == VEC_FLUSH) { flush_poll(cpu()); lapic_eoi(); return; }
    u64 va = read_cr2();
    struct task *t = cur;
    if (r->int_no == 14 && fault_quick(t->mm, va, (r->err_code >> 1) & 1, (r->err_code >> 4) & 1)) { t->flt++; tlb_exit(); return; }
    if (own_irq(r->int_no)) {
        t->regs = r; t->insys = 0; u64 n = now_ns(); t->utime += n - t->mark; t->mark = n;
        device_irq(r); if (n >= cpu()->slice_end) t->resched = 1;
        tail(r, 0); tlb_exit(); return;
    }
    bkl_lock();
    t->regs = r; t->insys = 0;
    u64 n = now_ns();
    t->utime += n - t->mark; t->mark = n;
    if (r->int_no == 0x80 && t->sec) proc_exit(SIGSYS);        // no side doors
    if (r->int_no == 0x80) { long old_call(struct registers *); r->rax = (u64)old_call(r); }
    else if (r->int_no >= 32) {
        device_irq(r);
        if (n >= cpu()->slice_end) t->resched = 1;
    } else switch (r->int_no) {
        case 14: {
            t->p->minflt++;
            long e = mm_fault(t->mm, va, (r->err_code >> 1) & 1, (r->err_code >> 4) & 1);
            if (e) {
                if (g_trace) kprintf("[%d %s] segv %lx rip %lx err %lx\n", t->tid, t->comm, va, r->rip, r->err_code);
                if (e == -ENOMEM) break;           // it'll ask again, or it's on its way out
                t->err_no = (int)r->err_code;
                sig_fault(e == -EIO ? SIGBUS : SIGSEGV, e == -EIO ? 2 : e == -EACCES ? 2 : 1, va, r);
            }
            break;
        }
        case 0:  sig_fault(SIGFPE, 1, r->rip, r); break;
        case 1:  r->rflags &= ~0x100ull; sig_fault(SIGTRAP, 2, r->rip, r); break;
        case 3:  sig_fault(SIGTRAP, 0x80, 0, r); break;
        case 6:  { struct vma v; int ok = vma_look(t->mm, r->rip, &v); if (g_trace) kprintf("[%d %s] bad opcode at %lx (%s+%lx)\n", t->tid, t->comm, r->rip, ok && v.file && v.file->d ? v.file->d->name : "?", ok ? r->rip - v.start + v.off : 0); } sig_fault(SIGILL, 2, r->rip, r); break;
        case 16: case 19: sig_fault(SIGFPE, 7, r->rip, r); break;
        case 17: sig_fault(SIGBUS, 1, va, r); break;
        case 13: if (guard_umip(r)) break;          // fall through
        default: t->err_no = (int)r->err_code; if (g_trace) kprintf("[%d %s] trap %lu err %lx at %lx\n", t->tid, t->comm, r->int_no, r->err_code, r->rip); sig_fault(SIGSEGV, 0x80, 0, r); break;
    }
    leave(r, 0);
    bkl_unlock(); tlb_exit();
}

// Questions that need nobody else to stand still.
static int quick(struct registers *r) {
    struct task *t = cur; extern int g_ktrace; long v;
    if (t->trp || g_ktrace || g_trace || (t->sec && !sec_ok(r))) return 0;
    switch (r->rax) {
    case 24: if (runnable()) return 0; v = 0; break;
    case 39: v = t->p->upid; break;
    case 102: v = uid_in(t->p->uid); break; case 104: v = gid_in(t->p->gid); break; case 107: v = uid_in(t->p->euid); break; case 108: v = gid_in(t->p->egid); break;
    case 186: v = t->utid; break;
    case 110: if (!(v = t->p->ppc)) return 0; break;
    case 0: t->regs = r; t->insys = 1; if (!rd_quick(r, &v) && !pp_quick(r, &v)) return 0; break;
    case 1: t->regs = r; t->insys = 1; if (!pp_quick(r, &v)) return 0; break;
    case 17: t->regs = r; t->insys = 1; if (!rd_quick(r, &v)) return 0; break;
    case 2: case 257: t->regs = r; t->insys = 1; if (!op_quick(r, &v)) return 0; break;
    case 3: t->regs = r; t->insys = 1; if (!cl_quick((int)r->rdi, &v)) return 0; break;
    case 9: case 10: case 11: case 12: case 28: if (!mm_quick(r, &v)) return 0; break;
    case 202: { int op = (int)r->rsi & 127; if (!(r->rsi & 128) || op > 10 || op == 2) return 0; t->regs = r; t->insys = 1; v = do_futex(r->rdi, (int)r->rsi, (u32)r->rdx, r->r10, r->r8, (u32)r->r9); t->redo = 0; break; }
    case 4: case 5: case 6: case 262: t->regs = r; t->insys = 1; if (!st_quick(r, &v)) return 0; break;
    default: return 0;
    }
    r->rax = (u64)v; return 1;
}
int syscall_c(struct registers *r) {
    struct task *t = cur;
    if (quick(r)) { if (t->tail || t->resched) tail(r, 1); goto out; }
    bkl_lock();
    t->regs = r; t->insys = 1;
    u64 n = now_ns();
    t->utime += n - t->mark; t->mark = n;
    if ((t->trp && pt_enter(r)) || (t->sec && sec_enter(r))) { } else r->rax = (u64)sys_dispatch(r);
    t->redo = 0;
    if (t->trp) pt_leave();
    timers_run();
    leave(r, 1);
    bkl_unlock();
    if ((long)r->rax == -ERESTART) again(r);
out:
    tlb_exit();
    return r->int_no == 0x100 && r->rcx == r->rip && r->r11 == r->rflags && r->rip < USER_TOP && r->cs == SEL_UCODE && !(r->rflags & 0x10100);
}
void fork_tail(struct registers *r) { arrive(); if (!bkl_mine()) bkl_lock(); cur->regs = r; cur->mark = now_ns(); leave(r, 0); bkl_unlock(); tlb_exit(); }
NORETURN void kthread_tail(void) { arrive(); bkl_lock(); cur->kfn(cur->karg); task_exit(0); }

// How long a CPU has had nothing to do, the nap it's having right now included.
u64 idle_time(int i) {
    struct cpu *c = &g_cpu[i];
    for (;; cpu_pause()) { u32 s = __atomic_load_n(&c->nseq, __ATOMIC_ACQUIRE); u64 id = c->idle_ns, at = c->napat, n = now_ns(); __atomic_thread_fence(__ATOMIC_ACQUIRE); if (!(s & 1) && s == c->nseq) return at && n > at ? id + n - at : id; }
}
NORETURN void idle_loop(void) {
    struct cpu *c = cpu();
    c->curt = c->idle;
    for (;;) {
        timers_run();
        sched();
        // If the last nap was short, the next piece of work is probably close: watch for it awake before going to sleep.
        u64 t0 = now_ns(); int spin = c->nap < 300000, two = 2;
        __atomic_store_n(&c->idling, spin ? 2 : 1, __ATOMIC_SEQ_CST);
        if (runnable()) { c->idling = 0; continue; }      // it came in before we said we were free
        c->napat = t0;
        rearm();
        // Nothing to do is a good time to wash some pages.
        while (c->nzed < 32 && c->idling && g_free_pages > g_memhigh * 2) { flush_poll(c); if (zstock(c, c->nzed + 1) < 1) break; }
        if (spin) {
            __asm__ volatile("sti");
            while (__atomic_load_n(&c->idling, __ATOMIC_ACQUIRE) == 2 && now_ns() < t0 + 40000) cpu_pause();
            __asm__ volatile("cli");
            __atomic_compare_exchange_n(&c->idling, &two, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
        }
        if (__atomic_load_n(&c->idling, __ATOMIC_ACQUIRE) == 1) {
            u64 left = c->tn ? c->theap[0]->at : FOREVER, t1 = now_ns(); left = left > t1 ? left - t1 : 0;       // sleep as deep as the last nap and the next alarm suggest
            if (!power_nap(&c->idling, MIN(left, c->nap * 2))) __asm__ volatile("sti; hlt; cli" ::: "memory");
            else __asm__ volatile("sti; nop; cli" ::: "memory");
        }
        c->nap = now_ns() - t0; __atomic_add_fetch(&c->nseq, 1, __ATOMIC_SEQ_CST); c->idle_ns += c->nap; c->napat = 0; __atomic_add_fetch(&c->nseq, 1, __ATOMIC_SEQ_CST); if (c->nap > 1000000) power_tick();
        c->idling = 0;
    }
}
void smp_reload_gs_base(void) {}
