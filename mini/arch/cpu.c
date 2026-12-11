#include <stdint.h>
#include "mini.h"
#include "kprintf.h"

#define ATTR_DEV   0
#define ATTR_WB    1
#define ATTR_NC    2
#define PTE_BLOCK  1ull
#define PTE_TABLE  3ull
#define PTE_AF     (1ull << 10)
#define PTE_ISH    (3ull << 8)
#define PTE_PXN    (1ull << 53)
#define PTE_UXN    (1ull << 54)
#define PTE_ATTR(i) ((uint64_t)(i) << 2)

static uint64_t l1[512] __attribute__((aligned(4096)));
static uint64_t l2_ram[512] __attribute__((aligned(4096)));
static uint64_t l2_hi[2][512] __attribute__((aligned(4096)));

void mmu_enable(void);

// RAM past 2 GiB only gets mapped 2 MiB at a time, for what U-Boot left up there.
static int map_high(uint64_t base, uint64_t size) {
    uint64_t gb = base >> 30;
    if (!size || gb < 2 || gb > 3 || base + size > 0x100000000ull) return -1;
    for (uint64_t a = base & ~0x1FFFFFull; a < base + size; a += 0x200000ull) {
        uint64_t *t = l2_hi[(a >> 30) - 2];
        t[(a >> 21) & 511] = a | PTE_BLOCK | PTE_AF | PTE_ISH | PTE_ATTR(ATTR_WB) | PTE_PXN | PTE_UXN;
        l1[a >> 30] = (uint64_t)(uintptr_t)t | PTE_TABLE;
    }
    return 0;
}

int mmu_map_fb(uint64_t base, uint64_t size) {
    if (map_high(base, size) != 0) return -1;
    __asm__ volatile("dsb ishst\ntlbi vmalle1is\ndsb ish\nisb" ::: "memory");
    return 0;
}

void mmu_init(uint64_t dtb) {
    if (dtb >= 0x80000000ull && dtb < 0x100000000ull) {
        // Still uncached here, so the header's size can be read where U-Boot put it.
        const volatile uint8_t *h = (const volatile uint8_t *)(uintptr_t)dtb;
        uint64_t n = ((uint64_t)h[4] << 24) | ((uint64_t)h[5] << 16) | ((uint64_t)h[6] << 8) | h[7];
        map_high(dtb, n && n < 0x200000 ? n : 0x10000);
    }
    l1[0] = 0x00000000ull | PTE_BLOCK | PTE_AF | PTE_ATTR(ATTR_DEV) | PTE_PXN | PTE_UXN;
    l1[1] = (uint64_t)(uintptr_t)l2_ram | PTE_TABLE;
    for (int i = 0; i < 512; i++) {
        uint64_t pa = 0x40000000ull + (uint64_t)i * 0x200000ull;
        int attr = ATTR_WB;
        if (pa >= MINI_DMA_BASE && pa < MINI_DMA_BASE + MINI_DMA_SIZE) attr = ATTR_NC;
        if (pa >= MINI_LOG_BASE && pa < MINI_LOG_BASE + MINI_LOG_SIZE) attr = ATTR_NC;
        l2_ram[i] = (i == 0) ? 0 : (pa | PTE_BLOCK | PTE_AF | PTE_ISH | PTE_ATTR(attr));
    }
    mmu_enable();
}

void mmu_enable(void) {

    uint64_t mair = (0x04ull << (8 * ATTR_DEV)) |
                    (0xFFull << (8 * ATTR_WB))  |
                    (0x44ull << (8 * ATTR_NC));
    uint64_t tcr  = 32ull
                  | (1ull << 8)
                  | (1ull << 10)
                  | (3ull << 12)
                  | (0ull << 14)
                  | (1ull << 23);
    __asm__ volatile(
        "msr mair_el1, %0\n"
        "msr tcr_el1, %1\n"
        "msr ttbr0_el1, %2\n"
        "dsb ish\n"
        "tlbi vmalle1\n"
        "dsb ish\n"
        "ic iallu\n"
        "isb\n"
        :: "r"(mair), "r"(tcr), "r"((uint64_t)(uintptr_t)l1) : "memory");
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1ull << 0) | (1ull << 2) | (1ull << 12);
    sctlr &= ~((1ull << 1) | (1ull << 19));
    __asm__ volatile("msr sctlr_el1, %0\nisb" :: "r"(sctlr) : "memory");
}

