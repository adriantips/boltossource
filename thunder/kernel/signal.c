// Signals, laid out in memory exactly the way x86-64 libcs expect.
#include "k.h"

#define UNBLOCK (SBIT(SIGKILL) | SBIT(SIGSTOP))
#define DFL_IGN (SBIT(SIGCHLD) | SBIT(SIGURG) | SBIT(SIGWINCH) | SBIT(SIGCONT))
#define DFL_STOP (SBIT(SIGSTOP) | SBIT(SIGTSTP) | SBIT(SIGTTIN) | SBIT(SIGTTOU))
void sigfd_poke(struct proc *p);

void sig_flush(struct sigq **q) { while (*q) { struct sigq *n = (*q)->next; kfree(*q); *q = n; } }
// A signal for the whole program is the main thread's to handle, unless it blocked it. Some handlers longjmp and only work there.
static u64 ours(struct task *t) { struct task *l = t->p ? t->p->leader : 0; return !t->p ? 0 : l && l != t && l->state != T_DEAD ? t->p->pending & l->mask : t->p->pending; }
static u64 ready(struct task *t) { return (t->pending | ours(t)) & ~t->mask; }
int sig_waiting(struct task *t) {
    if (t->killed) return 1;
    if (!t->p) return 0;
    if (t->p->stopped || t->tintr) return 1;
    return ready(t) != 0;
}
static int ignored(struct proc *p, int n) {
    struct task *t = p->threads;
    if (!t || !t->sh) return 1;
    u64 fn = t->sh->a[n - 1].fn;
    return fn == 1 || (!fn && (DFL_IGN & SBIT(n)));
}
static void queue(struct sigq **q, u64 *pend, int n, struct siginfo *si) {
    if (n < 32 && (*pend & SBIT(n))) return;
    *pend |= SBIT(n);
    struct sigq *e = kzalloc(sizeof *e);
    if (!e) return;
    if (si) e->si = *si; 
    e->si.signo = n;
    while (*q) q = &(*q)->next;
    *q = e;
}
// Whoever stands still for a tracer keeps standing still. The signal waits, only the end doesn't.
static void poke(struct task *t) { if (t->tst && !t->killed && !((t->p->pending | t->pending) & SBIT(SIGKILL))) return; prod(t); }
static int common(struct proc *p, int n) {
    if (p->zombie || p->exiting) return 1;
    if (n == SIGCONT || n == SIGKILL) {
        if (p->stopped) { p->stopped = 0; if (n == SIGCONT) { p->cont_note = 1; p->stop_note = 0; if (p->parent) { wq_wake(&p->parent->waitq, 1); } } for (struct task *t = p->threads; t; t = t->tnext) if (t->state == T_STOP && !t->tst) sched_wake(t); }
        p->pending &= ~DFL_STOP;
    }
    if (p == g_init && ignored(p, n)) return 1;
    if (p == g_init && p->threads && p->threads->sh && !p->threads->sh->a[n - 1].fn) return 1;
    // Nobody inside a box can take out its first process, only the outside can.
    if (ns_is_init(p) && cur->p && cur->p->ns == p->ns && p->threads && p->threads->sh && (ignored(p, n) || !p->threads->sh->a[n - 1].fn)) return 1;
    return 0;
}
void sig_send_proc(struct proc *p, int n, struct siginfo *si) {
    if (!n || common(p, n)) return;
    int blocked = 1;
    for (struct task *t = p->threads; t; t = t->tnext) if (!(t->mask & SBIT(n))) blocked = 0;
    if (ignored(p, n) && !blocked && !(p->threads && p->threads->trp)) return;
    queue(&p->sq, &p->pending, n, si);
    sigfd_poke(p);
    struct task *pickd = 0;
    for (struct task *t = p->threads; t; t = t->tnext) if (!(t->mask & SBIT(n)) || n == SIGKILL) { if (!pickd || t == p->leader) pickd = t; }
    if (n == SIGKILL) { for (struct task *t = p->threads; t; t = t->tnext) poke(t); return; }
    if (pickd) poke(pickd);
    // sigtimedwait sleepers have it blocked but still want to hear about it
    else for (struct task *t = p->threads; t; t = t->tnext) if (t->state == T_SLEEP) wq_wake(&t->dummyq, 1);
}
void sig_send_task(struct task *t, int n, struct siginfo *si) {
    if (!n || !t->p || common(t->p, n)) return;
    if (ignored(t->p, n) && !(t->mask & SBIT(n)) && !t->trp) return;
    queue(&t->sq, &t->pending, n, si);
    sigfd_poke(t->p);
    if (!(t->mask & SBIT(n)) || n == SIGKILL) poke(t); else wq_wake(&t->dummyq, 1);
}
void sig_send_pgrp(int pg, int n) { for (struct proc *p = proc_next(0); p; p = proc_next(p->pid)) if (p->pgid == pg) sig_send_proc(p, n, 0); }

