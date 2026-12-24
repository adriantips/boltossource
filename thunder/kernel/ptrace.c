// ptrace: one program stopping another to look at its registers and memory. What strace and gdb are made of.
#include "k.h"

static int traced, owed;                              // tasks being watched, and dead ones whose tracer still has to hear
static struct registers *R(struct task *t) { return t->regs; }

// Stop here until the tracer says go on. Comes back with the signal it wants delivered, or 0.
int pt_stop(int sig, int ev, struct siginfo *si) {
    struct task *t = cur; struct proc *tp = t->trp;
    if (!tp) return sig;
    if (si) t->tsi = *si; else { memset(&t->tsi, 0, sizeof t->tsi); t->tsi.signo = sig & 0x7F; t->tsi.code = ev ? SIGTRAP | ev << 8 : sig & 0x7F; t->tsi.k.pid = t->p->pid; t->tsi.k.uid = t->p->uid; }
    t->tst = 0x7F | sig << 8 | ev << 16; t->trep = 1; t->tsig = 0;
    struct siginfo s = { .signo = SIGCHLD, .code = 4 }; s.k.pid = t->tid; s.k.uid = t->p->uid; s.k.val = (u64)(sig & 0x7F);
    sig_send_proc(tp, SIGCHLD, &s); wq_wake(&tp->waitq, 1);
    while (t->tst && t->trp && !t->killed && !((t->p->pending | t->pending) & SBIT(SIGKILL))) { t->state = T_STOP; sched(); }
    t->tst = t->trep = 0;
    if (t->tmode == 2) R(t)->rflags |= 0x100;
    return t->tsig;
}
static void go(struct task *t, int sig) { t->tsig = sig; t->tst = t->trep = 0; if (t->state == T_STOP) sched_wake(t); }
static void watch(struct task *t, struct proc *by, u32 opt, int seized) { if (!t->trp) traced++; t->trp = by; t->topt = opt; t->seized = seized; t->tmode = 0; t->tintr = 0; }
static void unwatch(struct task *t) { if (t->trp) traced--; t->trp = 0; t->topt = 0; t->tmode = 0; t->tintr = 0; if (t->regs) R(t)->rflags &= ~0x100ull; }

// Around a system call. The tracer may change the number on the way in and the result on the way out. 1 = skip it.
int pt_enter(struct registers *r) {
    struct task *t = cur; if (t->tmode != 1 && t->tmode != 3) return 0;
    int emu = t->tmode == 3; r->rax = (u64)-ENOSYS; t->tsys = 1; pt_stop(SIGTRAP | (t->topt & 1 ? 0x80 : 0), 0, 0); t->tsys = 0;
    if (emu || (long)r->err_code < 0) return 1;         // the answer is whatever the tracer left in rax
    r->rax = r->err_code; return 0;
}
void pt_leave(void) { struct task *t = cur; if (t->tmode == 1) { t->tsys = 2; pt_stop(SIGTRAP | (t->topt & 1 ? 0x80 : 0), 0, 0); t->tsys = 0; } }
// A new task made by a traced one: does its tracer want it too?
int pt_clone(struct task *t, u64 fl, int exitsig) {
    struct task *me = cur; if (!me->trp || (fl & 0x800000)) return 0;
    int ev = fl & 0x4000 ? 2 : exitsig == SIGCHLD ? 1 : 3; if (!(me->topt & 1u << ev)) return 0;
    watch(t, me->trp, me->topt, me->seized); me->tmsg = (u64)t->tid; if (me->seized) t->tintr = SIGTRAP; else sig_send_task(t, SIGSTOP, 0);
    return ev;
}
void pt_exec(void) { struct task *t = cur; if (!t->trp) return; if (t->topt & 0x10) { t->tmsg = (u64)t->tid; pt_stop(SIGTRAP, 4, 0); } else if (!t->seized) sig_send_task(t, SIGTRAP, 0); }
// A traced thread's last words go to the tracer, unless it's the parent and will hear them anyway.
static void note(struct proc *to, int tid, int code) {
    struct ptnote *n = kzalloc(sizeof *n), **q = &to->notes; n->tid = tid; n->code = code; while (*q) q = &(*q)->next; *q = n;
    struct siginfo s = { .signo = SIGCHLD, .code = code & 0x7F ? 2 : 1 }; s.k.pid = tid; s.k.val = (u64)(code & 0x7F ? code & 0x7F : code >> 8); sig_send_proc(to, SIGCHLD, &s); wq_wake(&to->waitq, 1);
}
void pt_exit(int code) {
    struct task *t = cur; if (!t->trp) return;
    if (t->topt & 0x40) { t->tmsg = (u64)code; pt_stop(SIGTRAP, 6, 0); }
    struct proc *by = t->trp; unwatch(t); if (!by) return;
    if (t->tid == t->p->pid) { t->p->trby = by; owed++; } else note(by, t->tid, code);
}
void pt_proc_gone(struct proc *p) {
    if (p->trby && p->trby != p->parent) note(p->trby, p->pid, p->code);
    if (p->trby) { p->trby = 0; owed--; }
    while (p->notes) { struct ptnote *n = p->notes; p->notes = n->next; kfree(n); }
    if (traced || owed) for (struct proc *k = proc_next(0); k; k = proc_next(k->pid)) {
        if (k->trby == p) { k->trby = 0; owed--; }
        for (struct task *t = k->threads; t; t = t->tnext) if (t->trp == p) { int kill = t->topt & 0x100000; unwatch(t); go(t, 0); if (kill) sig_send_proc(k, SIGKILL, 0); }
    }
}
int pt_wait(struct proc *me, int pid, int keep, int *st, int *any) {
    for (struct ptnote **q = &me->notes, *n; (n = *q); q = &n->next) if (pid <= 0 || pid == n->tid) { int id = n->tid; *st = n->code; if (!keep) { *q = n->next; kfree(n); } return id; }
    if (traced || owed) for (struct proc *k = proc_next(0); k; k = proc_next(k->pid)) {
        if (k->trby == me && pid == k->pid) *any = 1;
        for (struct task *t = k->threads; t; t = t->tnext) if (t->trp == me && (pid > 0 ? t->tid == pid : pid == -1 || k->pgid == (pid ? -pid : me->pgid))) { *any = 1; if (t->trep) { *st = t->tst; if (!keep) t->trep = 0; return t->tid; } }
    }
    return 0;
}
int pt_tracer(struct proc *p) { return p->leader && p->leader->trp ? p->leader->trp->pid : 0; }

