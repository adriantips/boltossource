// /proc and /sys. Programs read these far more than you'd hope.
#include "efi.h"
#include "block.h"

struct tb { char *b; u64 n, cap; };
static void tp(struct tb *t, const char *f, ...) {
    for (;;) { va_list ap; va_start(ap, f); int k = vsnprintf(t->b + t->n, t->cap - t->n, f, ap); va_end(ap); if (k < 0) return; if ((u64)k < t->cap - t->n) { t->n += (u64)k; return; } t->cap = t->cap * 2 + (u64)k; t->b = krealloc(t->b, t->cap); }
}
static void traw(struct tb *t, const void *s, u64 n) { if (t->n + n > t->cap) { t->cap = t->cap * 2 + n; t->b = krealloc(t->b, t->cap); } memcpy(t->b + t->n, s, n); t->n += n; }

enum { K_ROOT = 1, K_PID, K_FDS, K_FDI, K_TASKS, K_FD, K_LNK_EXE, K_LNK_CWD, K_LNK_ROOT, K_SELF, K_TSELF, K_NETDIR, K_NSDIR, K_NSL,
       F_STAT, F_STATUS, F_STATM, F_CMD, F_COMM, F_MAPS, F_SMAPS, F_ROLL, F_ENV, F_AUXV, F_MOUNTS, F_MINFO, F_CGROUP, F_LIMITS, F_OOM, F_IO, F_ZERO, F_FDINFO, F_UMAP, F_GMAP, F_SGRP, F_EMPTY, F_WCHAN, F_MEM,
       G_CPUINFO, G_MEMINFO, G_STAT, G_UPTIME, G_VERSION, G_LOAD, G_FS, G_CMDLINE, G_SWAPS, G_PARTS, G_DISKS, G_DEVS, G_VMSTAT, G_NETDEV, G_NETUNIX, G_NETTCP, G_NETROUTE, G_KMSG, G_INTR, G_NETIF6, G_NETUDP, G_NETSOCK6 };
struct pn { int k, pid, tid, n; struct pidns *ns; };      // the numbers in it are always the real ones, ns says how this /proc writes them
struct ent { const char *name; int k; u32 mode; };
static const struct ent roots[] = { { "self", K_SELF, S_IFLNK | 0777 }, { "thread-self", K_TSELF, S_IFLNK | 0777 }, { "net", K_NETDIR, S_IFLNK | 0777 }, { "mounts", F_MOUNTS, S_IFREG | 0444 },
    { "cpuinfo", G_CPUINFO, S_IFREG | 0444 }, { "meminfo", G_MEMINFO, S_IFREG | 0444 }, { "stat", G_STAT, S_IFREG | 0444 }, { "uptime", G_UPTIME, S_IFREG | 0444 }, { "version", G_VERSION, S_IFREG | 0444 }, { "loadavg", G_LOAD, S_IFREG | 0444 },
    { "filesystems", G_FS, S_IFREG | 0444 }, { "cmdline", G_CMDLINE, S_IFREG | 0444 }, { "swaps", G_SWAPS, S_IFREG | 0444 }, { "partitions", G_PARTS, S_IFREG | 0444 }, { "diskstats", G_DISKS, S_IFREG | 0444 }, { "devices", G_DEVS, S_IFREG | 0444 }, { "vmstat", G_VMSTAT, S_IFREG | 0444 },
    { "modules", F_EMPTY, S_IFREG | 0444 }, { "interrupts", G_INTR, S_IFREG | 0444 }, { "kmsg", G_KMSG, S_IFREG | 0400 }, { "sys", F_EMPTY, S_IFDIR | 0555 } };
static const struct ent pids[] = { { "exe", K_LNK_EXE, S_IFLNK | 0777 }, { "cwd", K_LNK_CWD, S_IFLNK | 0777 }, { "root", K_LNK_ROOT, S_IFLNK | 0777 }, { "fd", K_FDS, S_IFDIR | 0500 }, { "fdinfo", K_FDI, S_IFDIR | 0555 }, { "task", K_TASKS, S_IFDIR | 0555 }, { "ns", K_NSDIR, S_IFDIR | 0511 }, { "net", K_NETDIR, S_IFDIR | 0555 },
    { "stat", F_STAT, S_IFREG | 0444 }, { "status", F_STATUS, S_IFREG | 0444 }, { "statm", F_STATM, S_IFREG | 0444 }, { "cmdline", F_CMD, S_IFREG | 0444 }, { "comm", F_COMM, S_IFREG | 0644 }, { "maps", F_MAPS, S_IFREG | 0444 }, { "smaps", F_SMAPS, S_IFREG | 0444 }, { "smaps_rollup", F_ROLL, S_IFREG | 0444 },
    { "environ", F_ENV, S_IFREG | 0400 }, { "auxv", F_AUXV, S_IFREG | 0400 }, { "mounts", F_MOUNTS, S_IFREG | 0444 }, { "mountinfo", F_MINFO, S_IFREG | 0444 }, { "cgroup", F_CGROUP, S_IFREG | 0444 }, { "limits", F_LIMITS, S_IFREG | 0444 }, { "oom_score_adj", F_OOM, S_IFREG | 0644 }, { "oom_score", F_ZERO, S_IFREG | 0444 },
    { "io", F_IO, S_IFREG | 0400 }, { "loginuid", F_WCHAN, S_IFREG | 0644 }, { "sessionid", F_WCHAN, S_IFREG | 0444 }, { "uid_map", F_UMAP, S_IFREG | 0644 }, { "gid_map", F_GMAP, S_IFREG | 0644 }, { "setgroups", F_SGRP, S_IFREG | 0644 }, { "wchan", F_ZERO, S_IFREG | 0444 }, { "mem", F_MEM, S_IFREG | 0600 }, { "timerslack_ns", F_ZERO, S_IFREG | 0666 }, { "coredump_filter", F_ZERO, S_IFREG | 0644 }, { "clear_refs", F_EMPTY, S_IFREG | 0200 } };
static const struct ent nets[] = { { "dev", G_NETDEV, S_IFREG | 0444 }, { "unix", G_NETUNIX, S_IFREG | 0444 }, { "tcp", G_NETTCP, S_IFREG | 0444 }, { "tcp6", G_NETSOCK6, S_IFREG | 0444 }, { "udp", G_NETUDP, S_IFREG | 0444 }, { "udp6", G_NETSOCK6, S_IFREG | 0444 }, { "route", G_NETROUTE, S_IFREG | 0444 }, { "if_inet6", G_NETIF6, S_IFREG | 0444 }, { "ipv6_route", G_NETIF6, S_IFREG | 0444 }, { "arp", G_NETIF6, S_IFREG | 0444 }, { "wireless", G_NETIF6, S_IFREG | 0444 } };
static const char *nsn[] = { "cgroup", "ipc", "mnt", "net", "pid", "user", "uts", "time", "time_for_children", "pid_for_children" };
static int nsk(int n) { return n == 8 ? 7 : n == 9 ? 4 : n; }      // the last two are the same kinds again, but for whoever is born next

