// When it all goes wrong: keep what was said, say sorry, start over. Not through the BIOS but straight into a clean copy of this kernel, so the last words survive and the PC is back in seconds.
// The log lives in the same spot of memory every time. Memory mostly gets through the reset button too, so even a PC that just froze can tell its story afterwards.
#include "k.h"
#include "boot.h"
#include "acpi.h"
#include "apic.h"
#include "timeout.h"
#include "hw.h"
#include "io.h"
#include "pic.h"
#include "block.h"
#include "again.h"
#include "report.h"
#include "loader.h"
#include "guard.h"

struct ent { u64 base, len; u32 type, acpi; } __attribute__((packed));
enum { GONE, UP, BYE, BROKE };                // what the last thing we heard from it was
struct keep {
    char magic[16]; u32 state, tries; u64 n, broke, lastn; u32 last, ne; u64 imgn, sum;      // broke: when it did, last time
   
    struct bootinfo bi; struct bootext x __attribute__((aligned(16))); struct bootmore m; struct ent e[256];
    char log[LOGSZ], old[LOGSZ]; u64 pt[8][512] __attribute__((aligned(4096))); u8 tramp[4096], img[] __attribute__((aligned(4096)));
};
static const char mark[17] = "ThunderOS keeps1"; _Static_assert(__builtin_offsetof(struct keep, m) == __builtin_offsetof(struct keep, x) + 512, "side by side, like the loader does it"); _Static_assert(__builtin_offsetof(struct keep, state) == 16, "the loader has a look too"); extern u64 g_tschz; static struct keep *K; u64 g_keepat, g_keepsz; static char spare[LOGSZ]; char *g_log = spare; static u64 n0; u64 *g_logn = &n0;
static struct bootext bx; int dying; static int takeover; static volatile u8 told[MAXCPU];
extern char __bss_start[], again_tramp[], again_end[];
static u64 addup(const u8 *p, u64 n) { u64 s = 0; for (u64 i = 0; i + 8 <= n; i += 8) s = (s << 5 | s >> 59) ^ *(const u64 *)(p + i); return s; }

// First thing the kernel does, while it still is what the loader brought.
void again_init(struct bootinfo *b) {
    static const u32 at[] = { 0x6000000, 0xA000000, 0x14000000, 0x28000000 }; const struct ent *e = P2V((u64)b->e820_addr); u64 k0 = 0x100000, kn = (u64)__bss_start - (KERNEL_VBASE + 0x100000), need = PG_UP(sizeof(struct keep) + kn); struct keep *k = 0;
    for (int t = 0; t < 4 && !k; t++) for (u32 i = 0; i < b->e820_count; i++) if (e[i].type == 1 && e[i].base <= at[t] && e[i].base + e[i].len >= at[t] + need + (64ull << 20)) { k = P2V((u64)at[t]); g_keepat = at[t]; g_keepsz = need; break; }
    if (!k) return;
    int ok = !memcmp(k->magic, mark, 16) && k->state <= BROKE && k->n < 1ull << 40; u32 tr = ok && k->state == BROKE ? k->tries : 0;
    if (!tr) k->broke = 0; k->last = ok ? k->state : GONE; k->lastn = ok && (k->state == UP || k->state == BROKE) ? MIN(k->n, (u64)LOGSZ) : 0;
    for (u64 i = 0, a = k->n - k->lastn; i < k->lastn; i++) { char c = k->log[(a + i) % LOGSZ]; k->old[i] = c == '\n' || c == '\t' || (c >= 32 && c < 127) ? c : '?'; }
    k->tries = tr; k->n = 0; k->state = UP; k->imgn = kn; memcpy(k->img, P2V(k0), kn); k->sum = addup(k->img, kn);
    k->bi = *b; k->ne = MIN(b->e820_count, 256u); memcpy(k->e, e, k->ne * sizeof *e); if (b->boot_flags >> 31) { bx = *(struct bootext *)P2V((u64)b->boot_drive); k->x = bx; k->m = *(struct bootmore *)P2V((u64)b->boot_drive + sizeof bx); k->bi.boot_drive = (u32)(g_keepat + __builtin_offsetof(struct keep, x)); }
    k->bi.e820_addr = (u32)(g_keepat + __builtin_offsetof(struct keep, e)); memcpy(k->magic, mark, 16); g_log = k->log; g_logn = &k->n; K = k;
}
void again_map(void) { if (K) for (u32 i = 0; i < K->ne; i++) say("%012lx %12lu KB  %u\n", K->e[i].base, K->e[i].len >> 10, K->e[i].type); say("log kept at %lx, last time %s\n", g_keepat, !K ? "unknown" : K->last == BROKE ? "it broke" : K->last == UP ? "it went out without a word" : K->last == BYE ? "all was well" : "nobody was here"); }
int again_tries(void) { return K ? (int)K->tries : 0; }
void again_bye(void) { if (K) K->state = BYE; }
static void rest(u64 us) { u64 t = rdtsc(), n = us * (g_tschz / 1000000); while (rdtsc() - t < n) cpu_pause(); }