static uint64_t l1_user[512] __attribute__((aligned(4096)));
static uint64_t l2_user[512] __attribute__((aligned(4096)));

uint64_t mmu_user_table(const uint64_t *base, const uint64_t *size, int n) {
    for (int i = 0; i < 512; i++) { l1_user[i] = l1[i]; l2_user[i] = l2_ram[i]; }
    l1_user[1] = (uint64_t)(uintptr_t)l2_user | PTE_TABLE;
    for (int w = 0; w < n; w++)
        for (uint64_t a = base[w]; a < base[w] + size[w]; a += 0x200000ull) {
            uint64_t i = (a - 0x40000000ull) >> 21;
            if (a >= 0x40000000ull && i > 0 && i < 512 && l2_user[i]) l2_user[i] |= 1ull << 6;
        }
    __asm__ volatile("dsb ish" ::: "memory");
    return (uint64_t)(uintptr_t)l1_user;
}

void mmu_use(uint64_t ttbr0) {
    if (!ttbr0) ttbr0 = (uint64_t)(uintptr_t)l1;
    __asm__ volatile("dsb ish\nmsr ttbr0_el1, %0\nisb\ntlbi vmalle1\ndsb nsh\nic iallu\ndsb nsh\nisb"
                     :: "r"(ttbr0) : "memory");
}

volatile uint32_t mini_heap_lock[16] __attribute__((aligned(64)));
extern uint8_t secondary_stacks[];
uint8_t secondary_stacks[4 * 0x40000] __attribute__((aligned(16)));
void secondary_start(void);
int board_cpu_on(int cpu, uint64_t entry, uint64_t ctx);

typedef struct {
    void (*volatile fn)(void *);
    void *volatile arg;
    volatile uint32_t seq;
    volatile int wanted;
} __attribute__((aligned(64))) post_t;
typedef struct {
    volatile uint32_t done;
    volatile int up;
} __attribute__((aligned(64))) ack_t;
static post_t post[4];
static ack_t  ack[4];
static int    pooled[4];

void secondary_main(uint64_t cpu) {
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    if (cpu >= 4) for (;;) __asm__ volatile("wfe");
    __atomic_store_n(&ack[cpu].up, 1, __ATOMIC_RELEASE);
    __asm__ volatile("sev");
    uint32_t seen = 0;
    for (;;) {
        uint32_t q;
        while ((q = __atomic_load_n(&post[cpu].seq, __ATOMIC_ACQUIRE)) == seen) __asm__ volatile("wfe");
        seen = q;
        __asm__ volatile("isb" ::: "memory");
        post[cpu].fn(post[cpu].arg);
        __atomic_store_n(&ack[cpu].done, seen, __ATOMIC_RELEASE);
        __asm__ volatile("dsb ish\nsev" ::: "memory");
    }
}

void cores_init(void) {
    for (int c = 1; c < 4; c++) {
        if (board_cpu_on(c, (uint64_t)(uintptr_t)secondary_start, (uint64_t)c) != 0) continue;
        uint64_t end = now_ms() + 200;
        while (!__atomic_load_n(&ack[c].up, __ATOMIC_ACQUIRE) && now_ms() < end) __asm__ volatile("yield");
        pooled[c] = ack[c].up;
    }
    int n = 0;
    for (int c = 1; c < 4; c++) n += pooled[c];
    kprintf("[ok] %d more core%s waiting for work (MPIDR %lx, %lx, %lx)\n", n, n == 1 ? "" : "s",
            (unsigned long)board_cpu_mpidr(1), (unsigned long)board_cpu_mpidr(2), (unsigned long)board_cpu_mpidr(3));
}