static struct task *T(struct pn *p) { if (p->tid) return task_find(p->tid); struct proc *q = proc_find(p->pid); return q ? q->leader ? q->leader : q->threads : 0; }
static struct mm *MM(struct pn *p) { struct task *t = T(p); if (t && t->mm) return t->mm; struct proc *q = proc_find(p->pid); return q && q->threads ? q->threads->mm : 0; }
static char stc(struct task *t, struct proc *p) { if (p->zombie || !t) return 'Z'; return t->state == T_RUN ? 'R' : t->state == T_HARD ? 'D' : t->state == T_STOP ? 'T' : t->state == T_DEAD ? 'Z' : 'S'; }
int peek_user(struct mm *m, u64 va, void *b, u64 n) {
    u64 d = 0;
    while (d < n) { u64 o = (va + d) & 4095, k = MIN(n - d, 4096 - o); struct page *p = mm_page(m, va + d, 0); if (!p) break; memcpy((char *)b + d, (char *)pg_va(p) + o, k); pg_put(p); d += k; }
    return (int)d;
}
static u32 vperm(struct vma *v, char *o) { o[0] = v->prot & 1 ? 'r' : '-'; o[1] = v->prot & 2 ? 'w' : '-'; o[2] = v->prot & 4 ? 'x' : '-'; o[3] = v->flags & VMF_SHARED ? 's' : 'p'; o[4] = 0; return 0; }
static void maps(struct tb *t, struct mm *m, int sm) {
    char pr[8], path[512];
    struct vma one, *v = &one;
    for (int i = 0; m && vma_nth(m, i, v); i++) {
        vperm(v, pr); path[0] = 0;
        if (v->file && v->file->d) d_path(v->file->d, path, 500);
        else if (v->flags & VMF_VDSO) strcpy(path, v->prot & PROT_EXEC ? "[vdso]" : "[vvar]"); else if (v->start <= m->stack_top && v->end >= m->stack_top - 1 && (v->flags & VMF_STACK)) strcpy(path, "[stack]"); else if (v->start >= m->brk0 && v->end <= PG_UP(m->brk) && m->brk > m->brk0) strcpy(path, "[heap]");
        u64 at = t->n;
        tp(t, "%lx-%lx %s %08lx %02lx:%02lx %lu ", v->start, v->end, pr, v->file ? v->off : 0, v->file && v->file->i->sb ? v->file->i->sb->dev >> 8 : 0, v->file && v->file->i->sb ? v->file->i->sb->dev & 255 : 0, v->file ? v->file->i->ino : 0);
        if (path[0]) { while (t->n - at < 73) traw(t, " ", 1); tp(t, "%s", path); }
        tp(t, "\n");
        if (sm) { u64 r, sq; mm_count(m, v->start, v->end, &r, &sq); r *= 4; sq *= 4; tp(t, "Size:           %8lu kB\nKernelPageSize:        4 kB\nMMUPageSize:           4 kB\nRss:            %8lu kB\nPss:            %8lu kB\nShared_Clean:          0 kB\nShared_Dirty:          0 kB\nPrivate_Clean:         0 kB\nPrivate_Dirty:  %8lu kB\nReferenced:     %8lu kB\nAnonymous:      %8lu kB\nSwap:           %8lu kB\nLocked:                0 kB\nVmFlags: rd wr mr mw me ac\n", (v->end - v->start) >> 10, r, r, r, r, v->file ? 0 : r, sq); }
    }
}
static void esc(struct tb *t, const char *s) { for (; *s; s++) if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\\') tp(t, "\\%03o", *s); else traw(t, s, 1); }
static void mounts(struct tb *t, struct proc *q, int info) {
    static const struct { int b; const char *n; } fl[] = { { 2, "nosuid" }, { 4, "nodev" }, { 8, "noexec" }, { 1024, "noatime" }, { 2048, "nodiratime" } };
    if (!q || !q->mns || !q->root) return;
    char *p = kmalloc(4200), o[80];
    for (struct mnt *m = q->mns->list; m; m = m->next) {
        if (m->hid || d_path_in(m->root, q->root, p, 4200) < 0) continue;
        strcpy(o, m->fl & 1 || (!info && m->sb->ro) ? "ro" : "rw"); for (u64 i = 0; i < ARRLEN(fl); i++) if (m->fl & fl[i].b) { strcat(o, ","); strcat(o, fl[i].n); } if (!(m->fl & 1024)) strcat(o, ",relatime");
        const char *ty = m->ty ? m->ty : m->sb->type;
        if (info) { tp(t, "%d %d %lu:%lu ", m->id, m->up ? m->up->id : 1, m->sb->dev >> 8, m->sb->dev & 255); esc(t, m->sub); tp(t, " "); esc(t, p); tp(t, " %s ", o); if (q->mns == g_mns) tp(t, "shared:%d ", m->id - 19); tp(t, "- %s ", ty); esc(t, m->src); tp(t, " %s\n", m->sb->ro ? "ro" : "rw"); }
        else { esc(t, m->src); tp(t, " "); esc(t, p); tp(t, " %s %s 0 0\n", ty, o); }
    }
    kfree(p);
}
extern int tty_nr(struct proc *p);
static void nsline(struct tb *t, const char *k, u64 v) { tp(t, "%-15s %8lu kB\n", k, v); }
extern char g_cpuname[64]; extern u32 g_cpuid1[4], g_cpufam[3]; extern u64 g_tschz; extern const char *g_flags;
extern void inet_procsock(int type, void (*o)(void *, const char *), void *a);
extern void inet_procdev(void (*out)(void *, const char *), void *a); extern void inet_procroute(void (*out)(void *, const char *), void *a);
static void outcb(void *a, const char *s) { tp(a, "%s", s); }
#define V(q) ns_pid_at(q, n->ns)
static long gen(struct pn *n, struct tb *t) {
    struct task *k = 0; struct proc *p = 0; struct mm *m = 0; u64 hz = 10000000, now = now_ns();
    if (n->k < G_CPUINFO) { p = proc_find(n->pid); if (!p) return -ESRCH; k = T(n); m = MM(n); }
    switch (n->k) {
    case F_STAT: {
        struct task *l = k; u64 ut = n->tid && k ? k->utime : p->utime, st = n->tid && k ? k->stime : p->stime; if (!n->tid) for (struct task *x = p->threads; x; x = x->tnext) { ut += x->utime; st += x->stime; }
        tp(t, "%d (%s) %c %d %d %d %d %d 4194304 %lu 0 0 0 %lu %lu %lu %lu 20 %d %d 0 %lu %lu %lu 18446744073709551615 ", n->tid && k ? ns_tid_at(k, n->ns) : V(p), l ? l->comm : p->comm, stc(l, p), p->parent ? V(p->parent) : 0, ns_num_at(p->pgid, n->ns), ns_num_at(p->sid, n->ns), tty_nr(p), -1, p->minflt, ut / hz, st / hz, p->cutime / hz, p->cstime / hz, l ? l->nice : 0, p->nthreads, p->start_ns / hz, m ? m->vsize : 0, m ? m->rss : 0);
        tp(t, "%lu %lu %lu 0 0 0 0 0 0 0 0 0 17 %d 0 0 0 0 0 %lu %lu %lu %lu %lu %lu %lu 0\n", m ? 0x1000ul : 0, m ? 0x2000ul : 0, m ? m->stack_top : 0, l ? l->lastcpu : 0, m ? m->brk0 : 0, m ? m->brk0 : 0, m ? m->brk0 : 0, m ? m->arg0 : 0, m ? m->arg1 : 0, m ? m->env0 : 0, m ? m->env1 : 0); break; }
    case F_STATUS: {
        static const char *sn[] = { "R (running)", "S (sleeping)", "D (disk sleep)", "T (stopped)", "Z (zombie)" };
        char c = stc(k, p); int si = c == 'R' ? 0 : c == 'S' ? 1 : c == 'D' ? 2 : c == 'T' ? 3 : 4; u64 ig = 0, ca = 0; int nf = k && k->fd ? k->fd->cap : 0;
        if (k && k->sh) for (int i = 0; i < NSIG; i++) { if (k->sh->a[i].fn == 1) ig |= 1ull << i; else if (k->sh->a[i].fn) ca |= 1ull << i; }
        tp(t, "Name:\t%s\nUmask:\t%04o\nState:\t%s\nTgid:\t%d\nNgid:\t0\nPid:\t%d\nPPid:\t%d\nTracerPid:\t%d\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\nFDSize:\t%d\nGroups:\t", k ? k->comm : p->comm, p->umask, sn[si], V(p), n->tid && k ? ns_tid_at(k, n->ns) : V(p), p->parent ? V(p->parent) : 0, ns_num_at(pt_tracer(p), n->ns), uid_in(p->uid), uid_in(p->euid), uid_in(p->suid), uid_in(p->euid), gid_in(p->gid), gid_in(p->egid), gid_in(p->sgid), gid_in(p->egid), nf);
        for (int i = 0; i < p->ngroups; i++) tp(t, "%u ", gid_in(p->groups[i]));
        tp(t, "\nNStgid:\t%d", V(p)); int lv = p->ns ? p->ns->lvl : 0, l0 = n->ns ? n->ns->lvl + 1 : 1; for (int i = l0; i <= lv; i++) tp(t, "\t%d", p->v[i]);
        tp(t, "\nNSpid:\t%d", n->tid && k ? ns_tid_at(k, n->ns) : V(p)); for (int i = l0; k && i <= lv; i++) tp(t, "\t%d", k->v[i]); tp(t, "\nNSpgid:\t%d\nNSsid:\t%d\n", ns_num_at(p->pgid, n->ns), ns_num_at(p->sid, n->ns));
        if (m) tp(t, "VmPeak:\t%8lu kB\nVmSize:\t%8lu kB\nVmLck:\t       0 kB\nVmPin:\t       0 kB\nVmHWM:\t%8lu kB\nVmRSS:\t%8lu kB\nRssAnon:\t%8lu kB\nRssFile:\t       0 kB\nRssShmem:\t       0 kB\nVmData:\t%8lu kB\nVmStk:\t     132 kB\nVmExe:\t      64 kB\nVmLib:\t    2048 kB\nVmPTE:\t      64 kB\nVmSwap:\t%8lu kB\n", m->vsize >> 10, m->vsize >> 10, m->rss * 4, m->rss * 4, m->rss * 4, m->vsize >> 10, m->sqz * 4);
        tp(t, "Threads:\t%d\nSigQ:\t0/63000\nSigPnd:\t%016lx\nShdPnd:\t%016lx\nSigBlk:\t%016lx\nSigIgn:\t%016lx\nSigCgt:\t%016lx\n", p->nthreads, k ? k->pending : 0, p->pending, k ? k->mask : 0, ig, ca);
        u64 ce = p->un ? p->cap[0] : p->euid ? 0 : 0x1FFFFFFFFFF, cm = p->un ? p->cap[1] : ce; tp(t, "CapInh:\t0000000000000000\nCapPrm:\t%016lx\nCapEff:\t%016lx\nCapBnd:\t000001ffffffffff\nCapAmb:\t0000000000000000\nNoNewPrivs:\t%d\nSeccomp:\t%u\nSeccomp_filters:\t%d\n", cm, ce, p->nnp, k ? k->seccomp : 0, k ? sec_count(k->sec) : 0);
        tp(t, "Cpus_allowed:\t%x\nCpus_allowed_list:\t0-%d\nMems_allowed:\t1\nMems_allowed_list:\t0\nvoluntary_ctxt_switches:\t1\nnonvoluntary_ctxt_switches:\t1\n", g_ncpu >= 32 ? ~0u : (1u << g_ncpu) - 1, g_ncpu - 1); break; }
    case F_STATM: tp(t, "%lu %lu %lu 16 0 %lu 0\n", m ? m->vsize >> 12 : 0, m ? m->rss : 0, m ? m->rss / 4 : 0, m ? m->vsize >> 12 : 0); break;
    case F_CMD: case F_ENV: if (m) { u64 a = n->k == F_CMD ? m->arg0 : m->env0, z = n->k == F_CMD ? m->arg1 : m->env1; if (z - a < 1 << 20 && z > a) { char *b = kmalloc(z - a); int g = peek_user(m, a, b, z - a); traw(t, b, (u64)g); kfree(b); } } break;
    case F_COMM: tp(t, "%s\n", k ? k->comm : p->comm); break;
    case F_MAPS: maps(t, m, 0); break;
    case F_SMAPS: maps(t, m, 1); break;
    case F_ROLL: tp(t, "00400000-7fffffffffff ---p 00000000 00:00 0                          [rollup]\nRss:            %8lu kB\nPss:            %8lu kB\nPrivate_Dirty:  %8lu kB\nSwap:                  0 kB\nSwapPss:               0 kB\n", m ? m->rss * 4 : 0, m ? m->rss * 4 : 0, m ? m->rss * 4 : 0); break;
    case F_AUXV: if (m) traw(t, m->auxv, sizeof m->auxv); break;
    case F_MOUNTS: mounts(t, p, 0); break;
    case F_MINFO: mounts(t, p, 1); break;
    case F_CGROUP: tp(t, "0::/\n"); break;
    case F_LIMITS: { static const char *ln[] = { "Max cpu time", "Max file size", "Max data size", "Max stack size", "Max core file size", "Max resident set", "Max processes", "Max open files", "Max locked memory", "Max address space", "Max file locks", "Max pending signals", "Max msgqueue size", "Max nice priority", "Max realtime priority", "Max realtime timeout" }, *un[] = { "seconds", "bytes", "bytes", "bytes", "bytes", "bytes", "processes", "files", "bytes", "bytes", "locks", "signals", "bytes", "", "", "us" };
        tp(t, "%-25s %-20s %-20s %-10s\n", "Limit", "Soft Limit", "Hard Limit", "Units"); for (int i = 0; i < 16; i++) { char a[2][24]; for (int j = 0; j < 2; j++) if (p->rlim[i][j] == ~0ull) strcpy(a[j], "unlimited"); else snprintf(a[j], 24, "%lu", p->rlim[i][j]); tp(t, "%-25s %-20s %-20s %-10s\n", ln[i], a[0], a[1], un[i]); } break; }
    case F_ZERO: tp(t, "0"); break;
    case F_OOM: tp(t, "%d\n", p->oom); break;
    case F_WCHAN: tp(t, "4294967295"); break;
    case F_IO: tp(t, "rchar: 0\nwchar: 0\nsyscr: 0\nsyscw: 0\nread_bytes: 0\nwrite_bytes: 0\ncancelled_write_bytes: 0\n"); break;
    case F_UMAP: case F_GMAP: case F_SGRP: { char b[256]; void ns_map_show(struct proc *, int, char *, u64); ns_map_show(p, n->k - F_UMAP, b, 256); tp(t, "%s", b); break; }
    case F_FDINFO: { struct file *f = k && k->fd && n->n < k->fd->cap ? k->fd->f[n->n] : 0; if (!f) return -ENOENT; tp(t, "pos:\t%lu\nflags:\t0%o\nmnt_id:\t20\nino:\t%lu\n", f->pos, f->flags, f->i ? f->i->ino : 0); int pidfd_who(struct file *, struct proc **, struct task **); struct proc *w; struct task *th; int kind = pidfd_who(f, &w, &th), id = kind < 0 ? -1 : th ? ns_tid(th) : ns_pid(w); if (kind != -EBADF) tp(t, "Pid:\t%d\nNSpid:\t%d\n", id, id); break; }
    case G_CPUINFO: for (int i = 0; i < g_ncpu; i++) tp(t, "processor\t: %d\nvendor_id\t: %s\ncpu family\t: %u\nmodel\t\t: %u\nmodel name\t: %s\nstepping\t: %u\nmicrocode\t: 0x1\ncpu MHz\t\t: %lu.%03lu\ncache size\t: 8192 KB\nphysical id\t: 0\nsiblings\t: %d\ncore id\t\t: %d\ncpu cores\t: %d\napicid\t\t: %u\ninitial apicid\t: %u\nfpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: 13\nwp\t\t: yes\nflags\t\t: %s\nbugs\t\t:\nbogomips\t: %lu.00\nclflush size\t: 64\ncache_alignment\t: 64\naddress sizes\t: 39 bits physical, 48 bits virtual\npower management:\n\n", i, g_cpuname + 49, g_cpufam[0], g_cpufam[1], g_cpuname, g_cpufam[2], g_tschz / 1000000, g_tschz / 1000 % 1000, g_ncpu, i, g_ncpu, g_cpu[i].apic, g_cpu[i].apic, g_flags, g_tschz / 500000); break;
    case G_MEMINFO: { u64 no = g_pin_pages + cache_waiting(), av = g_free_pages + (g_cache_pages > no ? g_cache_pages - no : 0); av = av > g_memmin ? av - g_memmin : 0; nsline(t, "MemTotal:", g_total_pages * 4); nsline(t, "MemFree:", g_free_pages * 4); nsline(t, "MemAvailable:", av * 4); nsline(t, "Buffers:", 0); nsline(t, "Cached:", g_cache_pages * 4); nsline(t, "SwapCached:", 0); nsline(t, "Active:", anon_pages() * 4); nsline(t, "Inactive:", g_cache_pages * 4); nsline(t, "SwapTotal:", 0); nsline(t, "SwapFree:", 0); nsline(t, "Dirty:", cache_waiting() * 4); nsline(t, "Writeback:", 0); nsline(t, "AnonPages:", anon_pages() * 4); nsline(t, "Mapped:", 0); nsline(t, "Shmem:", g_pin_pages * 4); nsline(t, "KReclaimable:", 0); nsline(t, "Slab:", slab_pages() * 4); nsline(t, "SReclaimable:", 0); nsline(t, "SUnreclaim:", slab_pages() * 4); nsline(t, "CommitLimit:", g_total_pages * 4); nsline(t, "Committed_AS:", anon_pages() * 4); nsline(t, "VmallocTotal:", 34359738367ul); nsline(t, "VmallocUsed:", 0); tp(t, "HugePages_Total:       0\nHugePages_Free:        0\nHugepagesize:       2048 kB\n"); break; }
    case G_STAT: {
        u64 all[3] = { 0 }, iq = 0, ts = now_ns();
        for (int go = 0; go < 2; go++) for (int i = 0; i < g_ncpu; i++) {
            u64 id = MIN(idle_time(i), ts), sy = MIN(g_cpu[i].sys_ns, ts - id), us = ts - id - sy; if (!go) { all[0] += us; all[1] += sy; all[2] += id; iq += g_cpu[i].irqs; if (i == g_ncpu - 1) tp(t, "cpu  %lu 0 %lu %lu 0 0 0 0 0 0\n", all[0] / hz, all[1] / hz, all[2] / hz); }
            else tp(t, "cpu%d %lu 0 %lu %lu 0 0 0 0 0 0\n", i, us / hz, sy / hz, id / hz);
        }
        tp(t, "intr %lu\nctxt 0\nbtime %lu\nprocesses 1000\nprocs_running 1\nprocs_blocked 0\nsoftirq 0\n", iq, (wall_ns() - now) / 1000000000); break; }
    case G_UPTIME: { u64 id = 0; for (int i = 0; i < g_ncpu; i++) id += idle_time(i); tp(t, "%lu.%02lu %lu.%02lu\n", now / 1000000000, now / hz % 100, id / 1000000000, id / hz % 100); break; }
    case G_VERSION: tp(t, "ThunderOS version 6.12.0-thunder (boltkernel) (clang) #1 SMP ThunderOS\n"); break;
    case G_LOAD: { int r = 0, a = 0, last = 0; for (struct proc *q = proc_next(0); q; q = proc_next(q->pid)) { last = q->pid; for (struct task *x = q->threads; x; x = x->tnext) { a++; r += x->state == T_RUN; } } tp(t, "%d.00 %d.00 %d.00 %d/%d %d\n", r > 1 ? r - 1 : 0, 0, 0, r, a, last); break; }
    case G_FS: tp(t, "nodev\tsysfs\nnodev\ttmpfs\nnodev\tproc\nnodev\tdevtmpfs\nnodev\tdevpts\n\text3\n\text2\n\tvfat\n\texfat\n"); break;
    case G_CMDLINE: tp(t, "%s\n", g_cmdline); break;
    case G_SWAPS: tp(t, "Filename\t\t\t\tType\t\tSize\t\tUsed\t\tPriority\n"); break;
    case G_PARTS: tp(t, "major minor  #blocks  name\n\n"); for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->nsec) tp(t, "%4lu %8lu %10lu %s\n", g_bdev[i]->rdev >> 8, g_bdev[i]->rdev & 255, g_bdev[i]->nsec / 2, g_bdev[i]->name); break;
    case G_DISKS: for (int i = 0; i < g_nbdev; i++) if (g_bdev[i]->nsec) tp(t, "%4lu %7lu %s %lu 0 %lu 0 %lu 0 %lu 0 0 0 0\n", g_bdev[i]->rdev >> 8, g_bdev[i]->rdev & 255, g_bdev[i]->name, g_bdev[i]->nrd / 8, g_bdev[i]->nrd, g_bdev[i]->nwr / 8, g_bdev[i]->nwr); break;
    case G_DEVS: tp(t, "Character devices:\n  1 mem\n  4 tty\n  5 /dev/tty\n 13 input\n116 alsa\n136 pts\n226 drm\n\nBlock devices:\n  8 sd\n"); break;
    case G_VMSTAT: tp(t, "nr_free_pages %lu\npgfault 0\npgmajfault 0\npswpin 0\npswpout 0\noom_kill 0\n", g_free_pages); break;
    case G_KMSG: { u64 l = 131072; char *b = kmalloc(l); klog_read(b, &l); traw(t, b, l); kfree(b); break; }
    case G_INTR: tp(t, "           CPU0\nLOC: %lu   timer\n", g_cpu[0].irqs); break;
    case G_NETDEV: tp(t, "Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"); inet_procdev(outcb, t); break;
    case G_NETROUTE: tp(t, "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"); inet_procroute(outcb, t); break;
    case G_NETUNIX: tp(t, "Num       RefCount Protocol Flags    Type St Inode Path\n"); break;
    case G_NETSOCK6: case G_NETTCP: case G_NETUDP: tp(t, "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"); if (n->k != G_NETSOCK6) inet_procsock(n->k == G_NETTCP ? 1 : 2, outcb, t); break;
    }
    return 0;
}