int sig_take(struct task *t, u64 set, struct siginfo *si) {
    for (int k = 0; k < 2; k++) {
        struct sigq **q = k ? &t->p->sq : &t->sq; u64 *pend = k ? &t->p->pending : &t->pending;
        u64 r = *pend & set;
        if (!r) continue;
        int n = __builtin_ctzll(r) + 1;
        // Faults first, or the handler for SIGSEGV runs with someone else's story.
        u64 sync = r & (SBIT(SIGSEGV) | SBIT(SIGBUS) | SBIT(SIGILL) | SBIT(SIGFPE) | SBIT(SIGTRAP) | SBIT(SIGSYS));
        if (sync) n = __builtin_ctzll(sync) + 1;
        struct sigq *e = 0;
        while (*q && (*q)->si.signo != n) q = &(*q)->next;
        if ((e = *q)) { *si = e->si; *q = e->next; kfree(e); }
        else { memset(si, 0, sizeof *si); si->signo = n; }
        int more = 0;
        for (e = k ? t->p->sq : t->sq; e; e = e->next) if (e->si.signo == n) more = 1;
        if (!more) *pend &= ~SBIT(n);
        if (t->p->ns && (si->code <= 0 ? si->code != -2 : n == SIGCHLD)) si->k.pid = ns_num(si->k.pid);
        return n;
    }
    return 0;
}
void sig_fault(int n, int code, u64 addr, struct registers *r) {
    extern int g_ktrace; void ktrace_sig(int, u64, struct registers *); if (g_ktrace) ktrace_sig(n, addr, r);
    struct siginfo si = { .signo = n, .code = code }; si.f.addr = addr; void sig_force(int, struct siginfo *); sig_force(n, &si);
}
// This one lands, blocked or not.
void sig_force(int n, struct siginfo *si) {
    struct task *t = cur; struct ksigact *a = &t->sh->a[n - 1];
    if ((t->mask & SBIT(n)) || a->fn == 1) { a->fn = 0; t->mask &= ~SBIT(n); }
    t->pending &= ~SBIT(n);
    struct sigq **q = &t->sq; while (*q) { if ((*q)->si.signo == n) { struct sigq *d = *q; *q = d->next; kfree(d); } else q = &(*q)->next; }
    queue(&t->sq, &t->pending, n, si);
}

struct sigctx { u64 r8, r9, r10, r11, r12, r13, r14, r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, fl; u16 cs, gs, fs, ss; u64 err, trap, oldmask, cr2, fp, rsv[8]; };
struct frame { u64 ret; u64 ucfl, uclink, ss_sp; u32 ss_fl, pad; u64 ss_sz; struct sigctx c; u64 mask; struct siginfo si; };

