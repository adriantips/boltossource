#include <stdint.h>
#include "sched.h"
#include "vmm.h"
#include "kheap.h"
#include "string.h"
#include "gdt.h"
#include "proc.h"
#include "vmm.h"

#define MAXT    16
#define KSTACK  65536

typedef struct {
    uint64_t     rsp;
    uint64_t     cr3;
    uint64_t     kstack_top;
    void        *kstack;
    struct proc *proc;
    int          used;
    int          zombie;
    int          kill_req;
    uint64_t     ticks;
    uint64_t     last_run;
    char         name[16];
    _Alignas(16) uint8_t fxarea[512];
} kthread_t;

static void fpu_init_area(uint8_t *a) {
    memset(a, 0, 512);
    a[0] = 0x7F; a[1] = 0x03;
    a[24] = 0x80; a[25] = 0x1F;
}

static kthread_t th[MAXT];
static int       cur      = 0;
static int       enabled  = 0;
static uint64_t  nswitch  = 0;
static uint64_t  ticks    = 0;

extern uint64_t  syscall_kstack_top;

__attribute__((target("no-sse")))
void fpu_save_current(void) {
    __asm__ volatile("fxsave (%0)" :: "r"(th[cur].fxarea) : "memory");
}
__attribute__((target("no-sse")))
void fpu_restore_current(void) {
    __asm__ volatile("fxrstor (%0)" :: "r"(th[cur].fxarea) : "memory");
}

static int slot_alloc(void) {
    for (int i = 0; i < MAXT; i++) if (!th[i].used) return i;
    return -1;
}

void sched_init(void) {
    th[0].used = 1;
    th[0].cr3  = vmm_kernel_pml4();
    th[0].proc = 0;
    strncpy(th[0].name, "kmain", sizeof th[0].name);
    fpu_init_area(th[0].fxarea);
    cur = 0;
    irq_set_tick_hook(schedule);
    enabled = 1;
}

int sched_add(void (*entry)(void), const char *name) {
    int i = slot_alloc();
    if (i < 0) return -1;
    uint8_t *stack = (uint8_t *)kmalloc(KSTACK);
    if (!stack) return -1;

    uint64_t top = ((uint64_t)stack + KSTACK) & ~0xFull;
    struct registers *f = (struct registers *)(top - sizeof(struct registers));
    memset(f, 0, sizeof *f);
    f->rip    = (uint64_t)entry;
    f->cs     = 0x08;
    f->rflags = 0x202;
    f->rsp    = top - 8;
    f->ss     = 0x10;

    th[i].rsp        = (uint64_t)f;
    th[i].cr3        = vmm_kernel_pml4();
    th[i].kstack_top = top;
    th[i].kstack     = stack;
    th[i].proc       = 0;
    th[i].used       = 1;
    th[i].zombie = th[i].kill_req = 0;
    th[i].ticks = 0; th[i].last_run = ticks;
    fpu_init_area(th[i].fxarea);
    strncpy(th[i].name, name, sizeof th[i].name);
    return i;
}

int sched_add_user(uint64_t rip, uint64_t ustack_top, uint64_t cr3,
                   struct proc *p, const char *name) {
    int i = slot_alloc();
    if (i < 0) return -1;
    uint8_t *stack = (uint8_t *)kmalloc(KSTACK);
    if (!stack) return -1;

    uint64_t top = ((uint64_t)stack + KSTACK) & ~0xFull;
    struct registers *f = (struct registers *)(top - sizeof(struct registers));
    memset(f, 0, sizeof *f);
    f->rip    = rip;
    f->cs     = 0x23;
    f->rflags = 0x202;
    f->rsp    = ustack_top;
    f->ss     = 0x1B;

    th[i].rsp        = (uint64_t)f;
    th[i].cr3        = cr3;
    th[i].kstack_top = top;
    th[i].kstack     = stack;
    th[i].proc       = p;
    th[i].used       = 1;
    th[i].zombie = th[i].kill_req = 0;
    th[i].ticks = 0; th[i].last_run = ticks;
    fpu_init_area(th[i].fxarea);
    strncpy(th[i].name, name, sizeof th[i].name);
    return i;
}

static void reap(kthread_t *t) {
    if (t->kstack) { kfree(t->kstack); t->kstack = 0; }
    if (t->cr3 && t->cr3 != vmm_kernel_pml4()) vmm_free_address_space(t->cr3);
    if (t->proc) { kfree(t->proc); t->proc = 0; }
    t->cr3 = 0;
    t->zombie = 0;
}

struct registers *schedule(struct registers *r) {
    if (!enabled) return r;
    ticks++;
    if (th[cur].used) {
        th[cur].rsp = (uint64_t)r;
        th[cur].ticks++;
        th[cur].last_run = ticks;
    }

    int n = cur;
    for (int k = 0; k < MAXT; k++) {
        n = (n + 1) % MAXT;
        if (th[n].used) break;
    }
    if (n == cur && th[cur].used) return r;

    int prev = cur;
    cur = n;
    nswitch++;
    th[cur].last_run = ticks;
    vmm_switch(th[cur].cr3);
    if (th[cur].proc) {
        tss_set_rsp0(th[cur].kstack_top);
        syscall_kstack_top = th[cur].kstack_top;
    }
    for (int i = 0; i < MAXT; i++)
        if (th[i].zombie && i != cur && i != prev) reap(&th[i]);

    return (struct registers *)th[cur].rsp;
}

void sched_exit_current(void) {
    if (cur == 0) return;
    th[cur].used   = 0;
    th[cur].zombie = 1;
}

int sched_kill(int slot) {
    if (slot <= 0 || slot >= MAXT || !th[slot].used) return -1;
    if (slot == cur) return -2;
    if (!th[slot].proc) { th[slot].kill_req = 1; return 1; }

    proc_release(th[slot].proc);
    proc_note_exit(proc_pid_of(th[slot].proc), 137);
    th[slot].used   = 0;
    th[slot].zombie = 1;
    return 0;
}

int sched_slot_of_pid(int pid) {
    for (int i = 0; i < MAXT; i++)
        if (th[i].used && th[i].proc && proc_pid_of(th[i].proc) == pid) return i;
    return -1;
}

int      sched_is_user(int i)  { return (i >= 0 && i < MAXT && th[i].used && th[i].proc) ? 1 : 0; }
uint64_t sched_thread_ticks(int i) { return (i >= 0 && i < MAXT) ? th[i].ticks : 0; }
uint64_t sched_idle_ticks(int i) {
    if (i < 0 || i >= MAXT || !th[i].used) return 0;
    return ticks - th[i].last_run;
}
uint64_t sched_ticks(void) { return ticks; }

int sched_starved(uint64_t limit) {
    for (int i = 0; i < MAXT; i++) {
        if (!th[i].used || i == cur) continue;
        if (ticks - th[i].last_run > limit) return i;
    }
    return -1;
}

struct proc *sched_current_proc(void) { return th[cur].proc; }

int sched_count(void) {
    int n = 0;
    for (int i = 0; i < MAXT; i++) if (th[i].used) n++;
    return n;
}
int         sched_current(void)   { return cur; }
const char *sched_name(int i)     { return (i >= 0 && i < MAXT && th[i].used) ? th[i].name : ""; }
uint64_t    sched_switches(void)  { return nswitch; }