static int post_job(int cpu, void (*fn)(void *), void *arg) {
    if (cpu < 1 || cpu > 3 || !pooled[cpu] || core_busy(cpu)) return -1;
    post[cpu].fn = fn; post[cpu].arg = arg;
    __atomic_store_n(&post[cpu].seq, post[cpu].seq + 1, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish\nsev" ::: "memory");
    return 0;
}

int core_pooled(int cpu) { return cpu >= 1 && cpu <= 3 && pooled[cpu]; }
int core_busy(int cpu) {
    if (!core_pooled(cpu)) return 1;
    return __atomic_load_n(&ack[cpu].done, __ATOMIC_ACQUIRE) != post[cpu].seq;
}
int core_wanted(int cpu) { return cpu >= 1 && cpu <= 3 && post[cpu].wanted; }
int core_run(int cpu, void (*fn)(void *), void *arg) {
    if (core_wanted(cpu)) return -1;
    return post_job(cpu, fn, arg);
}

int cpu_start(int cpu, void (*fn)(void *), void *arg) {
    if (!core_pooled(cpu)) return -1;
    post[cpu].wanted = 1;
    uint64_t end = now_ms() + 3000;
    while (core_busy(cpu) && now_ms() < end) __asm__ volatile("yield");
    post[cpu].wanted = 0;
    return post_job(cpu, fn, arg);
}

static uint32_t dma_used;
void *dma_alloc(uint32_t size, uint32_t align) {
    if (align < 64) align = 64;
    uint32_t at = (dma_used + align - 1) & ~(align - 1);
    if (at + size > MINI_DMA_SIZE) panic("dma pool exhausted");
    dma_used = at + size;
    uint8_t *p = (uint8_t *)(uintptr_t)(MINI_DMA_BASE + at);
    for (uint32_t i = 0; i < size; i++) p[i] = 0;
    return p;
}

struct frame {
    uint64_t x[31];
    uint64_t elr, spsr, fpsr, fpcr, pad;
};

void irq_dispatch(void);

static const char *ec_name(uint32_t ec) {
    switch (ec) {
    case 0x00: return "unknown instruction";
    case 0x07: return "FP/SIMD trapped";
    case 0x15: return "SVC";
    case 0x21: return "instruction abort";
    case 0x22: return "PC alignment";
    case 0x25: return "data abort";
    case 0x26: return "SP alignment";
    case 0x2F: return "SError";
    case 0x3C: return "BRK";
    default:   return "exception";
    }
}

volatile uint64_t g_loop_ms;
extern uint8_t __stack_top[];

// Where the interrupted code was, and who called it: x29 chains the frames up the boot stack
static void stall_say(struct frame *f, const char *what, uint64_t ms) {
    kprintf("[stall] %s for %lu ms: pc %lx lr %lx, called from", what, (unsigned long)ms, f->elr, f->x[30]);
    uint64_t lo = (uint64_t)(uintptr_t)f, hi = (uint64_t)(uintptr_t)__stack_top, fp = f->x[29];
    if (hi - lo <= 0x100000)
        for (int i = 0; i < 10 && fp > lo && fp + 16 <= hi && !(fp & 7); i++) {
            const uint64_t *p = (const uint64_t *)(uintptr_t)fp;
            kprintf(" %lx", p[1]);
            if (p[0] <= fp) break;
            fp = p[0];
        }
    kprintf("\n");
}

void trap(struct frame *f, uint64_t kind) {
    if (kind == 1) {
        irq_dispatch();
        static uint64_t told;
        uint64_t t = now_ms();
        if (g_loop_ms && t - g_loop_ms > 6000 && t - told > 6000) {
            told = t;
            stall_say(f, "the main loop hasn't run", t - g_loop_ms);
        }
        // the 4 Pro has no serial wire to watch, so a boot that goes quiet says where it is
        uint64_t quiet = t - klog_quiet_since();
        if (g_plat == PLAT_A733 && !g_loop_ms && quiet > 3000 && t - told > 3000) {
            told = t;
            stall_say(f, "the boot has been quiet", quiet);
        }
        return;
    }
    int lx_trap(void *frame, uint64_t kind);
    if (lx_trap(f, kind)) return;
    uint64_t esr, far;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    uint32_t ec = (uint32_t)(esr >> 26) & 0x3F;
    kprintf("\n*** %s (kind %lu, ESR %lx: %s)\n", kind == 3 ? "SError" : "CPU fault",
            kind, esr, ec_name(ec));
    kprintf("    pc  %lx   far %lx   spsr %lx\n", f->elr, far, f->spsr);
    kprintf("    lr  %lx   sp  %lx\n", f->x[30], (uint64_t)(uintptr_t)(f + 1));
    for (int i = 0; i < 30; i += 3)
        kprintf("    x%-2d %016lx  x%-2d %016lx  x%-2d %016lx\n",
                i, f->x[i], i + 1, f->x[i + 1], i + 2, f->x[i + 2]);
    panic("unrecoverable exception");
}

static uintptr_t gicd, gicc;
static int gic3;
static uintptr_t gicr;
#define GICR_V3  gicr
#define GICR_SGI (gicr + 0x10000u)
#define GICD_CTLR        0x000
#define GICD_TYPER       0x004
#define GICD_ISENABLER   0x100
#define GICD_ICENABLER   0x180
#define GICD_IPRIORITYR  0x400
#define GICD_ITARGETSR   0x800
#define GICC_CTLR        0x00
#define GICC_PMR         0x04
#define GICC_BPR         0x08
#define GICC_IAR         0x0C
#define GICC_EOIR        0x10

// This core's redistributor: the frame whose GICR_TYPER affinity is our MPIDR.
static uintptr_t gicr_mine(uintptr_t base) {
    uint64_t mp;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mp));
    uint32_t aff = (uint32_t)(mp & 0xFFFFFFu) | (uint32_t)((mp >> 32) & 0xFFu) << 24;
    for (int i = 0; i < 64; i++) {
        uintptr_t f = base + (uintptr_t)i * 0x20000u;
        uint64_t typer = r32(f + 0x08) | (uint64_t)r32(f + 0x0C) << 32;
        if ((uint32_t)(typer >> 32) == aff) return f;
        if (typer & (1u << 4)) break;
    }
    return base;
}

