// Tasks and processes: birth, exec, death and picking up after them.
#include "k.h"

static struct task *thash[256];
static struct proc *phash[256];
static int next_id = 1;
struct proc *g_init;
struct tls_desc { u32 n, base, lim, fl; };
u64 vdso_map(struct mm *m);
extern char fork_ret[], kthread_ret[];

static int new_id(void) {
    for (;;) {
        int n = next_id++;
        if (next_id > 4000000) next_id = 300;
        if (!task_find(n) && !proc_find(n)) return n;
    }
}
struct task *task_find(int id) { for (struct task *t = thash[id & 255]; t; t = t->hnext) if (t->tid == id) return t; return 0; }
struct proc *proc_find(int id) { for (struct proc *p = phash[id & 255]; p; p = p->hnext) if (p->pid == id) return p; return 0; }
struct proc *proc_next(int id) {
    struct proc *b = 0;
    for (int i = 0; i < 256; i++) for (struct proc *p = phash[i]; p; p = p->hnext) if (p->pid > id && (!b || p->pid < b->pid)) b = p;
    return b;
}

static struct task *task_alloc(void) {
    struct task *t = kzalloc(sizeof *t);
    if (!t) return 0;
    struct page *s = alloc_pages(3, 0);
    if (!s) { kfree(t); return 0; }
    t->kstack = pg_va(s);
    *(u64 *)t->kstack = 0x7468756E646572ull;
    return t;
}
struct task *idle_task(int id) {
    struct task *t = task_alloc();
    t->tid = 0; t->state = T_RUN; t->oncpu = 1; t->lastcpu = id; t->kthread = 1;
    strlcpy(t->comm, "idle", 16);
    return t;
}
void sched_init(void) { g_cpu[0].idle = g_cpu[0].curt = idle_task(0); g_cpu[0].kstack = (u64)g_cpu[0].idle->kstack + 32768; }

struct task *task_new_kernel(void (*fn)(void *), void *arg, const char *name) {
    struct task *t = task_alloc();
    t->tid = new_id(); t->kthread = 1; t->kfn = fn; t->karg = arg; t->state = T_SLEEP;
    strlcpy(t->comm, name, 16);
    u64 *sp = (u64 *)(t->kstack + 32768 - 16);
    *--sp = (u64)kthread_ret;
    for (int i = 0; i < 6; i++) *--sp = 0;
    t->rsp = (u64)sp;
    t->hnext = thash[t->tid & 255]; thash[t->tid & 255] = t;
    sched_wake(t);
    return t;
}
static void unhash_task(struct task *t) { struct task **q = &thash[t->tid & 255]; while (*q && *q != t) q = &(*q)->hnext; if (*q) *q = t->hnext; }

static struct task *dead_list;
static void bury(void) {
    // Stacks of tasks that finished on some CPU and have since left it.
    struct task **q = &dead_list;
    while (*q) {
        struct task *t = *q;
        if (__atomic_load_n(&t->oncpu, __ATOMIC_ACQUIRE)) { q = &t->qn; continue; }
        *q = t->qn;
        if (t->fpu) kfree(t->fpu);
        free_pages(va_pg(t->kstack), 3);
        kfree(t);
    }
}

static struct proc *proc_new(void) {
    struct proc *p = kzalloc(sizeof *p);
    p->umask = 022; p->exit_signal = SIGCHLD; p->dumpable = 1;
    p->start_ns = now_ns();
    for (int i = 0; i < 16; i++) p->rlim[i][0] = p->rlim[i][1] = FOREVER;
    p->rlim[3][0] = 8ull << 20; p->rlim[7][0] = 65536; p->rlim[7][1] = 1048576; p->rlim[4][0] = 0;
    p->rlim[8][0] = p->rlim[8][1] = 1ull << 30; p->rlim[6][0] = p->rlim[6][1] = 60000;
    p->rlim[13][0] = p->rlim[13][1] = 40; p->rlim[14][0] = p->rlim[14][1] = 99;
    return p;
}
static void proc_link(struct proc *p, int id) { p->pid = id; p->hnext = phash[id & 255]; phash[id & 255] = p; }
static void adopt(struct proc *par, struct proc *p) { p->ppc = 0; p->parent = par; p->sib = par->kids; par->kids = p; }

u8 *fpu_new(const u8 *from) {
    u8 *f = kmalloc(MAX(g_xsize, 576u));
    memcpy(f, from ? from : g_fpu_clean, g_xsize);
    return f;
}

