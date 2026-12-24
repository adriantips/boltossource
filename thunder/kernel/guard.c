// The locks the CPU has built in. The kernel can't run what a program wrote (SMEP), can't touch a program's memory unless it says so first (SMAP),
// can't change its own code, and what it guesses ahead doesn't leave traces a program could read (Spectre and friends). "safe" on the command line leaves them all open.
#include "k.h"
#include "again.h"
#include "guard.h"
struct fix { u64 at; u32 what, over; }; extern const struct fix fix_a[], fix_b[]; extern u8 __x86_indirect_thunk_r11[];
extern char g_cmdline[], __text_end[], __ro_end[], __kernel_end[]; int g_smap;
static u64 cr4, spec; static int bhb, mds, melts, nx, intel, locked; static const char *v2 = "";
enum { STAC = 1, CLAC, VERW, RSB };

// Writes over the kernel's own code, by its other address. Only while starting, with one CPU awake.
static void put(u64 at, const void *b, int n) { memcpy(P2V(at - KERNEL_VBASE), b, (u64)n); }
void guard_init(void) {
    u32 a, b, c, d, top, x[3]; cpuid(0, 0, &top, &x[0], &x[2], &x[1]); intel = x[0] == 0x756E6547; int amd = x[0] == 0x68747541; u64 cap = 0, v; cpuid(0x80000000, 0, &a, &b, &c, &d); u32 ext = a;
    if (ext >= 0x80000001) { cpuid(0x80000001, 0, &a, &b, &c, &d); nx = d >> 20 & 1; }
    b = c = d = 0; if (top >= 7) cpuid(7, 0, &a, &b, &c, &d); int off = strstr(g_cmdline, "safe") != 0;
    if (d >> 29 & 1) raw_rdmsr(0x10A, &cap);
    if (!off) {
        if (b >> 7 & 1) cr4 |= 1 << 20;
        if (b >> 20 & 1) { cr4 |= 1 << 21; g_smap = 1; }
        if (c >> 2 & 1) cr4 |= 1 << 11;
    }
    // Guessing where a jump goes. Newer CPUs keep the guesses of programs and kernel apart when asked, for the others every jump through a pointer takes a detour it can't guess wrong.
    int plain = off; if (intel && cap >> 1 & 1) { spec = 1; v2 = "kept apart by the CPU"; plain = 1; }
    if (amd && ext >= 0x80000021) { u32 a2; cpuid(0x80000021, 0, &a2, &b, &c, &x[0]); if (a2 >> 8 & 1) { bhb = 1; v2 = "kept apart by the CPU"; plain = 1; } }
    if (!plain) v2 = "every jump takes the detour";
    if (off) spec = 0, bhb = 0;
    // Leftovers in the CPU's buffers get wiped on the way back to a program, on the ones that would show them. And the very old problem: these need the kernel unmapped while a program runs.
    mds = !off && intel && d >> 10 & 1 && !(cap >> 5 & 1); melts = intel && !(cap & 1);
    static const u8 stac[] = { 0x0F, 0x01, 0xCB }, clac[] = { 0x0F, 0x01, 0xCA }, nop7[] = { 0x0F, 0x1F, 0x80, 0, 0, 0, 0 }, jmp[] = { 0x41, 0xFF, 0xE3 };
    for (const struct fix *f = fix_a; f < fix_b; f++) {
        if (f->what == STAC && g_smap) put(f->at, stac, 3);
        if (f->what == CLAC && g_smap) put(f->at, clac, 3);
        if (f->what == VERW && !mds) put(f->at, nop7, 7);
        if (f->what == RSB && plain) { u8 hop[2] = { 0xEB, (u8)(f->over - 2) }; put(f->at, hop, 2); }
    }
    if (plain) put((u64)__x86_indirect_thunk_r11, jmp, 3);
    v = 0; cpuid(0, 0, &a, &b, &c, &d); (void)v;          // makes this CPU read it all again
}
// On every CPU, after its tables are in.
void guard_core(void) {
    u64 r; __asm__ volatile("mov %%cr4, %0" : "=r"(r)); r |= cr4; __asm__ volatile("mov %0, %%cr4" :: "r"(r)); if (spec) raw_wrmsr(0x48, spec); if (bhb) wrmsr(0xC0000080, rdmsr(0xC0000080) | 1 << 21);
}