static long pf_open(struct inode *i, struct file *f) { struct pn *n = i->priv; struct proc *q = n->k == F_MEM || n->k == F_ENV || n->k == F_AUXV ? proc_find(n->pid) : 0; if (q && !can_peek(q)) return -EACCES; f->priv = 0; return 0; }
static long pf_rd(struct file *f, struct uio *u, u64 *pos) {
    struct pn *n = f->i->priv;
    if (n->k == F_MEM) { struct mm *m = MM(n); char b[512]; long d = 0; if (!m) return 0; while (u->left) { u64 w = MIN(u->left, 512ull); int g = peek_user(m, *pos, b, w); if (!g) return d ? d : -EIO; long r = uio_put(u, b, (u64)g); if (r <= 0) return d ? d : r; d += r; *pos += (u64)r; if ((u64)r < w) break; } return d; }
    struct tb *t = f->priv;
    if (!t || *pos == 0) { struct tb x = { kmalloc(1024), 0, 1024 }; long r = gen(n, &x); if (r < 0) { kfree(x.b); return r; } if (!t) t = f->priv = kzalloc(sizeof *t); else kfree(t->b); *t = x; }
    if (*pos >= t->n) return 0;
    long r = uio_put(u, t->b + *pos, MIN(u->left, t->n - *pos)); if (r > 0) *pos += (u64)r; return r;
}
static long pf_wr(struct file *f, struct uio *u, u64 *pos) { struct pn *n = f->i->priv; (void)pos; char b[256]; long k = uio_get(u, b, MIN(u->left, 255ull)); if (k < 0) return k; b[k] = 0; if (n->k == F_COMM) { struct task *t = T(n); if (k && b[k - 1] == '\n') b[k - 1] = 0; if (t) strlcpy(t->comm, b, 16); } if (n->k == F_OOM) {        // anyone may offer to go first, only root may ask to stay
        struct proc *p = proc_find(n->pid); int neg = b[0] == '-', v = 0; for (char *c = b + neg; *c >= '0' && *c <= '9' && v < 10000; c++) v = v * 10 + *c - '0'; if (neg) v = -v;
        if (!p) return -ESRCH; if (v < -1000 || v > 1000) return -EINVAL; if (!cur->p->euid) p->oomlo = v; else if (v < p->oomlo) return -EACCES; p->oom = v;
    }
    if (n->k >= F_UMAP && n->k <= F_SGRP) { long ns_map_set(struct proc *, int, const char *); struct proc *p = proc_find(n->pid); long r = p ? ns_map_set(p, n->k - F_UMAP, b) : -ESRCH; if (r) return r; } return k + (long)u->left; }