static int push_frame(struct registers *r, int n, struct siginfo *si, struct ksigact *a) {
    struct task *t = cur;
    u64 sp = r->rsp - 128;
    int onalt = t->alt_sz && r->rsp > t->alt_sp && r->rsp <= t->alt_sp + t->alt_sz;
    if ((a->flags & 0x08000000) && t->alt_sz && !(t->alt_fl & 2) && !onalt) sp = t->alt_sp + t->alt_sz;
    sp = (sp - g_xsize - 4) & ~63ull;
    u64 fp = sp;
    fpu_save(t->fpu);
    u32 *sw = (u32 *)(t->fpu + 464);
    memset(sw, 0, 48);
    u32 m2 = 0x46505845;
    if (g_xmask) { sw[0] = 0x46505853; sw[1] = g_xsize + 4; *(u64 *)&sw[2] = g_xmask; sw[4] = g_xsize; }
    if (copy_out(fp, t->fpu, g_xsize) || (g_xmask && PUT(fp + g_xsize, m2))) return -1;
    struct frame f;
    memset(&f, 0, sizeof f);
    sp = ((sp - sizeof f) & ~15ull) - 8;
    f.ret = a->rest; f.ucfl = g_xmask ? 7 : 6;
    f.ss_sp = t->alt_sp; f.ss_sz = t->alt_sz; f.ss_fl = t->alt_sz ? (onalt ? 1 : 0) : 2;
    f.c = (struct sigctx){ r->r8, r->r9, r->r10, r->r11, r->r12, r->r13, r->r14, r->r15, r->rdi, r->rsi, r->rbp, r->rbx, r->rdx, r->rax, r->rcx, r->rsp, r->rip, r->rflags,
        (u16)r->cs, 0, 0, (u16)r->ss, (u64)t->err_no, n == SIGSEGV || n == SIGBUS ? 14 : r->int_no < 32 ? r->int_no : 0, 0, si->f.addr, fp, { 0 } };
    f.mask = t->restoremask ? t->savedmask : t->mask;
    f.si = *si;
    if (copy_out(sp, &f, sizeof f)) return -1;
    t->restoremask = 0;
    r->rdi = (u64)n; r->rsi = sp + offsetof(struct frame, si); r->rdx = sp + 8;
    r->rax = 0; r->rsp = sp; r->rip = a->fn; r->rflags &= ~0x500ull; r->cs = SEL_UCODE; r->ss = SEL_UDATA;
    r->int_no = 0x101;                           // leave through iret
    memcpy(t->fpu, g_fpu_clean, g_xsize); fpu_load(t->fpu);
    t->mask |= a->mask; if (!(a->flags & 0x40000000)) t->mask |= SBIT(n);
    t->mask &= ~UNBLOCK;
    if (a->flags & 0x80000000) a->fn = 0;
    return 0;
}

long sig_return(struct registers *r) {
    struct task *t = cur; struct frame f;
    u64 sp = r->rsp - 8;
    if (copy_in(&f, sp, sizeof f)) { proc_exit(SIGSEGV); }
    struct sigctx *c = &f.c;
    r->r8 = c->r8; r->r9 = c->r9; r->r10 = c->r10; r->r11 = c->r11; r->r12 = c->r12; r->r13 = c->r13; r->r14 = c->r14; r->r15 = c->r15;
    r->rdi = c->rdi; r->rsi = c->rsi; r->rbp = c->rbp; r->rbx = c->rbx; r->rdx = c->rdx; r->rcx = c->rcx; r->rsp = c->rsp; r->rip = c->rip;
    r->rflags = (c->fl & 0x250DD5) | 0x202; r->cs = c->cs == SEL_UCODE32 ? SEL_UCODE32 : SEL_UCODE; r->ss = SEL_UDATA;
    if (r->rip >= USER_TOP) proc_exit(SIGSEGV);
    if (c->fp) {
        u8 *b = kmalloc(MAX(g_xsize, 576u));
        memcpy(b, g_fpu_clean, g_xsize);
        if (copy_in(b, c->fp, g_xmask ? g_xsize : 512)) { kfree(b); proc_exit(SIGSEGV); }
        *(u32 *)(b + 24) &= 0xFFFF;
        if (g_xmask) { u64 *xh = (u64 *)(b + 512); if (((u32 *)(b + 464))[0] != 0x46505853) { xh[0] = 3; } xh[0] &= g_xmask; memset(xh + 1, 0, 56); }
        memcpy(t->fpu, b, g_xsize); fpu_load(t->fpu); kfree(b);
    }
    t->mask = f.mask & ~UNBLOCK;
    if (f.ss_sz && !(f.ss_fl & 2)) { t->alt_sp = f.ss_sp; t->alt_sz = f.ss_sz; }
    r->int_no = 0x101;
    return (long)c->rax;
}