// ---- clone
#define CLONE_VM 0x100
#define CLONE_FS 0x200
#define CLONE_FILES 0x400
#define CLONE_SIGHAND 0x800
#define CLONE_PIDFD 0x1000
#define CLONE_VFORK 0x4000
#define CLONE_PARENT 0x8000
#define CLONE_THREAD 0x10000
#define CLONE_SETTLS 0x80000
#define CLONE_PARENT_SETTID 0x100000
#define CLONE_CHILD_CLEARTID 0x200000
#define CLONE_CHILD_SETTID 0x1000000
#define CLONE_CLEAR_SIGHAND 0x100000000ull
#define CLONE_NEWMASK 0x7E020080
struct file *pidfd_file(struct proc *p, int tid, u32 fl); void pidfd_thread_over(struct proc *p, int tid);

long do_clone(struct registers *r, u64 fl, u64 sp, u64 ptid, u64 ctid, u64 tls, u64 pidfd, int exitsig) {
    struct task *me = cur; struct proc *pp = me->p;
    if (fl & CLONE_NEWMASK && fl & (CLONE_THREAD | CLONE_PARENT)) return -EINVAL;
    if (!(fl & CLONE_THREAD)) { long e = ns_check(fl); if (e) return e; }
    if ((fl & CLONE_THREAD) && !(fl & CLONE_SIGHAND)) return -EINVAL;
    if ((fl & CLONE_SIGHAND) && !(fl & CLONE_VM)) return -EINVAL;
    bury();
    if (g_free_pages < g_memmin) mem_wait();
    if (g_free_pages < 512 && !page_reclaim(1024)) return -ENOMEM;
    struct task *t = task_alloc();
    if (!t) return -ENOMEM;
    fpu_save(me->fpu);
    t->fpu = fpu_new(me->fpu);
    t->fsb = fl & CLONE_SETTLS ? tls : rdmsr(0xC0000100); t->gsb = rdmsr(0xC0000102);
    memcpy(t->tls32, me->tls32, sizeof t->tls32); void seg_save(struct task *); seg_save(t);
    t->mask = me->mask; t->nice = me->nice; t->vrun = me->vrun; t->lastcpu = me->lastcpu;
    memcpy(t->comm, me->comm, 16);
    if (fl & CLONE_VM) { t->mm = me->mm; t->mm->ref++; }
    else if (!(t->mm = mm_fork(me->mm))) { free_pages(va_pg(t->kstack), 3); kfree(t->fpu); kfree(t); return -ENOMEM; }
    if (fl & CLONE_FILES) { t->fd = me->fd; t->fd->ref++; } else t->fd = fdt_clone(me->fd);
    if (fl & CLONE_SIGHAND) { t->sh = me->sh; t->sh->ref++; }
    else {
        t->sh = kmalloc(sizeof *t->sh); *t->sh = *me->sh; t->sh->ref = 1;
        if (fl & CLONE_CLEAR_SIGHAND) for (int i = 0; i < NSIG; i++) if (t->sh->a[i].fn != 1) memset(&t->sh->a[i], 0, sizeof t->sh->a[i]);
    }
    if (!(fl & CLONE_VM) || (fl & CLONE_VFORK)) { t->alt_sp = me->alt_sp; t->alt_sz = me->alt_sz; t->alt_fl = me->alt_fl; } else t->alt_fl = 2;
    t->tid = new_id();
    struct proc *p = pp;
    if (!(fl & CLONE_THREAD)) {
        p = proc_new();
        proc_link(p, t->tid);
        p->pgid = pp->pgid; p->sid = pp->sid; p->tty = pp->tty; p->umask = pp->umask; p->nnp = pp->nnp; p->persona = pp->persona; p->oom = pp->oom; p->oomlo = pp->oomlo;
        p->uid = pp->uid; p->euid = pp->euid; p->suid = pp->suid; p->gid = pp->gid; p->egid = pp->egid; p->sgid = pp->sgid; p->keepcaps = pp->keepcaps; p->capk = pp->capk;
        memcpy(p->groups, pp->groups, sizeof p->groups); p->ngroups = pp->ngroups;
        memcpy(p->rlim, pp->rlim, sizeof p->rlim); memcpy(p->comm, pp->comm, 16);
        p->cwd = pp->cwd; d_get(p->cwd); p->root = pp->root; d_get(p->root);
        p->exit_signal = exitsig; p->dumpable = pp->dumpable; p->ptid = fl & CLONE_PARENT ? pp->ptid : me->tid;
        p->leader = t;
        adopt((fl & CLONE_PARENT) && pp->parent ? pp->parent : pp, p);
        if (fl & CLONE_FS) { static int groups; if (!pp->fsg) pp->fsg = ++groups; p->fsg = pp->fsg; }
        long e = ns_clone(p, pp, fl & CLONE_NEWMASK); if (e) kprintf("[clone] %d\n", (int)e);
    }
    t->sec = me->sec; sec_get(t->sec); t->seccomp = me->seccomp;
    t->p = p; ns_number(t); t->tnext = p->threads; p->threads = t; p->nthreads++;
    t->hnext = thash[t->tid & 255]; thash[t->tid & 255] = t;

    struct registers *c = (struct registers *)(t->kstack + 32768) - 1;
    *c = *r; c->rax = 0;
    if (sp) c->rsp = sp;
    u64 *k = (u64 *)c;
    *--k = (u64)fork_ret;
    for (int i = 0; i < 6; i++) *--k = 0;
    t->rsp = (u64)k; t->regs = c;
    if (fl & CLONE_CHILD_CLEARTID) t->ctid = ctid;
    int seen = ns_tid(t);                         // our number for it. It may well think it is 1
    if (fl & CLONE_PARENT_SETTID) PUT(ptid, seen);
    if (fl & CLONE_CHILD_SETTID) {
        if (fl & CLONE_VM) PUT(ctid, t->utid);
        else { u64 pa = 0; if (uok(ctid, 4) && !mm_fault(t->mm, ctid, 1, 0)) pa = mm_phys(t->mm, ctid); if (pa) *(u32 *)P2V(pa) = (u32)t->utid; }
    }
    int tid = t->tid;
    if (fl & CLONE_PIDFD) { int fd = fd_install(pidfd_file(p, fl & CLONE_THREAD ? tid : 0, 0), 0, 1); PUT(pidfd, fd); }
    if (g_trace) kprintf("[%d %s] clone %lx -> %d\n", me->tid, me->comm, fl, tid);
    int ev = me->trp ? pt_clone(t, fl, exitsig) : 0;
    t->state = T_SLEEP; sched_wake(t);
    if (fl & CLONE_VFORK) p->vforked = 1;
    if (ev) pt_stop(SIGTRAP, ev, 0);
    if (fl & CLONE_VFORK) {
        while ((p = proc_find(tid)) && p->vforked && !me->killed) sleep_hard(&p->vforkq);
        if (me->trp && me->topt & 0x20) { me->tmsg = (u64)tid; pt_stop(SIGTRAP, 5, 0); }
    }
    return seen;
}