static void gic3_init(void) {
    gicr = gicr_mine(gicc);
    w32(gicd + GICD_CTLR, 0);
    while (r32(gicd + GICD_CTLR) & (1u << 31)) { }
    int lines = ((r32(gicd + GICD_TYPER) & 0x1F) + 1) * 32;
    for (int i = 32; i < lines; i += 32) {
        w32(gicd + GICD_ICENABLER + i / 8, 0xFFFFFFFFu);
        w32(gicd + 0x080 + i / 8, 0xFFFFFFFFu);
    }
    for (int i = 32; i < lines; i += 4) w32(gicd + GICD_IPRIORITYR + i, 0xA0A0A0A0u);
    for (int i = 32; i < lines; i++) { w32(gicd + 0x6000 + 8 * (uintptr_t)i, 0); w32(gicd + 0x6004 + 8 * (uintptr_t)i, 0); }
    w32(gicd + GICD_CTLR, (1u << 4) | (1u << 1) | 1u);
    while (r32(gicd + GICD_CTLR) & (1u << 31)) { }
    w32(GICR_V3 + 0x14, r32(GICR_V3 + 0x14) & ~(1u << 1));
    while (r32(GICR_V3 + 0x14) & (1u << 2)) { }
    w32(GICR_SGI + 0x080, 0xFFFFFFFFu);
    for (int i = 0; i < 32; i += 4) w32(GICR_SGI + 0x400 + (uintptr_t)i, 0xA0A0A0A0u);
    uint64_t sre;
    __asm__ volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));
    __asm__ volatile("msr S3_0_C12_C12_5, %0\nisb" :: "r"(sre | 1));
    __asm__ volatile("msr S3_0_C4_C6_0, %0" :: "r"(0xF0ull));
    __asm__ volatile("msr S3_0_C12_C12_3, %0" :: "r"(0ull));
    __asm__ volatile("msr S3_0_C12_C12_7, %0\nisb" :: "r"(1ull));
}

void gic_init(uintptr_t dist, uintptr_t cpu, int v3) {
    gicd = dist; gicc = cpu;
    gic3 = v3;
    if (gic3) { gic3_init(); return; }
    w32(gicd + GICD_CTLR, 0);
    int lines = ((r32(gicd + GICD_TYPER) & 0x1F) + 1) * 32;
    for (int i = 32; i < lines; i += 32) w32(gicd + GICD_ICENABLER + i / 8, 0xFFFFFFFFu);
    for (int i = 0; i < lines; i += 4) w32(gicd + GICD_IPRIORITYR + i, 0xA0A0A0A0u);
    for (int i = 32; i < lines; i += 4) w32(gicd + GICD_ITARGETSR + i, 0x01010101u);
    w32(gicd + GICD_CTLR, 1);
    w32(gicc + GICC_PMR, 0xF0);
    w32(gicc + GICC_BPR, 0);
    w32(gicc + GICC_CTLR, 1);
}

