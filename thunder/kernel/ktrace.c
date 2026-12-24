// A poor man's strace. echo NAME > /dev/ktrace, run it, cat /dev/ktrace.
#include "k.h"

static const char *const names[] = {
#include "sysnames.h"
};
struct rec { u64 at; int tid; u16 nr; u8 phase, slen; u64 a[5]; i64 ret; char s[64]; }; _Static_assert(sizeof(struct rec) == 128, "keep it a power of two");
#define N 32768            // 32768 * 128 bytes = one 4 MB block
static struct rec *ring; static u64 head; static char want[16]; int g_ktrace;
static int mine(void) { return cur->p && (want[0] == '*' || !strncmp(cur->p->comm, want, strlen(want)) || !strncmp(cur->comm, want, strlen(want))); }
static int n_dull(u64 n) { return n == 186 || n == 39; }      // some programs ask who they are thirty thousand times
static int pathat(u64 n) { switch (n) { case 2: case 4: case 6: case 21: case 59: case 80: case 82: case 83: case 86: case 87: case 88: case 89: case 90: return 0; case 257: case 258: case 262: case 263: case 264: case 267: case 269: case 332: case 439: return 1; } return -1; }
void ktrace_in(struct registers *r) {
    if (!mine() || n_dull(r->rax)) return;
    struct rec *x = &ring[head++ % N]; int k = pathat(r->rax); *x = (struct rec){ .at = now_ns(), .tid = cur->tid, .nr = (u16)r->rax, .a = { r->rdi, r->rsi, r->rdx, r->r10, r->r8 } };
    if (k >= 0) { str_in(x->s, k ? r->rsi : r->rdi, 63); x->s[63] = 0; x->slen = (u8)strlen(x->s); }
    if (r->rax == 1 && r->rdx) { x->slen = (u8)MIN(r->rdx, 64ull); if (copy_in(x->s, r->rsi, x->slen)) x->slen = 0; }
}
void ktrace_out(struct registers *r, u64 n, long v) { (void)r; if (!mine() || n_dull(n)) return; struct rec *x = &ring[head++ % N]; *x = (struct rec){ .at = now_ns(), .tid = cur->tid, .nr = (u16)n, .phase = 1, .ret = v }; }
void ktrace_sig(int n, u64 addr, struct registers *r) {        // faults too, with the bytes that did it
    if (!mine()) return;
    struct rec *x = &ring[head++ % N]; struct vma vm, *v = vma_look(cur->mm, r->rip, &vm) ? &vm : 0; *x = (struct rec){ .at = now_ns(), .tid = cur->tid, .nr = (u16)n, .phase = 2, .a = { r->rip, v ? r->rip - v->start + v->off : 0, addr, r->rsp, r->rbp }, .slen = 16 };
    if (copy_in(x->s, r->rip, 16)) x->slen = 0;
}
static long rd(struct file *f, struct uio *u, u64 *pos) {
    (void)f; long d = 0; char b[256]; if (!ring) return 0;
    if (!*pos) *pos = (head > N ? head - N : 0) + 1;
    while (*pos - 1 < head && u->left > 256) {
        struct rec *x = &ring[(*pos - 1) % N]; const char *nm = x->nr < ARRLEN(names) && names[x->nr] ? names[x->nr] : "?"; int o = snprintf(b, 256, "%lu.%06lu %d ", x->at / 1000000000, x->at / 1000 % 1000000, x->tid);
        if (x->phase == 2) { o += snprintf(b + o, 256 - o, "!! signal %d at %lx (file +%lx) address %lx sp %lx bp %lx:", x->nr, x->a[0], x->a[1], x->a[2], x->a[3], x->a[4]); for (int i = 0; i < x->slen; i++) o += snprintf(b + o, 256 - o, " %02x", (u8)x->s[i]); b[o++] = '\n'; }
        else if (x->phase) o += snprintf(b + o, 256 - o, "    %s = %s%lx (%ld)\n", nm, x->ret < 0 ? "-" : "", x->ret < 0 ? -x->ret : x->ret, x->ret);
        else { o += snprintf(b + o, 256 - o, "%s(%lx, %lx, %lx, %lx, %lx)", nm, x->a[0], x->a[1], x->a[2], x->a[3], x->a[4]); if (x->slen) { b[o++] = ' '; b[o++] = '"'; for (int i = 0; i < x->slen; i++) b[o++] = x->s[i] >= 32 && x->s[i] < 127 ? x->s[i] : '.'; b[o++] = '"'; } b[o++] = '\n'; }
        if (uio_put(u, b, (u64)o) != o) return -EFAULT;
        d += o; ++*pos;
    }
    return d;
}
static long wr(struct file *f, struct uio *u, u64 *pos) { (void)f; (void)pos; long n = (long)u->left; memset(want, 0, 16); uio_get(u, want, MIN(u->left, 15ull)); for (int i = 0; i < 16; i++) if (want[i] == '\n') want[i] = 0; if (want[0] && !ring) ring = pg_va(alloc_pages(10, A_ZERO)); g_ktrace = want[0] && ring; if (g_ktrace) head = 0; return n; }
static const struct fops kt_f = { .read = rd, .write = wr };
extern char g_cmdline[];
void ktrace_init(void) { const char *c = strstr(g_cmdline, "ktrace="); if (c) { for (int i = 0; i < 15 && c[7 + i] && c[7 + i] != ' '; i++) want[i] = c[7 + i]; ring = pg_va(alloc_pages(10, A_ZERO)); g_ktrace = 1; } dev_add("/dev/ktrace", S_IFCHR | 0600, MKDEV(10, 201), &kt_f, 0); }

// Ctrl-_ on the serial line: who's asleep, on what, and until when.
void task_dump(void) {
    static const char *st[] = { "run", "sleep", "hard", "stop", "dead" };
    kprintf("\n[tasks] now %lu ms\n", now_ns() / 1000000);
    for (int i = 0; i < g_ncpu; i++) { struct cpu *c = &g_cpu[i]; kprintf("cpu%d %s idling %d timers %d next %ld ms armed %ld\n", i, c->curt == c->idle ? "idle" : c->curt->comm, c->idling, c->tn, c->tn ? (long)(c->theap[0]->at / 1000000) : -1, c->timer_at == FOREVER ? -1 : (long)(c->timer_at / 1000000)); }
    for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) for (struct task *t = p->threads; t; t = t->tnext)
        kprintf("%d/%d %s %s%s%s sys %lu %s rip %lx a %lx %lx %lx tm %ld\n", p->pid, t->tid, t->comm, st[t->state], t->oncpu ? " oncpu" : "", t->onq ? " queued" : "", t->lastsys, t->lastsys < ARRLEN(names) && names[t->lastsys] ? names[t->lastsys] : "", t->regs ? t->regs->rip : 0, t->regs ? t->regs->rdi : 0, t->regs ? t->regs->rsi : 0, t->regs ? t->regs->rdx : 0, t->tm.cpu ? (long)(t->tm.at / 1000000) : -1);
}