// ---- exec
struct ehdr { u8 id[16]; u16 type, mach; u32 ver; u64 entry, phoff, shoff; u32 fl; u16 ehsz, phsz, phn, shsz, shn, shstr; };
struct phdr { u32 type, fl; u64 off, va, pa, fsz, msz, align; };

static long load_elf(struct mm *m, struct file *f, struct ehdr *h, u64 *base, u64 *top, u64 *phva) {
    if (memcmp(h->id, "\177ELF\2\1", 6) || h->mach != 62 || (h->type != 2 && h->type != 3) || h->phsz != 56 || !h->phn || h->phn > 128) return -ENOEXEC;
    struct phdr *ph = kmalloc((u64)h->phn * 56);
    long r = file_kread(f, h->phoff, ph, (u64)h->phn * 56);
    if (r != h->phn * 56) { kfree(ph); return -ENOEXEC; }
    u64 lo = ~0ull, hi = 0, al = PG_SZ;
    for (int i = 0; i < h->phn; i++) if (ph[i].type == 1) { lo = MIN(lo, PG_DN(ph[i].va)); hi = MAX(hi, PG_UP(ph[i].va + ph[i].msz)); if (ph[i].align > al && ph[i].align <= 0x200000) al = ph[i].align; }
    if (hi <= lo) { kfree(ph); return -ENOEXEC; }
    u64 bias = 0;
    if (h->type == 3) {
        if (*base) bias = (*base & ~(al - 1)) - lo;
        else { long a = mm_map(m, 0, hi - lo + al, 0, MAP_PRIVATE | MAP_ANON, 0, 0); if (a < 0) { kfree(ph); return a; } mm_unmap(m, (u64)a, (u64)a + hi - lo + al); bias = (((u64)a + al - 1) & ~(al - 1)) - lo; }
    }
    *top = 0; if (phva) *phva = 0;
    for (int i = 0; i < h->phn; i++) {
        struct phdr *p = &ph[i];
        if (p->type != 1 || !p->msz) continue;
        u32 prot = (p->fl & 4 ? 1 : 0) | (p->fl & 2 ? 2 : 0) | (p->fl & 1 ? 4 : 0);
        u64 a = bias + PG_DN(p->va), pad = p->va & 4095, fe = bias + PG_UP(p->va + p->fsz), me = bias + PG_UP(p->va + p->msz);
        if (p->fsz) { r = mm_map(m, a, p->fsz + pad, prot, MAP_PRIVATE | MAP_FIXED, f, PG_DN(p->off)); if (r < 0) { kfree(ph); return r; } }
        else fe = a;
        if (me > fe) { r = mm_map(m, fe, me - fe, prot, MAP_PRIVATE | MAP_FIXED | MAP_ANON, 0, 0); if (r < 0) { kfree(ph); return r; } }
        u64 z = bias + p->va + p->fsz;
        if (p->msz > p->fsz && (z & 4095) && p->fsz) {
            if (mm_fault(m, z, (prot & 2) != 0, 0)) { kfree(ph); return -EFAULT; }
            u64 pa = mm_phys(m, z);
            if (pa && (prot & 2)) memset(P2V(pa), 0, PG_SZ - (z & 4095));
        }
        *top = MAX(*top, bias + p->va + p->msz);
        if (phva && h->phoff >= p->off && h->phoff < p->off + p->fsz) *phva = bias + p->va + (h->phoff - p->off);
    }
    *base = bias;
    kfree(ph);
    return 0;
}