void sig_deliver(struct registers *r, int insys) {
    struct task *t = cur; struct proc *p = t->p;
    long rv = (long)r->rax;
    int restart = insys && rv == -ERESTART, resume = insys && rv == -EINTR && (r->err_code == 7 || r->err_code == 271 || r->err_code == 23 || r->err_code == 270 || r->err_code == 35 || r->err_code == 230 || r->err_code == 202);
    for (;;) {
        if (t->killed) task_exit(p->code);
        if (p->pending & SBIT(SIGKILL) || t->pending & SBIT(SIGKILL)) proc_exit(SIGKILL);
        if (p->stopped) { t->state = T_STOP; sched(); continue; }
        if (t->tintr) { int s = t->tintr; t->tintr = 0; if (t->trp) pt_stop(s, t->seized ? 128 : 0, 0); continue; }
        struct siginfo si;
        int n = sig_take(t, ready(t), &si);
        if (!n) break;
        if (t->trp && n != SIGKILL) {
            u64 rax = r->rax; int g = pt_stop(n, 0, &si);
            if (r->rax != rax || (long)r->err_code < 0) restart = resume = 0;
            if (!g) continue;
            if (g != n) { memset(&si, 0, sizeof si); si.signo = n = g; } else si = t->tsi;
        }
        struct ksigact *a = &t->sh->a[n - 1];
        if (a->fn == 1) continue;
        if (!a->fn) {
            if (SBIT(n) & DFL_IGN) continue;
            if (SBIT(n) & DFL_STOP && t->trp) {           // a traced program stops for its tracer, and goes on when told to
                for (struct task *o = p->threads; o; o = o->tnext) if (o != t && o->trp) { o->tintr = n; poke(o); }
                pt_stop(n, t->seized ? 128 : 0, 0); continue;
            }
            if (SBIT(n) & DFL_STOP) {
                p->stopped = 1; p->stop_note = n; p->cont_note = 0;
                if (p->parent) { struct siginfo s2 = { .signo = SIGCHLD, .code = 5 }; s2.k.pid = p->pid; s2.k.val = (u64)n; sig_send_proc(p->parent, SIGCHLD, &s2); wq_wake(&p->parent->waitq, 1); }
                for (struct task *o = p->threads; o; o = o->tnext) if (o != t) poke(o);
                continue;
            }
            if (n == SIGSEGV || n == SIGILL || n == SIGBUS || n == SIGABRT || n == SIGFPE) {
                struct vma vm, *v = t->mm && vma_look(t->mm, r->rip, &vm) ? &vm : 0; const char *lib = v && v->file && v->file->d ? v->file->d->name : "?";
                kprintf("[%d %s] killed by signal %d at %lx (%s+%lx, address %lx)\n", t->tid, t->comm, n, r->rip, lib, v ? r->rip - v->start + v->off : 0, si.f.addr);
            }
            proc_exit(n);
        }
        if (restart) {
            if (a->flags & 0x10000000) { r->rax = r->err_code; r->rip -= 2; r->rcx = r->rip; } else r->rax = (u64)-EINTR;
            restart = 0;
        }
        resume = 0; t->redo = 0;
        if (push_frame(r, n, &si, a)) { kprintf("[%d %s] no room for a signal frame (sig %d, sp %lx)\n", t->tid, t->comm, n, r->rsp); proc_exit(SIGSEGV); }
    }
    if (resume) { restart = 1; t->redo = t->until; }        // only a stop, nobody noticed: carry on waiting
    if (restart) { r->rax = r->err_code; r->rip -= 2; r->rcx = r->rip; }
    if (t->restoremask) { t->restoremask = 0; t->mask = t->savedmask; }
}