// ---- the kernel's own pages. Code can be run but not written, everything else the other way round, by either of its two addresses.
static u64 page(void) { struct page *p = alloc_pages(0, A_ZERO | A_LOW | A_TRY); if (!p) panic("no page for a page table"); return pg_pa(p); }
static u64 *in(u64 e) { return P2V(e & 0x000FFFFFFFFFF000ull); }
void guard_lock(void) {
    if (!nx || strstr(g_cmdline, "safe")) return;
    const u64 NX = 1ull << 63, t = KV2P(__text_end), ro = KV2P(__ro_end), end = PG_UP(KV2P(__kernel_end)); u64 *l4 = P2V(vmm_kernel_pml4()), *top = in(l4[256]), pd = page(), low = page(), lp = page();
    for (u64 a = 0; a < end; a += 2ull << 20) { u64 q = page(); for (u64 i = 0; i < 512; i++) { u64 p = a + (i << 12); if (p >= 0x100000 && p < end) in(q)[i] = p | 0x101 | (p >= t ? NX : 0) | (p >= ro ? 2 : 0); } in(pd)[a >> 21] = q | 3; }
    in(l4[511])[510] = pd | 3;
    for (u64 g = 0; g < 512; g++) if (top[g] & 1) for (u64 i = 0; i < 512; i++) {
        u64 *e = &in(top[g])[i], a = g << 30 | i << 21; if (!(*e & 1)) continue;
        if (a < ro) { u64 q = page(); for (u64 k = 0; k < 512; k++) { u64 p = a + (k << 12); in(q)[k] = p | 0x101 | NX | (p >= 0x100000 && p < ro ? 0 : 2); } *e = q | 3; } else *e |= NX;
    }
    // The other CPUs wake up at 0x8000 and walk from there, so the first 2 MB stay runnable where they are until the last one is up
    in(low)[0] = 0x83; in(lp)[0] = low | 3; l4[0] = lp | 3; u64 c4; __asm__ volatile("mov %%cr4, %0; mov %1, %%cr4; mov %0, %%cr4" : "=&r"(c4) : "r"(0x620ull) : "memory"); locked = 1;
}
void guard_done(void) { if (locked) { ((u64 *)P2V(vmm_kernel_pml4()))[0] = 0; u64 c; __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(c) :: "memory"); } }