// Write into a mm that isn't loaded yet.
static int poke(struct mm *m, u64 va, const void *s, u64 n) {
    while (n) {
        if (mm_fault(m, va, 1, 0)) return -EFAULT;
        u64 pa = mm_phys(m, va), k = MIN(n, PG_SZ - (va & 4095));
        if (!pa) return -EFAULT;
        memcpy(P2V(pa), s, k); va += k; s = (const char *)s + k; n -= k;
    }
    return 0;
}

static void kill_others(void) {
    struct task *me = cur; struct proc *p = me->p;
    for (struct task *t = p->threads; t; t = t->tnext) if (t != me) { t->killed = 1; prod(t); }
    while (p->nthreads > 1) sleep_hard(&p->exitq);
}

extern u32 g_fsgs;
long do_exec(struct registers *r, struct file *f, const char *path, char **argv, char **envp) {
    char hdr[256], *ipath = 0, *iarg = 0;
    struct file *main = f; file_get(main);
    int argc = 0, envc = 0;
    while (argv[argc]) argc++;
    while (envp[envc]) envc++;
    char **av = kmalloc((u64)(argc + 16) * 8);
    memcpy(av, argv, (u64)(argc + 1) * 8);
    struct ehdr h, ih;
    char lines[2][256]; int nl = 0;
    char *cbuf = kmalloc(8192), *cp = cbuf; strlcpy(cp, path, 4096);
    long e = -ENOEXEC;
    struct mm *m = 0; struct file *interp = 0;
    for (;;) {
        memset(hdr, 0, sizeof hdr);
        long n = file_kread(main, 0, hdr, 255);
        if (n < 4) goto bad;
        if (hdr[0] != '#' || hdr[1] != '!') break;
        if (nl == 2) { e = -ELOOP; goto bad; }
        char *l = lines[nl]; memcpy(l, hdr + 2, 253);
        l[strcspn(l, "\n")] = 0;
        while (*l == ' ' || *l == '\t') l++;
        ipath = l; while (*l && *l != ' ' && *l != '\t') l++;
        iarg = 0;
        if (*l) { *l++ = 0; while (*l == ' ' || *l == '\t') l++; if (*l) { iarg = l; int k = (int)strlen(l); while (k && (l[k - 1] == ' ' || l[k - 1] == '\t' || l[k - 1] == '\r')) l[--k] = 0; } }
        int add = iarg ? 2 : 1;
        memmove(av + add, av, (u64)(argc + 1) * 8); argc += add;
        av[0] = ipath; if (iarg) av[1] = iarg;
        av[add] = cp;
        nl++;
        struct file *nf = file_open(0, ipath, 0, 0);
        if (IS_ERR(nf)) { e = PTR_ERR(nf); goto bad; }
        file_put(main); main = nf;
        cp = cbuf + 4096 * (nl & 1); if (nl < 2) strlcpy(cp, ipath, 4096);
    }
    memcpy(&h, hdr, sizeof h);
    if (memcmp(h.id, "\177ELF", 4)) goto bad;
    m = mm_new();
    if (!m) { e = -ENOMEM; goto bad; }
    u64 base = 0, top = 0, ibase = 0, itop = 0, phva = 0, entry;
    // Everybody lands somewhere else every time, so an exploit can't count on addresses. gdb turns it off with personality().
    extern char g_cmdline[]; int mix = !(cur->p->persona & 0x40000) && !strstr(g_cmdline, "noaslr"); u64 st = 0x7FFFFFFFE000ull - (mix ? krand() % (1u << 22) : 0) * 4096ull;
    if (mix) m->ceil = m->hint = PG_DN(st) - (128ull << 20) - (u64)(krand() & 0xFFFFFFF) * 4096;
    if (h.type == 3) base = 0x555555554000ull + (mix ? (u64)(krand() & 0xFFFFFFF) * 4096 : 0);
    if ((e = load_elf(m, main, &h, &base, &top, &phva))) goto bad;
    entry = base + h.entry;
    struct phdr ph; char ip[256];
    int xstack = 1;
    for (int i = 0; i < h.phn; i++) {
        if (file_kread(main, h.phoff + (u64)i * 56, &ph, 56) != 56) break;
        if (ph.type == 0x6474E551) xstack = ph.fl & 1;
        if (ph.type == 3 && !interp) {
            if (ph.fsz >= 256 || file_kread(main, ph.off, ip, ph.fsz) != (long)ph.fsz) { e = -ENOEXEC; goto bad; }
            ip[ph.fsz] = 0;
            interp = file_open(0, ip, 0, 0);
            if (IS_ERR(interp)) { e = PTR_ERR(interp); interp = 0; goto bad; }
        }
    }
    if (interp) {
        if (file_kread(interp, 0, &ih, sizeof ih) != sizeof ih) { e = -ENOEXEC; goto bad; }
        if ((e = load_elf(m, interp, &ih, &ibase, &itop, 0))) goto bad;
        entry = ibase + ih.entry;
    }
    m->brk0 = m->brk = PG_UP(top) + (mix ? krand() % 8192 : 0) * 4096ull;
    // Stack: strings on top, then auxv, envp, argv, argc.
    e = mm_map(m, st - 0x21000, 0x21000, xstack ? 7 : 3, MAP_PRIVATE | MAP_ANON | MAP_FIXED | MAP_GROWSDOWN, 0, 0);
    if (e < 0) goto bad;
    u64 vdso = vdso_map(m);
    m->stack_top = st;
    u64 sp = st - 8 - (mix ? krand() & 0xFF0 : 0), need = 0;
    for (int i = 0; i < argc; i++) need += strlen(av[i]) + 1;
    for (int i = 0; i < envc; i++) need += strlen(envp[i]) + 1;
    if (need > 6ull << 20) { e = -E2BIG; goto bad; }
    u64 *vec = kmalloc((u64)(argc + envc + 64) * 8), *q = vec;
    u64 xfn = sp -= strlen(path) + 1; poke(m, xfn, path, strlen(path) + 1);
    u64 plat = sp -= 7; poke(m, plat, "x86_64", 7);
    u8 rnd[16]; krand_bytes(rnd, 16);
    u64 rn = sp = (sp - 16) & ~15ull; poke(m, rn, rnd, 16);
    sp -= need; u64 s = sp; m->arg0 = s;
    *q++ = (u64)argc;
    for (int i = 0; i < argc; i++) { u64 n = strlen(av[i]) + 1; if (poke(m, s, av[i], n)) { e = -E2BIG; kfree(vec); goto bad; } *q++ = s; s += n; }
    *q++ = 0; m->arg1 = m->env0 = s;
    for (int i = 0; i < envc; i++) { u64 n = strlen(envp[i]) + 1; if (poke(m, s, envp[i], n)) { e = -E2BIG; kfree(vec); goto bad; } *q++ = s; s += n; }
    *q++ = 0; m->env1 = s;
    struct proc *p = cur->p; u32 a, b, c, hw; cpuid(1, 0, &a, &b, &c, &hw);
    u64 *ax = q;
#define AUX(k, v) (*q++ = (k), *q++ = (u64)(v))
    if (vdso) AUX(33, vdso);
    AUX(16, hw); AUX(6, 4096); AUX(17, 100); AUX(3, phva); AUX(4, 56); AUX(5, h.phn); AUX(7, ibase); AUX(8, 0); AUX(9, base + h.entry);
    AUX(11, uid_in(p->uid)); AUX(12, uid_in(p->euid)); AUX(13, gid_in(p->gid)); AUX(14, gid_in(p->egid)); AUX(23, 0); AUX(25, rn); AUX(26, g_fsgs * 2); AUX(31, xfn); AUX(15, plat); AUX(51, 3632); AUX(0, 0);
    memcpy(m->auxv, ax, MIN((u64)(q - ax) * 8, sizeof m->auxv));
    u64 n = (u64)(q - vec) * 8;
    sp = (sp - n) & ~15ull;
    e = poke(m, sp, vec, n); kfree(vec);
    if (e) goto bad;

    // No way back from here.
    struct task *t = cur;
    kill_others();
    if (t->tid != p->pid) {
        // The leader is gone; whoever calls exec inherits its number.
        unhash_task(t); t->tid = p->pid; t->hnext = thash[t->tid & 255]; thash[t->tid & 255] = t; p->leader = t; memcpy(t->v, p->v, sizeof t->v); t->utid = p->upid;
    }
    struct mm *old = t->mm;
    if (t->ctid) { u32 z = 0; PUT(t->ctid, z); futex_wake_addr(t->mm, t->ctid, 1); t->ctid = 0; }
    t->robust = 0; t->rseq = 0;
    m->exef = main; d_path(main->d, m->exe, sizeof m->exe);
    t->mm = m; mm_use(m); mm_put(old);
    if (interp) file_put(interp);
    if (t->sh->ref > 1) { struct sighand *ns = kmalloc(sizeof *ns); *ns = *t->sh; ns->ref = 1; t->sh->ref--; t->sh = ns; }
    for (int i = 0; i < NSIG; i++) if (t->sh->a[i].fn > 1) memset(&t->sh->a[i], 0, sizeof t->sh->a[i]);
    if (t->fd->ref > 1) { struct fdt *nf = fdt_clone(t->fd); fdt_put(t->fd); t->fd = nf; }
    fdt_cloexec(t->fd);
    t->alt_sp = t->alt_sz = 0; t->alt_fl = 2;
    p->keepcaps = p->capk = p->fsg = 0; if (p->un && uid_in(p->euid)) p->cap[0] = p->cap[1] = 0;
    if (p->nnp || p->un || (main->d && main->d->m && main->d->m->fl & 2)) { }           // promised never to gain rights
    else if (main->i->mode & 04000) { p->euid = p->suid = main->i->uid; t->pdeath = 0; }
    if (!p->nnp && !p->un && !(main->d && main->d->m && main->d->m->fl & 2) && main->i->mode & 02000 && main->i->mode & 010) p->egid = p->sgid = main->i->gid;
    const char *bn = strrchr(path, '/'); bn = bn ? bn + 1 : path;
    strlcpy(t->comm, bn, 16); strlcpy(p->comm, bn, 16);
    if (g_trace) kprintf("[%d] exec %s\n", t->tid, path);
    memcpy(t->fpu, g_fpu_clean, g_xsize); fpu_load(t->fpu);
    wrmsr(0xC0000100, 0); wrmsr(0xC0000102, 0); t->fsb = t->gsb = 0; memset(t->tls32, 0, sizeof t->tls32); void seg_load(struct task *); t->fs = t->gs = t->ds = t->es = 0; seg_load(t); wrmsr(0xC0000100, 0); wrmsr(0xC0000102, 0);
    u64 num = r->int_no;
    memset(r, 0, sizeof *r);
    r->int_no = num; r->err_code = 59; r->rip = entry; r->rsp = sp; r->cs = SEL_UCODE; r->ss = SEL_UDATA; r->rflags = 0x202;
    if (p->vforked) { p->vforked = 0; wq_wake(&p->vforkq, 1); }
    kfree(av); kfree(cbuf);
    if (t->trp) pt_exec();
    return 0;
bad:
    if (interp) file_put(interp);
    file_put(main); kfree(av); kfree(cbuf);
    if (m) mm_put(m);
    return e;
}