// ---- the way back. Only the first CPU can do this: sending any other one an INIT stops it, sending that one an INIT starts the BIOS.
NORETURN static void over(void) {
    const struct acpi_info *ai = acpi_get(); u8 me = lapic_id(); for (int i = 0; i < ai->cpu_count; i++) if (ai->cpu_lapic_id[i] != me) lapic_send_init(ai->cpu_lapic_id[i]);
    rest(10000); void pci_hush(void), lapic_hush(void); pci_hush(); lapic_hush(); outb(0x21, 0xFF); outb(0xA1, 0xFF); rest(50000);
    u64 *p4 = K->pt[0], *pi = K->pt[1], *pk = K->pt[2], *d0 = K->pt[4], base = g_keepat + __builtin_offsetof(struct keep, pt); memset(K->pt, 0, sizeof K->pt);          // the same map our loaders make
    p4[0] = p4[256] = (base + 4096) | 3; p4[511] = (base + 8192) | 3; for (u64 i = 0; i < 4; i++) pi[i] = (base + (4 + i) * 4096) | 3; pk[510] = (base + 4 * 4096) | 3; for (u64 i = 0; i < 2048; i++) d0[i] = i * 0x200000 | 0x83;
    memcpy(K->tramp, again_tramp, (u64)(again_end - again_tramp)); u64 off = g_keepat, to = off + __builtin_offsetof(struct keep, tramp), src = off + __builtin_offsetof(struct keep, img), bi = off + __builtin_offsetof(struct keep, bi);
    __asm__ volatile("mov %0, %%cr4; mov %1, %%cr3; jmp *%2" :: "r"(0x620ull), "r"(base), "r"(to), "S"(src), "c"(K->imgn), "d"(bi) : "memory"); __builtin_unreachable();
}
NORETURN static void park(int me) { for (;;) { if (!me && __atomic_load_n(&takeover, __ATOMIC_ACQUIRE)) over(); cpu_pause(); } }
static int who(void) { u8 id = lapic_id(); for (int i = 0; i < g_ncpu; i++) if (g_cpu[i].apic == id) return i; return 0; }
void backtrace(u64 bp);
static void where(int i, struct registers *r) { struct task *t = g_cpu[i].curt; kprintf("  cpu %d: %s %lx, task %d %s, sys %lu\n", i, r->cs & 3 ? "in a program at" : "at", r->rip, t ? t->tid : -1, t ? t->comm : "", t ? t->lastsys : 0); if (!(r->cs & 3)) backtrace(r->rbp); }
void nmi(struct registers *r) {
    if (!dying) { static int n; if (n++ < 5) kprintf("[cpu] the hardware reports a problem (NMI, %02x)\n", inb(0x61)); return; }
    int i = who(); if (told[i]) park(i); where(i, r); told[i] = 1; park(i);
}
NORETURN void die(const char *why, struct registers *r) {
    __asm__ volatile("cli"); u64 cr2 = read_cr2(); int me = who(); if (__atomic_exchange_n(&dying, 1, __ATOMIC_SEQ_CST)) { told[me] = 1; park(me); }
    told[me] = 1; struct task *t = g_cpu[me].curt;
    kprintf("\n*** ThunderOS stopped: %s (cpu %d, task %d %s, sys %lu, up %lu s)\n", why, me, t ? t->tid : -1, t ? t->comm : "", t ? t->lastsys : 0, now_ns() / 1000000000);
    if (r) {
        kprintf("  trap %lu err %lx rip %lx cs %lx rsp %lx cr2 %lx\n", r->int_no, r->err_code, r->rip, r->cs, r->rsp, cr2);
        kprintf("  rax %lx rbx %lx rcx %lx rdx %lx rsi %lx rdi %lx rbp %lx\n", r->rax, r->rbx, r->rcx, r->rdx, r->rsi, r->rdi, r->rbp);
        kprintf("  r8 %lx r9 %lx r10 %lx r11 %lx r12 %lx r13 %lx r14 %lx r15 %lx\n", r->r8, r->r9, r->r10, r->r11, r->r12, r->r13, r->r14, r->r15); backtrace(r->rbp);
    } else backtrace((u64)__builtin_frame_address(0));
    for (int i = 0; i < g_ncpu; i++) if (i != me) { lapic_nmi(g_cpu[i].apic); for (int k = 0; k < 400 && !told[i]; k++) rest(1000); if (!told[i]) kprintf("  cpu %d doesn't answer at all\n", i); }
    int back = again_ok(); void con_panic(void), sorry(void);
    if (K) { u64 now = wall_ns() / 1000000000; K->state = BROKE; K->tries = now - K->broke < 300 ? K->tries + 1 : 1; K->broke = now; if (K->tries > 3 || addup(K->img, K->imgn) != K->sum) back = 0; }        // three times in five minutes is a reason, not an accident
    if (K && K->tries > 3) kprintf("\nThat's four times in five minutes, so it stays like this. A photo of this screen helps to fix it. Then hold the power button, start with the space bar held down, and pick Rescue.\n");
    if (!K || !back) { con_panic(); if (me) park(me); halt_forever(); }
    sorry(); rest(3000000); if (!me) over();
    __atomic_store_n(&takeover, 1, __ATOMIC_RELEASE); rest(2000000); acpi_reboot(); outb(0x64, 0xFE); halt_forever();
}
NORETURN void panic(const char *why) { die(why, 0); }