// struct user_regs_struct
static void regs_get(struct task *t, u64 *o) {
    struct registers *r = R(t); u64 nr = t->insys ? r->err_code : ~0ull;
    u64 v[27] = { r->r15, r->r14, r->r13, r->r12, r->rbp, r->rbx, r->r11, r->r10, r->r9, r->r8, r->rax, r->rcx, r->rdx, r->rsi, r->rdi, nr, r->rip, r->cs, r->rflags & ~0x100ull, r->rsp, r->ss, t->fsb, t->gsb, t->ds, t->es, t->fs, t->gs };
    memcpy(o, v, sizeof v);
}
static long regs_set(struct task *t, u64 *v) {
    struct registers *r = R(t); if (v[16] >= USER_TOP || v[21] >= USER_TOP || v[22] >= USER_TOP || (v[17] & 3) != 3) return -EIO;
    r->r15 = v[0]; r->r14 = v[1]; r->r13 = v[2]; r->r12 = v[3]; r->rbp = v[4]; r->rbx = v[5]; r->r11 = v[6]; r->r10 = v[7]; r->r9 = v[8]; r->r8 = v[9]; r->rax = v[10]; r->rcx = v[11]; r->rdx = v[12]; r->rsi = v[13]; r->rdi = v[14];
    if (t->insys) r->err_code = v[15];
    r->rip = v[16]; r->rflags = (v[18] & 0x250DD5) | 0x202; r->rsp = v[19]; t->fsb = v[21]; t->gsb = v[22]; t->tiret = 1; return 0;
}
static long fp_set(struct task *t, u64 from, u64 n) {
    if (n < 512) return -EINVAL;
    n = MIN(n, (u64)g_xsize); u8 *b = kmalloc(g_xsize); memcpy(b, t->fpu, g_xsize); if (copy_in(b, from, n)) { kfree(b); return -EFAULT; }
    *(u32 *)(b + 24) &= 0xFFFF; if (g_xmask) { u64 *h = (u64 *)(b + 512); h[0] = n > 512 ? h[0] & g_xmask : h[0] | 3; for (int i = 1; i < 8; i++) h[i] = 0; }
    memcpy(t->fpu, b, g_xsize); kfree(b); return 0;
}
static long regset(struct task *t, int kind, u64 at, int set) {
    struct iov v; if (GET(v, at)) return -EFAULT; u64 b[27], n; long e = 0;
    if (kind == 1) { n = MIN(v.len, sizeof b); regs_get(t, b); if (set) e = copy_in(b, v.base, n) ? -EFAULT : regs_set(t, b); else e = copy_out(v.base, b, n) ? -EFAULT : 0; }
    else if (kind == 2 || kind == 0x202) { n = MIN(v.len, kind == 2 ? 512ul : (u64)g_xsize); if (kind == 0x202 && !g_xmask) return -ENODEV; if (g_xmask) *(u64 *)(t->fpu + 464) = g_xmask; e = set ? fp_set(t, v.base, n) : copy_out(v.base, t->fpu, n) ? -EFAULT : 0; }
    else return -EINVAL;
    v.len = n; return e ? e : PUT(at, v) ? -EFAULT : 0;
}
static long info(struct task *t, u64 at, u64 n) {
    struct { u8 op, pad[3]; u32 arch; u64 ip, sp, v[8]; } s = { .op = (u8)t->tsys, .arch = 0xC000003E, .ip = R(t)->rip, .sp = R(t)->rsp }; struct registers *r = R(t); u64 k = 24;
    if (t->tsys & 1) { u64 a[8] = { r->err_code, r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9, t->tmsg }; memcpy(s.v, a, 64); k = t->tsys == 3 ? 84 : 80; } else if (t->tsys == 2) { s.v[0] = r->rax; s.v[1] = (long)r->rax < 0 && (long)r->rax >= -4095; k = 33; }
    return copy_out(at, &s, MIN(n, k)) ? -EFAULT : (long)k;
}
long do_ptrace(int op, int pid, u64 addr, u64 data) {
    struct proc *me = cur->p; u64 b[27], w;
    if (op == 0) { if (cur->trp) return -EPERM; if (!me->parent) return -EPERM; watch(cur, me->parent, 0, 0); return 0; }
    struct task *t = task_see(pid); if (!t || !t->p || t->kthread) return -ESRCH;
    if (op == 16 || op == 0x4206) {
        if (t->p == me || t->trp || t->p == g_init || !can_peek(t->p)) return -EPERM;
        if (op == 0x4206 && (addr || data & ~0x3000FFull)) return -EIO;
        watch(t, me, op == 16 ? 0 : (u32)data, op != 16); if (op == 16) sig_send_task(t, SIGSTOP, 0); return 0;
    }
    if (t->trp != me) return -ESRCH;
    if (op == 0x4207) { if (!t->seized) return -EIO; t->tintr = SIGTRAP; if (t->state != T_STOP) prod(t); return 0; }
    if (op == 8) { sig_send_proc(t->p, SIGKILL, 0); return 0; }
    if (!t->tst || t->state != T_STOP) return -ESRCH;
    int sig = (int)data; if ((op == 7 || op == 9 || op == 17 || op == 24 || op == 31) && (data > NSIG)) return -EIO;
    switch (op) {
    case 1: case 2: return mm_poke(t->mm, addr, &w, 8, 0) ? -EIO : PUT(data, w) ? -EFAULT : 0;
    case 4: case 5: return mm_poke(t->mm, addr, &data, 8, 1) ? -EIO : 0;
    case 3: if (addr & 7 || addr >= 912) return -EIO; regs_get(t, b); w = addr < sizeof b ? b[addr / 8] : 0; return PUT(data, w) ? -EFAULT : 0;
    case 6: if (addr & 7 || addr >= 912) return -EIO; if (addr >= sizeof b) return data ? -EINVAL : 0; regs_get(t, b); b[addr / 8] = data; return regs_set(t, b);
    case 7: case 9: case 24: case 31: R(t)->rflags &= ~0x100ull; t->tmode = op == 7 ? 0 : op == 9 ? 2 : op == 24 ? 1 : 3; go(t, sig); return 0;
    case 12: regs_get(t, b); return copy_out(data, b, sizeof b) ? -EFAULT : 0;
    case 13: return copy_in(b, data, sizeof b) ? -EFAULT : regs_set(t, b);
    case 14: return copy_out(data, t->fpu, 512) ? -EFAULT : 0;
    case 15: return fp_set(t, data, 512);
    case 17: unwatch(t); go(t, sig); return 0;
    case 0x4200: if (data & ~0x3000FFull) return -EINVAL; t->topt = (u32)data; return 0;
    case 0x4201: return PUT(data, t->tmsg) ? -EFAULT : 0;
    case 0x4202: return PUT(data, t->tsi) ? -EFAULT : 0;
    case 0x4203: return GET(t->tsi, data) ? -EFAULT : 0;
    case 0x4204: case 0x4205: return regset(t, (int)addr, data, op == 0x4205);
    case 0x4208: return 0;
    case 0x420A: return addr != 8 ? -EINVAL : PUT(data, t->mask) ? -EFAULT : 0;
    case 0x420B: if (addr != 8 || GET(w, data)) return -EINVAL; t->mask = w & ~(SBIT(SIGKILL) | SBIT(SIGSTOP)); return 0;
    case 0x420E: return info(t, data, addr);
    } return -EIO;
}