// ---- exit
static void robust_walk(struct task *t) {
    u64 head = t->robust, next, off[2], n = 0;
    if (!head || GET(next, head) || copy_in(off, head + 8, 16)) return;
    while ((next & ~1ull) != head && n++ < 2048) {
        u64 e = next & ~1ull; u32 w;
        if (GET(next, e)) return;
        u64 fa = e + off[0];
        if (e != off[1] && !GET(w, fa) && (w & 0x3FFFFFFF) == (u32)t->utid) { w = (w & 0x80000000u) | 0x40000000u; PUT(fa, w); futex_wake_addr(t->mm, fa, 1); }
    }
    if (off[1]) { u64 fa = (off[1] & ~1ull) + off[0]; u32 w; if (!GET(w, fa) && (w & 0x3FFFFFFF) == (u32)t->utid) { w = 0x40000000u; PUT(fa, w); futex_wake_addr(t->mm, fa, 1); } }
}
void ptimers_free(struct proc *p);
void locks_drop_proc(int pid);
void tty_leader_gone(struct proc *p);

NORETURN void task_exit(int code) {
    struct task *t = cur; struct proc *p = t->p;
    if (t->tid == 1) { kprintf("init is gone (status %x)\n", code); panic("nothing left to run"); }
    if (g_trace) kprintf("[%d %s] exit %x\n", t->tid, t->comm, code);
    if (t->trp) pt_exit(code);
    if (t->mm) {
        robust_walk(t);
        if (t->ctid) { u32 z = 0; if (t->mm->ref > 1) { PUT(t->ctid, z); futex_wake_addr(t->mm, t->ctid, 1); } t->ctid = 0; }
    }
    timer_del(&t->tm);
    struct mm *m = t->mm;
    if (m) { t->mm = 0; mm_use(0); mm_put(m); }      // lets go of the big lock for a while, so before the rest comes apart
    if (t->fd) { struct fdt *f = t->fd; t->fd = 0; fdt_put(f); }
    if (t->sh && !--t->sh->ref) kfree(t->sh);
    t->sh = 0;
    sig_flush(&t->sq); sec_put(t->sec); t->sec = 0;
    unhash_task(t);
    if (p) {
        pidfd_thread_over(p, t->tid);
        struct task **q = &p->threads; while (*q != t) q = &(*q)->tnext; *q = t->tnext;
        p->utime += t->utime; p->stime += t->stime;
        if (p->leader == t) p->leader = 0;
        for (struct proc *k = p->kids; k; k = k->sib) if (k->ptid == t->tid) {       // some children asked to hear about this
            int s = 0; for (struct task *x = k->threads; x; x = x->tnext) if (x->pdeath) s = (int)x->pdeath;
            k->ptid = p->threads ? p->threads->tid : 0; if (s) sig_send_proc(k, s, 0);
        }
        if (!p->exiting) p->code = code;
        if (!--p->nthreads) {
            timer_del(&p->itimer); ptimers_free(p); locks_drop_proc(p->pid);
            sig_flush(&p->sq); tty_leader_gone(p);
            d_put(p->cwd); d_put(p->root); p->cwd = p->root = 0; { struct mns *n = p->mns; p->mns = 0; mns_put(n); }
            ns_leave(p);
            struct proc *re = ns_heir(p);
            for (struct proc *a = p->parent; a; a = a->parent) if (a->subreaper && !a->zombie && a->ns == p->ns) { re = a; break; }
            while (p->kids) {
                struct proc *k = p->kids; p->kids = k->sib;
                adopt(re, k); k->exit_signal = SIGCHLD;
                if (k->zombie) { wq_wake(&re->waitq, 1); sig_send_proc(re, SIGCHLD, 0); }
            }
            p->zombie = 1; pt_proc_gone(p);
            if (p->vforked) { p->vforked = 0; }
            wq_wake(&p->vforkq, 1); wq_wake(&p->exitq, POLLIN);
            struct proc *par = p->parent;
            struct siginfo si = { .signo = SIGCHLD, .code = (p->code & 0x7F) ? 2 : 1 };
            si.k.pid = p->pid; si.k.uid = p->uid; si.k.val = (u64)(p->code & 0x7F ? p->code & 0x7F : p->code >> 8);
            int ign = 0;
            if (par->threads && par->threads->sh) { struct ksigact *sa = &par->threads->sh->a[SIGCHLD - 1]; ign = p->exit_signal == SIGCHLD && (sa->fn == 1 || (sa->flags & 2)); }
            if (p->exit_signal) sig_send_proc(par, p->exit_signal, &si);
            if (ign) { void reap(struct proc *); reap(p); }
            wq_wake(&par->waitq, 1);
        } else wq_wake(&p->exitq, 1);
    }
    t->state = T_DEAD; t->qn = dead_list; dead_list = t;
    sched();
    panic("a dead task came back"); for (;;) {}
}
void reap(struct proc *p) {
    struct proc **q = &p->parent->kids; while (*q && *q != p) q = &(*q)->sib;
    if (*q) *q = p->sib;
    p->parent->cutime += p->utime + p->cutime; p->parent->cstime += p->stime + p->cstime;
    q = &phash[p->pid & 255]; while (*q && *q != p) q = &(*q)->hnext;
    if (*q) *q = p->hnext;
    // pidfds and vfork waiters may still look at it for a moment
    p->parent = 0; p->hnext = 0;
    void pidfd_orphan(struct proc *); pidfd_orphan(p); ns_free(p);
    kfree(p);
}
NORETURN void proc_exit(int code) {
    struct proc *p = cur->p;
    if (!p->exiting) {
        p->exiting = 1; p->code = code;
        for (struct task *t = p->threads; t; t = t->tnext) if (t != cur) { t->killed = 1; prod(t); }
    }
    task_exit(code);
}