void gic_enable(int irq) {
    if (gic3 && irq < 32) w32(GICR_SGI + 0x100, 1u << irq);
    else w32(gicd + GICD_ISENABLER + (irq / 32) * 4, 1u << (irq % 32));
}

#define TIMER_PPI 27
volatile uint64_t g_ticks;
static uint64_t cnt_freq, cnt_per_tick;

static inline uint64_t cntvct(void) {
    uint64_t v; __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(v)); return v;
}

static void timer_arm(void) {
    __asm__ volatile("msr cntv_tval_el0, %0\nmsr cntv_ctl_el0, %1\nisb"
                     :: "r"(cnt_per_tick), "r"(1ull) : "memory");
}

void timer_init(void) {
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cnt_freq));
    if (!cnt_freq) cnt_freq = 24000000;
    cnt_per_tick = cnt_freq / 1000;
    gic_enable(TIMER_PPI);
    timer_arm();
}

static uint64_t freq(void) {
    if (!cnt_freq) __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cnt_freq));
    return cnt_freq ? cnt_freq : 24000000;
}
uint64_t now_us(void) { return cntvct() * 1000000ull / freq(); }
uint64_t now_ms(void) { return cntvct() * 1000ull / freq(); }
void delay_us(uint64_t us) { uint64_t t = now_us() + us; while (now_us() < t) __asm__ volatile("yield"); }
void delay_ms(uint64_t ms) { delay_us(ms * 1000); }

typedef void (*irq_fn)(void);
static irq_fn handlers[256];
void irq_register(int irq, irq_fn fn) { if (irq >= 0 && irq < 256) { handlers[irq] = fn; gic_enable(irq); } }

static void gic_disable(int irq) {
    if (gic3 && irq < 32) w32(GICR_SGI + 0x180, 1u << irq);
    else w32(gicd + GICD_ICENABLER + (irq / 32) * 4, 1u << (irq % 32));
}

void irq_dispatch(void) {
    int same = 0; uint32_t last = ~0u;
    for (;;) {
        uint64_t iar64 = 0;
        if (gic3) __asm__ volatile("mrs %0, S3_0_C12_C12_0" : "=r"(iar64));
        uint32_t iar = gic3 ? (uint32_t)iar64 : r32(gicc + GICC_IAR);
        uint32_t id = iar & 0x3FF;
        if (id >= 1020) return;
        // a line nobody quiets would keep this loop busy forever; say which one and shut it
        same = id == last ? same + 1 : 0; last = id;
        if (same == 200000) {
            kprintf("[irq] %u keeps firing and nothing quiets it; switching it off\n", id);
            gic_disable((int)id);
        }
        if (id == TIMER_PPI) {
            g_ticks++;
            timer_arm();
        } else if (id < 256 && handlers[id]) {
            handlers[id]();
        }
        if (gic3) __asm__ volatile("msr S3_0_C12_C12_1, %0" :: "r"((uint64_t)iar));
        else w32(gicc + GICC_EOIR, iar);
    }
}

static uint64_t wall_base_secs, wall_base_ms;
static int wall_known, tz_min;

int clock_known(void) { return wall_known; }
uint64_t clock_unix(void) { return wall_known ? wall_base_secs + (now_ms() - wall_base_ms) / 1000 : now_ms() / 1000; }
void clock_set_unix(uint64_t secs) { wall_base_secs = secs; wall_base_ms = now_ms(); wall_known = 1; }
int  clock_tz_minutes(void) { return tz_min; }
void clock_set_tz_minutes(int m) { tz_min = m; }

void clock_local(int *y, int *mo, int *d, int *h, int *mi, int *s, int *wday) {
    int64_t t = (int64_t)clock_unix() + (int64_t)tz_min * 60;
    int64_t days = t / 86400, rem = t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    if (h) *h = (int)(rem / 3600);
    if (mi) *mi = (int)(rem / 60 % 60);
    if (s) *s = (int)(rem % 60);
    if (wday) *wday = (int)((days + 4) % 7 + 7) % 7;
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t dd = doy - (153 * mp + 2) / 5 + 1;
    int64_t mm = mp < 10 ? mp + 3 : mp - 9;
    if (mm <= 2) yy++;
    if (y) *y = (int)yy;
    if (mo) *mo = (int)mm;
    if (d) *d = (int)dd;
}