static void pf_close(struct file *f) { struct tb *t = f->priv; if (t) { kfree(t->b); kfree(t); } }
static const struct fops pf_fops = { .read = pf_rd, .write = pf_wr, .close = pf_close };

static const struct iops p_dir, p_lnk, p_file;
static struct inode *mk(struct inode *d, int k, u32 mode, int pid, int tid, int n) {
    struct inode *i = inode_new(d->sb, mode, S_ISDIR(mode) ? &p_dir : S_ISLNK(mode) ? &p_lnk : &p_file, S_ISDIR(mode) ? &dir_fops : &pf_fops);
    struct pn *p = kmalloc(sizeof *p); *p = (struct pn){ k, pid, tid, n, d->sb->priv }; ns_hold(p->ns); i->priv = p; if (S_ISDIR(mode)) i->nlink = 2;
    struct proc *q = pid ? proc_find(pid) : 0; i->uid = q ? q->euid : 0; i->gid = q ? q->egid : 0; i->ino = (u64)pid << 32 | (u32)(k << 16 | (n & 0xFFFF)) | (u64)(tid & 0xFFF) << 20;
    return i;
}
static int num(const char *s) { int n = 0; if (!*s) return -1; for (; *s; s++) { if (*s < '0' || *s > '9' || n > 100000000) return -1; n = n * 10 + *s - '0'; } return n; }
static long p_lookup(struct inode *d, const char *n, struct inode **o) {
    struct pn *p = d->priv; int v = num(n);
#define SCAN(A, P, TI) for (u64 i = 0; i < ARRLEN(A); i++) if (!strcmp(n, A[i].name)) { *o = mk(d, A[i].k, A[i].mode, P, TI, 0); return 0; }
    switch (p->k) {
    case K_ROOT: SCAN(roots, cur->p ? cur->p->pid : 1, 0) if (v > 0) { struct task *t; struct proc *q; if ((q = proc_at(v, p->ns))) { *o = mk(d, K_PID, S_IFDIR | 0555, q->pid, 0, 0); return 0; } if ((t = task_at(v, p->ns)) && t->p) { *o = mk(d, K_PID, S_IFDIR | 0555, t->p->pid, t->tid, 0); return 0; } } return -ENOENT;
    case K_PID: if (!proc_find(p->pid)) return -ENOENT; SCAN(pids, p->pid, p->tid) return -ENOENT;
    case K_NETDIR: SCAN(nets, p->pid, 0) return -ENOENT;
    case K_TASKS: { struct task *t = v > 0 ? task_at(v, p->ns) : 0; if (!t || !t->p || t->p->pid != p->pid) return -ENOENT; *o = mk(d, K_PID, S_IFDIR | 0555, p->pid, t->tid, 0); return 0; }
    case K_FDS: case K_FDI: { struct task *t = T(p); if (v < 0 || !t || !t->fd || v >= t->fd->cap || !t->fd->f[v]) return -ENOENT; u32 a = t->fd->f[v]->flags & O_ACC; *o = p->k == K_FDS ? mk(d, K_FD, S_IFLNK | (a == 0 ? 0500 : a == 1 ? 0300 : 0700), p->pid, p->tid, v) : mk(d, F_FDINFO, S_IFREG | 0444, p->pid, p->tid, v); return 0; }
    case K_NSDIR: for (int i = 0; i < (int)ARRLEN(nsn); i++) if (!strcmp(n, nsn[i])) { *o = mk(d, K_NSL, S_IFLNK | 0777, p->pid, 0, i); return 0; } return -ENOENT;
    }
    return -ENOENT;
}
static long p_readlink(struct inode *i, char *b, u64 n) {
    struct pn *p = i->priv; char s[512]; s[0] = 0; struct proc *q = proc_find(p->pid); struct mm *m;
    switch (p->k) {
    case K_SELF: { int v = cur->p ? ns_pid_at(cur->p, p->ns) : 1; if (!v) return -ENOENT; snprintf(s, 32, "%d", v); break; }
    case K_TSELF: { int v = ns_pid_at(cur->p, p->ns); if (!v) return -ENOENT; snprintf(s, 48, "%d/task/%d", v, ns_tid_at(cur, p->ns)); break; }
    case K_NETDIR: strcpy(s, "self/net"); break;
    case K_NSL: if (!q) return -ENOENT; int ns_id(struct proc *, int); snprintf(s, 48, "%s:[%u]", nsn[nsk(p->n)], 0xF0000000u + (u32)nsk(p->n) + (u32)ns_id(q, p->n) * 8); break;
    case K_LNK_EXE: m = MM(p); if (!m || !m->exe[0]) return -ENOENT; strlcpy(s, m->exe, 512); break;
    case K_LNK_CWD: if (!q || !q->cwd) return -ENOENT; d_path(q->cwd, s, 500); break;
    case K_LNK_ROOT: strcpy(s, "/"); break;
    case K_FD: { struct task *t = T(p); if (!t || !t->fd || p->n >= t->fd->cap || !t->fd->f[p->n]) return -ENOENT; struct file *f = t->fd->f[p->n]; if (f->d) { d_path(f->d, s, 470); u64 l = strlen(s); if (l && s[l - 1] == ':') snprintf(s + l, 24, "[%lu]", f->i->ino); } else strcpy(s, "anon_inode:?"); break; }
    }
    u64 l = MIN(strlen(s), n); memcpy(b, s, l); return (long)l;
}
static struct dentry *p_follow(struct inode *i) {
    struct pn *p = i->priv; struct dentry *d = 0; struct proc *q = proc_find(p->pid); struct mm *m;
    if (q && !can_peek(q)) return ERR_PTR(-EACCES);
    if (p->k == K_FD) { struct task *t = T(p); if (!t || !t->fd || p->n >= t->fd->cap || !t->fd->f[p->n]) return ERR_PTR(-ENOENT); d = t->fd->f[p->n]->d; if (!d) return ERR_PTR(-ENXIO); }
    else if (p->k == K_LNK_EXE) { m = MM(p); if (!m || !m->exef) return ERR_PTR(-ENOENT); d = m->exef->d; }
    else if (p->k == K_LNK_CWD) { if (!q) return ERR_PTR(-ENOENT); d = q->cwd; } else if (p->k == K_LNK_ROOT) { if (!q) return ERR_PTR(-ENOENT); d = q->root; }
    else if (p->k == K_NSL) {              // a box you can hold on to, compare, and step into
        char b[32]; long k = p_readlink(i, b, 31); if (k < 0) return ERR_PTR(k); b[k] = 0; return ns_file(q, p->n, b);
    }
    if (d) d_get(d);
    return d;
}
static long p_readdir(struct file *f, struct dirctx *c) {
    struct pn *p = f->i->priv; char b[16];
    if (f->pos == 0) { if (!dir_emit(c, ".", 1, f->i->ino, 1, S_IFDIR)) return 0; f->pos = 1; }
    if (f->pos == 1) { if (!dir_emit(c, "..", 2, 1, 2, S_IFDIR)) return 0; f->pos = 2; }
#define EM(s, m) do { if (!dir_emit(c, s, (int)strlen(s), f->pos + 100, f->pos + 1, m)) return 0; f->pos++; } while (0)
#define ALL(A) while (f->pos - 2 < ARRLEN(A)) EM(A[f->pos - 2].name, A[f->pos - 2].mode)
    switch (p->k) {
    case K_ROOT: ALL(roots);
        if (p->ns) { for (int best, from = (int)f->pos <= 1000 ? 0 : (int)f->pos - 1000;; from = best) { best = 0; for (struct proc *q = proc_next(0); q; q = proc_next(q->pid)) { int v = ns_pid_at(q, p->ns); if (v > from && (!best || v < best)) best = v; } if (!best) return 0; snprintf(b, 16, "%d", best); if (!dir_emit(c, b, (int)strlen(b), (u64)best << 32 | K_PID << 16, 1000 + (u64)best, S_IFDIR)) return 0; f->pos = 1000 + (u64)best; } }
        for (struct proc *q = proc_next((int)f->pos <= 1000 ? 0 : (int)(f->pos - 1000)); q; q = proc_next(q->pid)) { snprintf(b, 16, "%d", q->pid); u64 nx = 1000 + (u64)q->pid; if (!dir_emit(c, b, (int)strlen(b), (u64)q->pid << 32 | K_PID << 16, nx, S_IFDIR)) return 0; f->pos = nx; } break;
    case K_PID: ALL(pids); break;
    case K_NETDIR: ALL(nets); break;
    case K_NSDIR: while (f->pos - 2 < ARRLEN(nsn)) EM(nsn[f->pos - 2], S_IFLNK); break;
    case K_TASKS: { struct proc *q = proc_find(p->pid); if (!q) break; int best; do { best = 0; for (struct task *t = q->threads; t; t = t->tnext) { int v = ns_tid_at(t, p->ns); if (v > (int)f->pos - 2 && (!best || v < best)) best = v; } if (best) { snprintf(b, 16, "%d", best); if (!dir_emit(c, b, (int)strlen(b), (u64)best << 32, (u64)best + 2, S_IFDIR)) return 0; f->pos = (u64)best + 2; } } while (best); break; }
    case K_FDS: case K_FDI: { struct task *t = T(p); if (!t || !t->fd) break; for (int i = (int)f->pos - 2; i < t->fd->cap; i++) if (t->fd->f[i]) { snprintf(b, 16, "%d", i); if (!dir_emit(c, b, (int)strlen(b), (u64)i + 1000, (u64)i + 3, S_IFLNK)) return 0; f->pos = (u64)i + 3; } break; }
    }
    return 0;
}
static void p_evict(struct inode *i) { struct pn *p = i->priv; ns_put(p->ns); kfree(p); }
static void p_bye(struct sb *s) { ns_put(s->priv); s->priv = 0; }
// Chromium counts its threads by the links on this one: two, plus one for each.
static void p_look(struct inode *i) { struct pn *n = i->priv; struct proc *p = n->k == K_TASKS ? proc_find(n->pid) : 0; if (p) i->nlink = 2 + (u64)p->nthreads; }
static const struct iops p_dir = { .look = p_look, .lookup = p_lookup, .readdir = p_readdir, .evict = p_evict }, p_lnk = { .readlink = p_readlink, .follow = p_follow, .evict = p_evict }, p_file = { .open = pf_open, .evict = p_evict };
static long p_statfs(struct sb *s, u64 o[16]) { (void)s; o[0] = 0x9FA0; o[1] = 4096; o[8] = 255; o[9] = 4096; return 0; }
struct sb *procfs_new(void) {
    struct sb *s = kzalloc(sizeof *s); s->type = "proc"; strcpy(s->src, "proc"); s->statfs = p_statfs; s->nocache = 1; s->priv = cur && cur->p ? cur->p->ns : 0; ns_hold(s->priv); s->bye = p_bye;
    struct inode tmp = { .sb = s }; s->root = d_attach(0, "", mk(&tmp, K_ROOT, S_IFDIR | 0555, 0, 0, 0)); s->root->sb = s; s->root->hash = 1; return s;
}