long do_wait4(int pid, u64 st, int opt, u64 ru, struct siginfo *si) {
    struct proc *me = cur->p;
    int want_exit = si ? opt & 4 : 1, want_stop = opt & 2, want_cont = opt & 8;
    for (;;) {
        int any = 0;
        for (struct proc *k = me->kids; k; k = k->sib) {
            if (pid > 0 ? ns_pid(k) != pid : pid == 0 ? k->pgid != me->pgid : pid < -1 && ns_num(k->pgid) != -pid) continue;
            any = 1;
            int s = -1, id = ns_pid(k);
            if (k->zombie && want_exit) s = k->code;
            else if (k->stop_note && want_stop) s = 0x7F | k->stop_note << 8;
            else if (k->cont_note && want_cont) s = 0xFFFF;
            if (s == -1) continue;
            if (si) {
                memset(si, 0, sizeof *si); si->signo = SIGCHLD; si->k.pid = id; si->k.uid = k->uid;
                if (k->zombie) { si->code = s & 0x7F ? 2 : 1; si->k.val = (u64)(s & 0x7F ? s & 0x7F : s >> 8 & 0xFF); }
                else { si->code = s == 0xFFFF ? 6 : 5; si->k.val = (u64)(s == 0xFFFF ? SIGCONT : s >> 8); }
            }
            u64 tv[18] = { 0 };
            tv[0] = (k->utime + k->cutime) / 1000000000; tv[1] = (k->utime + k->cutime) / 1000 % 1000000;
            tv[2] = (k->stime + k->cstime) / 1000000000; tv[3] = (k->stime + k->cstime) / 1000 % 1000000; tv[4] = 40000;
            if (!(opt & 0x1000000)) { if (k->zombie) reap(k); else k->stop_note = k->cont_note = 0; }
            if (st && PUT(st, s)) return -EFAULT;
            if (ru && copy_out(ru, tv, 144)) return -EFAULT;
            return id;
        }
        int ts = 0, gid = pid; if (me->ns && pid > 0) { struct task *x = task_see(pid); gid = x ? x->tid : pid; }
        int tid = pt_wait(me, gid, (opt & 0x1000000) != 0, &ts, &any);
        if (tid) {
            if (me->ns) { struct task *x = task_find(tid); if (x) tid = ns_tid(x); }
            if (si) { memset(si, 0, sizeof *si); si->signo = SIGCHLD; si->k.pid = tid; int stop = (ts & 0xFF) == 0x7F; si->code = stop ? 4 : ts & 0x7F ? 2 : 1; si->k.val = (u64)(stop ? ts >> 8 : ts & 0x7F ? ts & 0x7F : ts >> 8 & 0xFF); }
            if (st && PUT(st, ts)) return -EFAULT;
            return tid;
        }
        if (!any) return -ECHILD;
        if (opt & 1) return 0;
        int r = sleep_on(&me->waitq, FOREVER);
        if (r) return r;
    }
}