// ---- who watches the CPUs. One that waits for a lock counts its own time, so a PC that was asleep or a paused emulator doesn't look like a hang.
void waited(u64 *t, u64 *sum) { u64 n = rdtsc(), d = n - *t; *t = n; if (d < g_tschz / 10) *sum += d; if (*sum > g_tschz * 15 && g_tschz) die("waiting for a lock that nobody lets go of", 0); }
// And one that goes around in circles without any lock gets found by the others: it stops answering.
void dog(void) {
    static u64 next, seen[MAXCPU]; static u8 miss[MAXCPU]; u64 n = now_ns(), was = next; if (n < was || !__atomic_compare_exchange_n(&next, &was, n + 4000000000ull, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
    for (int i = 0; i < g_ncpu; i++) {
        if (g_cpu[i].irqs != seen[i] || &g_cpu[i] == cpu()) { seen[i] = g_cpu[i].irqs; miss[i] = 0; continue; }
        if (++miss[i] > 5) { kprintf("[cpu] cpu %d hasn't answered for %d seconds\n", i, miss[i] * 4); die("a CPU hangs", 0); }
        lapic_send_ipi(g_cpu[i].apic, VEC_RESCHED);
    }
}

// ---- /sys/kernel/thunder/crash: the end of last time's log. "clear" forgets it. The other words are for testing.
static long cr_rd(struct file *f, struct uio *u, u64 *pos) { (void)f; if (!K || cur->p->euid || *pos >= K->lastn) return 0; long r = uio_put(u, K->old + *pos, MIN(K->lastn - *pos, u->left)); if (r > 0) *pos += (u64)r; return r; }
static long cr_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)f; (void)pos; char b[16] = { 0 }; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = MIN(u->left, 15ull); if (uio_get(u, b, n) != (long)n) return -EFAULT; for (char *p = b; *p; p++) if (*p == '\n') *p = 0;
    if (!strcmp(b, "clear")) { if (K) K->lastn = 0; }
    else if (!strcmp(b, "now")) *(volatile int *)16 = 1;
    else if (!strcmp(b, "hang")) for (;;) cpu_pause();
    else if (guard_test(b)) kprintf("[guard] %s: that should have stopped it\n", b);
    else if (!strcmp(b, "circle")) { bkl_unlock(); __asm__ volatile("cli"); for (;;) cpu_pause(); }
    else return -EINVAL;
    return (long)n;
}
const struct fops crash_fops = { .read = cr_rd, .write = cr_wr };