// ---- trees of small text files: /sys and /proc/sys
static long s_statfs(struct sb *s, u64 o[16]) { o[0] = s->type[0] == 's' ? 0x62656572 : 0x9FA0; o[1] = 4096; o[8] = 255; o[9] = 4096; return 0; }
static void parents(char *b) { for (int i = 1; b[i]; i++) if (b[i] == '/') { b[i] = 0; vfs_mknod(g_root, 1 + b, S_IFDIR | 0755, 0, 0); b[i] = '/'; } }
struct late { struct late *next; char *p, *t; int lnk; }; static struct late *lates, **latee = &lates; static int sysup;
static void put_text(const char *p, const char *t) {
    char b[256]; strlcpy(b, p, 256); parents(b);
    struct file *f = file_open(g_root, 1 + p, O_RDWR | O_CREAT | O_TRUNC, 0644); if (IS_ERR(f)) { kprintf("[sys] %s: %d\n", p, (int)PTR_ERR(f)); return; }
    file_kwrite(f, 0, t, strlen(t)); file_put(f);
}
void sys_data(const char *p, const void *d, u64 n, u16 mode) {
    char b[256]; strlcpy(b, p, 256); parents(b);
    struct file *f = file_open(g_root, 1 + p, O_RDWR | O_CREAT | O_TRUNC, mode); if (IS_ERR(f)) { kprintf("[sys] %s: %d\n", p, (int)PTR_ERR(f)); return; }
    file_kwrite(f, 0, d, n); file_put(f);
}
void sys_dir(const char *p) { char b[256]; strlcpy(b, p, 254); strlcat(b, "/", 256); parents(b); }
static void put_link(const char *p, const char *t) { char b[256]; strlcpy(b, p, 256); parents(b); vfs_mknod(g_root, 1 + p, S_IFLNK | 0777, 0, t); }
static void later(const char *p, const char *t, int l) { struct late *x = kzalloc(sizeof *x); x->p = kstrdup(p); x->t = kstrdup(t); x->lnk = l; *latee = x; latee = &x->next; }
void sys_add(const char *p, const char *t) { if (sysup) put_text(p, t); else later(p, t, 0); }
void sys_cut(const char *p) {              // one of them isn't true any more
    char last[260]; if (!sysup) return; struct dentry *d = path_walk(g_root, 1 + p, LK_PARENT, last); if (IS_ERR(d)) return;
    struct dentry *x = d_lookup(d, last); if (!IS_ERR(x)) { if (x->i && !d->i->op->unlink(d->i, last, x->i)) { d_drop(x); d_stale(d, last); } d_put(x); } d_put(d);
}
void sys_link(const char *p, const char *t) { if (sysup) put_link(p, t); else later(p, t, 1); }
struct sb *sysfs_new(void) { struct sb *s = tmpfs_new(0755); s->type = "sysfs"; strcpy(s->src, "sysfs"); s->statfs = s_statfs; return s; }
static void uuid(char *o) { u8 r[16]; krand_bytes(r, 16); r[6] = (r[6] & 15) | 0x40; r[8] = (r[8] & 63) | 0x80; char *p = o; for (int i = 0; i < 16; i++) { snprintf(p, 3, "%02x", r[i]); p += 2; if (i == 3 || i == 5 || i == 7 || i == 9) *p++ = '-'; } *p++ = '\n'; *p = 0; }
// "echo 3" forgets every file we remember, so the next one to read has to go to the disk
static long dc_wr(struct file *f, struct uio *u, u64 *pos) { (void)f; (void)pos; if (cur->p->euid || cur->p->un) return -EPERM; u64 n = u->left; cache_empty(); return (long)n; }
static long dc_rd(struct file *f, struct uio *u, u64 *pos) { (void)f; if (*pos) return 0; long r = uio_put(u, "0\n", MIN(u->left, 2ull)); if (r > 0) *pos += (u64)r; return r; }
static const struct fops drop_fops = { .read = dc_rd, .write = dc_wr };
static long uu_rd(struct file *f, struct uio *u, u64 *pos) { (void)f; if (*pos) return 0; char b[40]; uuid(b); long r = uio_put(u, b, MIN(37ull, u->left)); if (r > 0) *pos += (u64)r; return r; }
// Linux prints CPU sets 32 at a time, commas between
static void cpumask(char *o, u64 m) { if (m >> 32) snprintf(o, 24, "%x,%08x\n", (u32)(m >> 32), (u32)m); else snprintf(o, 24, "%x\n", (u32)m); }
struct sb *g_sysctl;
void proc_mounts(void) {
    long r = vfs_mount(procfs_new(), "/proc"); if (r) kprintf("[proc] %d\n", (int)r);
    struct sb *s = sysfs_new(); s->type = "proc"; strcpy(s->src, "hidden"); g_sysctl = s; vfs_mount(s, "/proc/sys");
    vfs_mount(sysfs_new(), "/sys");
    sysup = 1;
    static const char *const ps[][2] = { { "kernel/osrelease", "6.12.0-thunder\n" }, { "kernel/ostype", "Linux\n" }, { "kernel/version", "#1 SMP ThunderOS\n" }, { "kernel/hostname", "thunder\n" }, { "kernel/domainname", "(none)\n" }, { "kernel/pid_max", "4194304\n" }, { "kernel/threads-max", "63000\n" }, { "kernel/overflowuid", "65534\n" }, { "kernel/overflowgid", "65534\n" }, { "kernel/cap_last_cap", "40\n" }, { "kernel/ngroups_max", "65536\n" }, { "kernel/core_pattern", "core\n" }, { "kernel/randomize_va_space", "2\n" }, { "kernel/shmmax", "18446744073692774399\n" }, { "kernel/shmall", "18446744073692774399\n" }, { "kernel/shmmni", "4096\n" }, { "kernel/sem", "32000\t1024000000\t500\t32000\n" }, { "kernel/msgmax", "8192\n" }, { "kernel/yama/ptrace_scope", "0\n" }, { "kernel/unprivileged_userns_clone", "0\n" }, { "kernel/perf_event_paranoid", "3\n" }, { "kernel/seccomp/actions_avail", "kill_process kill_thread trap errno user_notif trace log allow\n" }, { "kernel/seccomp/actions_logged", "\n" }, { "kernel/tainted", "0\n" }, { "kernel/sched_autogroup_enabled", "0\n" }, { "kernel/random/entropy_avail", "256\n" }, { "kernel/random/poolsize", "256\n" },
        { "fs/file-max", "9223372036854775807\n" }, { "fs/file-nr", "1000\t0\t9223372036854775807\n" }, { "fs/nr_open", "1048576\n" }, { "fs/pipe-max-size", "1048576\n" }, { "fs/inotify/max_user_watches", "524288\n" }, { "fs/inotify/max_user_instances", "1024\n" }, { "fs/inotify/max_queued_events", "16384\n" }, { "fs/epoll/max_user_watches", "3000000\n" },
        { "vm/overcommit_memory", "1\n" }, { "vm/overcommit_ratio", "50\n" }, { "vm/max_map_count", "1048576\n" }, { "vm/mmap_min_addr", "65536\n" }, { "vm/swappiness", "60\n" }, { "net/core/somaxconn", "4096\n" }, { "net/core/rmem_max", "212992\n" }, { "net/core/wmem_max", "212992\n" }, { "net/ipv4/ip_local_port_range", "32768\t60999\n" }, { "net/ipv4/tcp_rmem", "4096\t131072\t6291456\n" }, { "net/ipv4/tcp_wmem", "4096\t16384\t4194304\n" }, { "net/ipv4/ip_forward", "0\n" }, { "net/ipv6/conf/all/disable_ipv6", "1\n" } };
    char b[128]; for (u64 i = 0; i < ARRLEN(ps); i++) { snprintf(b, 128, "/proc/sys/%s", ps[i][0]); put_text(b, ps[i][1]); }
    char id[40]; uuid(id); put_text("/proc/sys/kernel/random/boot_id", id);
    extern const struct fops maxun_fops; put_text("/proc/sys/user/max_user_namespaces", ""); struct dentry *mu = path_walk(g_root, "proc/sys/user/max_user_namespaces", 0, 0); if (!IS_ERR(mu)) { mu->i->fop = &maxun_fops; mu->i->mode = S_IFREG | 0666; d_put(mu); }
    extern const struct fops memory_fops, keep_fops, eject_fops, power_fops, display_fops, vpn_fops, veil_fops, hw_fops, wifi_fops, splash_fops, crash_fops, report_fops; static const struct { const char *nm; const struct fops *f; } own[] = { { "/sys/kernel/thunder/display", &display_fops }, { "/sys/kernel/thunder/eject", &eject_fops }, { "/sys/kernel/thunder/memory", &memory_fops }, { "/sys/kernel/thunder/keep", &keep_fops }, { "/sys/kernel/thunder/power", &power_fops }, { "/sys/kernel/thunder/vpn", &vpn_fops }, { "/sys/kernel/thunder/veil", &veil_fops }, { "/sys/kernel/thunder/hardware", &hw_fops }, { "/sys/kernel/thunder/wifi", &wifi_fops }, { "/sys/kernel/thunder/splash", &splash_fops }, { "/sys/kernel/thunder/crash", &crash_fops }, { "/sys/kernel/thunder/report", &report_fops }, { "/proc/sys/vm/drop_caches", &drop_fops } };
    extern const struct fops bootlist_fops; if (efi_there()) { put_text("/sys/kernel/thunder/bootlist", ""); struct dentry *k = path_walk(g_root, "sys/kernel/thunder/bootlist", 0, 0); if (!IS_ERR(k)) { k->i->fop = &bootlist_fops; d_put(k); } }
    for (u64 i = 0; i < ARRLEN(own); i++) { const char *nm = own[i].nm; put_text(nm, ""); struct dentry *k = path_walk(g_root, nm + 1, 0, 0); if (!IS_ERR(k)) { k->i->fop = own[i].f; if (own[i].f == &wifi_fops) k->i->mode |= 0222; d_put(k); } }
    static const struct fops uu = { .read = uu_rd }; put_text("/proc/sys/kernel/random/uuid", ""); struct dentry *d = path_walk(g_root, "proc/sys/kernel/random/uuid", 0, 0); if (!IS_ERR(d)) { d->i->fop = &uu; d_put(d); }
    char q[24], all[24]; snprintf(q, 24, g_ncpu > 1 ? "0-%d\n" : "0\n", g_ncpu - 1); cpumask(all, g_ncpu == 64 ? ~0ull : (1ull << g_ncpu) - 1);
    static const char *const fs[] = { "online", "possible", "present" }; for (int i = 0; i < 3; i++) { snprintf(b, 128, "/sys/devices/system/cpu/%s", fs[i]); put_text(b, q); } put_text("/sys/devices/system/cpu/isolated", "\n"); put_text("/sys/devices/system/cpu/kernel_max", "63\n");
    for (int i = 0; i < g_ncpu; i++) {
        char v[32]; snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/core_id", i); snprintf(v, 32, "%d\n", i); put_text(b, v); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", i); put_text(b, "0\n");
        snprintf(v, 32, "%d\n", i); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", i); put_text(b, v); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/core_cpus_list", i); put_text(b, v); char me[24]; cpumask(me, 1ull << i); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings", i); put_text(b, me); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/core_siblings", i); put_text(b, all); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/topology/core_siblings_list", i); put_text(b, q);
        snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i); u32 power_top(void); snprintf(v, 32, "%u000\n", power_top()); put_text(b, v); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i); put_text(b, v);
        static const char *const ct[4][4] = { { "1", "Data", "32K", "8" }, { "1", "Instruction", "32K", "8" }, { "2", "Unified", "256K", "4" }, { "3", "Unified", "8192K", "16" } };
        for (int c = 0; c < 4; c++) { static const char *const cf[4] = { "level", "type", "size", "ways_of_associativity" }; for (int z = 0; z < 4; z++) { snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cache/index%d/%s", i, c, cf[z]); snprintf(v, 32, "%s\n", ct[c][z]); put_text(b, v); } snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cache/index%d/coherency_line_size", i, c); put_text(b, "64\n");
            snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cache/index%d/shared_cpu_map", i, c); put_text(b, c == 3 ? all : me); snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cache/index%d/shared_cpu_list", i, c); snprintf(v, 32, "%d\n", i); put_text(b, c == 3 ? q : v);
            snprintf(b, 128, "/sys/devices/system/cpu/cpu%d/cache/index%d/id", i, c); snprintf(v, 32, "%d\n", c == 3 ? 0 : i); put_text(b, v); }
    }
    put_text("/sys/devices/system/node/node0/cpulist", q); put_text("/sys/devices/system/node/node0/cpumap", all); put_text("/sys/devices/system/node/online", "0\n"); put_text("/sys/devices/system/node/possible", "0\n"); put_text("/sys/kernel/mm/transparent_hugepage/enabled", "always madvise [never]\n"); put_text("/sys/kernel/mm/transparent_hugepage/hpage_pmd_size", "2097152\n");
    void dmi_init(void); dmi_init();
    vfs_mknod(g_root, "sys/fs", S_IFDIR | 0755, 0, 0); vfs_mknod(g_root, "sys/fs/cgroup", S_IFDIR | 0755, 0, 0); vfs_mknod(g_root, "sys/module", S_IFDIR | 0755, 0, 0); vfs_mknod(g_root, "sys/bus", S_IFDIR | 0755, 0, 0); vfs_mknod(g_root, "sys/class", S_IFDIR | 0755, 0, 0); vfs_mknod(g_root, "sys/firmware", S_IFDIR | 0755, 0, 0);
    while (lates) { struct late *x = lates; lates = x->next; if (x->lnk) put_link(x->p, x->t); else put_text(x->p, x->t); kfree(x->p); kfree(x->t); kfree(x); }
}