struct proc *user_boot(const char *path, char **argv, char **envp) {
    // Turns the calling kernel thread into process 1.
    struct task *t = cur;
    struct proc *p = proc_new();
    unhash_task(t); t->tid = 1; t->hnext = thash[1]; thash[1] = t;
    if (next_id < 300) next_id = 300;
    proc_link(p, 1); p->pgid = p->sid = p->upid = p->v[0] = t->utid = t->v[0] = 1;
    struct dentry *root = path_walk(0, "/", 0, 0);
    p->cwd = root; d_get(root); p->root = root; p->mns = g_mns; g_mns->ref++;
    t->p = p; p->threads = p->leader = t; p->nthreads = 1; t->kthread = 0;
    t->fd = kzalloc(sizeof *t->fd); t->fd->ref = 1;
    t->sh = kzalloc(sizeof *t->sh); t->sh->ref = 1;
    t->fpu = fpu_new(0);
    t->mm = mm_new(); mm_use(t->mm);
    g_init = p;
    struct file *c = file_open(0, "/dev/console", O_RDWR, 0);
    if (!IS_ERR(c)) { fd_install(c, 0, 0); file_get(c); fd_install(c, 0, 0); file_get(c); fd_install(c, 0, 0); }
    struct file *f = file_open(0, path, 0, 0);
    if (IS_ERR(f)) { kprintf("[init] can't open %s (%d)\n", path, (int)PTR_ERR(f)); return 0; }
    struct registers rr = { 0 }, *r = (struct registers *)(t->kstack + 32768) - 1;      // r is where our caller's locals live, so it's filled in last
    long e = do_exec(&rr, f, path, argv, envp);
    file_put(f);
    if (e) { kprintf("[init] can't run %s (%d)\n", path, (int)e); return 0; }
    *r = rr; t->regs = r;
    extern NORETURN void enter_user(struct registers *r);
    enter_user(r);
}