// ---- UMIP: programs aren't told where the kernel keeps its tables any more. A few old Windows programs ask anyway, and get the same made-up answer everywhere.
static u64 *reg(struct registers *r, int n) { u64 *const g[] = { &r->rax, &r->rcx, &r->rdx, &r->rbx, 0, &r->rbp, &r->rsi, &r->rdi, &r->r8, &r->r9, &r->r10, &r->r11, &r->r12, &r->r13, &r->r14, &r->r15 }; return n == 4 ? &r->rsp : g[n]; }
int guard_umip(struct registers *r) {
    if (!(cr4 >> 11 & 1)) return 0;
    u8 b[16] = { 0 }; int n = 15, i = 0, rex = 0, wide = r->cs == SEL_UCODE, w16 = 0; if (r->cs == SEL_UCODE32 || wide) { while (n && copy_in(b, r->rip, (u64)n)) n--; } if (n < 3) return 0;
    u64 seg = 0; for (;; i++) { if (i > 6) return 0; if (b[i] == 0x66) w16 = 1; else if (b[i] == 0x64) seg = rdmsr(0xC0000100); else if (b[i] == 0x65) seg = rdmsr(0xC0000102); else if (b[i] != 0x2E && b[i] != 0x36 && b[i] != 0x3E && b[i] != 0x26) break; }
    if (wide && (b[i] & 0xF0) == 0x40) rex = b[i++];
    if (b[i] != 0x0F || b[i + 1] > 1) return 0;
    int two = b[i + 1], m = b[i + 2], op = m >> 3 & 7, mod = m >> 6, rm = m & 7; i += 3; if (two ? op != 0 && op != 1 && op != 4 : op > 1) return 0;
    u64 val = two ? 0x80050033 : op ? 0x40 : 0;
    if (mod == 3) { if (two && op != 4) return 0; u64 *g = reg(r, rm | (rex & 1) << 3); if (w16) *g = (*g & ~0xFFFFull) | (val & 0xFFFF); else *g = rex & 8 ? val : (u32)val; }
    else {
        u64 at = 0; int s = -1, dn = mod == 1 ? 1 : mod == 2 ? 4 : 0; if (rm == 4) { s = b[i++]; int x = (s >> 3 & 7) | (rex & 2) << 2, y = (s & 7) | (rex & 1) << 3; if (x != 4) at = *reg(r, x) << (s >> 6); if ((y & 7) == 5 && !mod) dn = 4; else at += *reg(r, y); }
        else if (rm == 5 && !mod) { dn = 4; if (wide) at = r->rip + (u64)i + 4; } else at = *reg(r, rm | (rex & 1) << 3);
        if (dn == 1) at += (u64)(i64)(signed char)b[i]; else if (dn == 4) { i32 v; memcpy(&v, b + i, 4); at += (u64)(i64)v; }
        i += dn; at += seg; if (!wide) at = (u32)at; u8 o[10] = { 0 }; int k = 2; if (two && op != 4) { u64 base = op ? 0xFFFFFFFFFFFF0000ull : 0xFFFFFFFFFFFE0000ull; memcpy(o + 2, &base, 8); k = wide ? 10 : 6; } else memcpy(o, &val, 2);
        if (copy_out(at, o, (u64)k)) return 0;
    }
    r->rip += (u64)i; if (!wide) r->rip = (u32)r->rip; return 1;
}

// ---- does it hold? For /sys/kernel/thunder/crash, each of these has to end badly
static __attribute__((noinline, optnone)) void smash(volatile char *b, int n) { for (int i = 0; i < n; i++) b[i] = 'x'; }
static __attribute__((noinline, optnone)) void frame(void) { char b[32]; smash(b, 96); }
const char *guard_test(const char *what) {
    u64 u = cur->mm->stack_top - 4096;
    if (!strcmp(what, "peek")) { u32 x; copy_in(&x, u, 4); return *(volatile u32 *)u ? "it could" : "it could too"; }
    if (!strcmp(what, "run")) { ((void (*)(void))u)(); return "it ran"; }
    if (!strcmp(what, "write")) { *(volatile u8 *)guard_test = 0xCC; return "it could"; }
    if (!strcmp(what, "write2")) { *(volatile u8 *)P2V(KV2P((void *)guard_test)) = 0xCC; return "it could"; }
    if (!strcmp(what, "data")) { static u8 ret[16] = { 0xC3 }; ((void (*)(void))ret)(); return "it ran"; }
    if (!strcmp(what, "smash")) { frame(); return "nobody noticed"; }
    return 0;
}
u64 __stack_chk_guard = 0x5A17C0DEB0170A00ull; NORETURN void __stack_chk_fail(void) { die("a function wrote past its own end", 0); }
void guard_tell(void (*say)(const char *, ...)) {
    say("programs can't be run by the kernel: %s, or touched by accident: %s, or see its tables: %s\nits own code is locked: %s\njumps: %s\nbuffers wiped on the way out: %s\nneeds the kernel hidden from programs: %s\n", cr4 >> 20 & 1 ? "yes" : "no", g_smap ? "yes" : "no", cr4 >> 11 & 1 ? "yes" : "no", locked ? "yes" : "no", v2[0] ? v2 : "left alone", mds ? "yes" : "no need", melts ? "yes, and it isn't yet" : "no");
}
