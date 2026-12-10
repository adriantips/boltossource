#include <stdint.h>
#include "syscall.h"
#include "serial.h"
#include "mm.h"
#include "vmm.h"
#include "pmm.h"
#include "vfs.h"
#include "proc.h"
#include "kprintf.h"
#include "framebuffer.h"
#include "keyboard.h"
#include "http.h"
#include "socket.h"
#include "net.h"
#include "string.h"
#include "ns.h"
#include "p9.h"

#define IA32_EFER  0xC0000080
#define IA32_STAR  0xC0000081
#define IA32_LSTAR 0xC0000082
#define IA32_FMASK 0xC0000084

#define PG_UP(x) (((x) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))
#define PG_DN(x) ((x) & ~(PAGE_SIZE - 1))

static inline void wrmsr(uint32_t msr, uint64_t v) {
    __asm__ volatile("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static uint8_t   syscall_stack[16384] __attribute__((aligned(16)));
uint64_t         syscall_kstack_top;
uint64_t         syscall_user_rsp;

void syscall_init(void) {
    syscall_kstack_top = (uint64_t)(syscall_stack + sizeof syscall_stack);

    wrmsr(IA32_STAR, ((uint64_t)0x10 << 48) | ((uint64_t)0x08 << 32));
    wrmsr(IA32_LSTAR, (uint64_t)syscall_entry);
    wrmsr(IA32_FMASK, 0x200);
    wrmsr(IA32_EFER, rdmsr(IA32_EFER) | 1);
}

static inline int uok(uint64_t p) { return p != 0 && p < PHYS_BASE; }

static uint64_t do_brk(proc_t *p, uint64_t target) {
    if (target == 0) return p->brk_cur;
    uint64_t old = p->brk_cur;
    if (target > old) {
        for (uint64_t va = PG_UP(old); va < PG_UP(target); va += PAGE_SIZE) {
            if (vmm_get_phys(p->cr3, va)) continue;
            uint64_t fr = pmm_alloc_frame();
            if (!fr) return old;
            uint8_t *kv = (uint8_t *)P2V(fr);
            for (int i = 0; i < (int)PAGE_SIZE; i++) kv[i] = 0;
            if (vmm_map(p->cr3, va, fr, PTE_PRESENT | PTE_WRITE | PTE_USER) != 0) {
                pmm_free_frame(fr); return old;
            }
        }
    } else if (target < old) {
        for (uint64_t va = PG_UP(target); va < PG_UP(old); va += PAGE_SIZE) {
            uint64_t ph = vmm_get_phys(p->cr3, va);
            if (ph) { vmm_unmap(p->cr3, va); pmm_free_frame(PG_DN(ph)); }
        }
    }
    p->brk_cur = target;
    return target;
}

static uint64_t do_mmap(proc_t *p, uint64_t len, uint64_t prot) {
    if (len == 0) return (uint64_t)-1;
    uint64_t pages = (len + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t base  = p->mmap_cur;
    uint64_t flags = PTE_PRESENT | PTE_USER | ((prot & PROT_WRITE) ? PTE_WRITE : 0);
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t fr = pmm_alloc_frame();
        if (!fr) return (uint64_t)-1;
        uint8_t *kv = (uint8_t *)P2V(fr);
        for (int j = 0; j < (int)PAGE_SIZE; j++) kv[j] = 0;
        if (vmm_map(p->cr3, base + i * PAGE_SIZE, fr, flags) != 0) {
            pmm_free_frame(fr); return (uint64_t)-1;
        }
    }
    p->mmap_cur += pages * PAGE_SIZE;
    return base;
}

static uint64_t do_fbinfo(proc_t *p, uint64_t uptr) {
    (void)p;
    if (!uok(uptr)) return (uint64_t)-1;
    if (!fb_present()) return (uint64_t)-1;
    struct { uint64_t ptr; uint32_t w, h, pitch_px; } *u = (void *)uptr;
    u->ptr = 0; u->w = fb_width(); u->h = fb_height(); u->pitch_px = fb_width();
    g_fb_exclusive = 1;
    return 0;
}

static uint64_t do_fbpresent(uint64_t ubuf) {
    if (!g_fb_exclusive || !fb_present()) return (uint64_t)-1;
    uint64_t bytes = (uint64_t)fb_width() * fb_height() * 4;
    if (!uok(ubuf) || !uok(ubuf + bytes - 1)) return (uint64_t)-1;
    fb_blit((const uint32_t *)ubuf);
    return 0;
}

uint64_t syscall_dispatch(uint64_t num, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a5;
    proc_t *p = proc_current();

    switch (num) {
    case SYS_READ: {
        if (!p || !uok(a2)) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        return (uint64_t)vfs_read(f, (void *)a2, a3);
    }
    case SYS_WRITE: {
        if (!p || !uok(a2)) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        return (uint64_t)vfs_write(f, (const void *)a2, a3);
    }
    case SYS_OPEN: {
        if (!p || !uok(a1)) return (uint64_t)-1;
        file *f = vfs_open((const char *)a1, (int)a2);
        if (!f) return (uint64_t)-1;
        int fd = proc_fd_alloc(p, f);
        if (fd < 0) { vfs_close(f); return (uint64_t)-1; }
        return (uint64_t)fd;
    }
    case SYS_CLOSE:
        if (!p) return (uint64_t)-1;
        return (uint64_t)proc_fd_close(p, (int)a1);
    case SYS_FSTAT: {
        if (!p || !uok(a2)) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        vstat st;
        if (vfs_fstat(f, &st) != 0) return (uint64_t)-1;
        uint64_t *u = (uint64_t *)a2;
        u[0] = st.size; u[1] = (uint64_t)st.is_dir;
        return 0;
    }
    case SYS_LSEEK: {
        if (!p) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        return (uint64_t)vfs_lseek(f, (int64_t)a2, (int)a3);
    }
    case SYS_MMAP:
        if (!p) return (uint64_t)-1;
        return do_mmap(p, a2, a3);
    case SYS_BRK:
        if (!p) return (uint64_t)-1;
        return do_brk(p, a1);
    case SYS_YIELD:  return 0;
    case SYS_GETPID: return p ? (uint64_t)p->pid : 0;
    case SYS_EXIT:   proc_exit((int)a1);

    case SYS_FBINFO:
        if (!p) return (uint64_t)-1;
        return do_fbinfo(p, a1);
    case SYS_GETKEY:
        return (uint64_t)(int64_t)kbd_trygetc();
    case SYS_HTTPGET: {
        if (!p || !uok(a1) || !uok(a2) || a3 == 0) return (uint64_t)-1;
        int status = 0;
        int n = http_get((const char *)a1, (char *)a2, (uint32_t)a3, &status, 0, 0);
        if (a4 && uok(a4)) *(int *)a4 = status;
        return (uint64_t)(int64_t)n;
    }
    case SYS_SOCKET: {
        if (!p) return (uint64_t)-1;
        file *f = sock_create((int)a1, (int)a2);
        if (!f) return (uint64_t)-1;
        int fd = proc_fd_alloc(p, f);
        if (fd < 0) { vfs_close(f); return (uint64_t)-1; }
        return (uint64_t)fd;
    }
    case SYS_CONNECT: {
        if (!p) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        return (uint64_t)(int64_t)sock_connect(f, (uint32_t)a2, (uint16_t)a3, (uint32_t)a4);
    }
    case SYS_LISTEN: {
        if (!p) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        return (uint64_t)(int64_t)sock_listen(f, (uint16_t)a2);
    }
    case SYS_ACCEPT: {
        if (!p) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        if ((a2 && !uok(a2)) || (a3 && !uok(a3))) return (uint64_t)-1;
        uint32_t ip = 0; uint16_t port = 0;
        file *nf = sock_accept(f, &ip, &port, (uint32_t)a4);
        if (!nf) return (uint64_t)-1;
        int fd = proc_fd_alloc(p, nf);
        if (fd < 0) { vfs_close(nf); return (uint64_t)-1; }
        if (a2) *(uint32_t *)a2 = ip;
        if (a3) *(uint16_t *)a3 = port;
        return (uint64_t)fd;
    }
    case SYS_RESOLVE: {
        if (!p || !uok(a1) || !uok(a2)) return (uint64_t)-1;
        uint32_t ip = 0;
        if (!dns_resolve((const char *)a1, &ip, 3000)) return (uint64_t)-1;
        *(uint32_t *)a2 = ip;
        return 0;
    }

    case SYS_CONNECT6: {
        if (!p || !uok(a2)) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        ip6_addr v6;
        memcpy(v6.b, (const void *)a2, 16);
        netaddr dst = netaddr_v6(&v6);
        return (uint64_t)(int64_t)sock_connect_addr(f, &dst, (uint16_t)a3, (uint32_t)a4);
    }
    case SYS_ACCEPT6: {
        if (!p) return (uint64_t)-1;
        file *f = proc_fd_get(p, (int)a1);
        if (!f) return (uint64_t)-1;
        if ((a2 && !uok(a2)) || (a3 && !uok(a3))) return (uint64_t)-1;
        netaddr peer; uint16_t port = 0;
        file *nf = sock_accept_addr(f, &peer, &port, (uint32_t)a4);
        if (!nf) return (uint64_t)-1;
        int fd = proc_fd_alloc(p, nf);
        if (fd < 0) { vfs_close(nf); return (uint64_t)-1; }
        if (a2) {
            if (peer.af == NET_AF_INET6) memcpy((void *)a2, peer.v6.b, 16);
            else memset((void *)a2, 0, 16);
        }
        if (a3) *(uint16_t *)a3 = port;
        return (uint64_t)fd;
    }
    case SYS_RESOLVE6: {
        if (!p || !uok(a1) || !uok(a2)) return (uint64_t)-1;
        ip6_addr v6;
        if (!dns_resolve6((const char *)a1, &v6, 3000)) return (uint64_t)-1;
        memcpy((void *)a2, v6.b, 16);
        return 0;
    }

    case SYS_BIND:
        if (!p || !uok(a1) || !uok(a2)) return (uint64_t)-1;
        return (uint64_t)(int64_t)ns_bind((const char *)a1, (const char *)a2, (int)a3);
    case SYS_MOUNT: {
        if (!p || !uok(a1) || !uok(a2) || (a4 && !uok(a4))) return (uint64_t)-1;
        if (ns_current()->nomnt) return (uint64_t)-1;
        ns_tree *t = p9_mount((const char *)a1, a4 ? (const char *)a4 : "");
        if (!t) return (uint64_t)-1;
        int rc = ns_mount_tree(t, (const char *)a2, (int)a3);
        ns_tree_put(t);
        return (uint64_t)(int64_t)rc;
    }
    case SYS_UNMOUNT:
        if (!p || (a1 && !uok(a1)) || !uok(a2)) return (uint64_t)-1;
        return (uint64_t)(int64_t)ns_unmount(a1 ? (const char *)a1 : 0, (const char *)a2);
    case SYS_RFORK:
        if (!p) return (uint64_t)-1;
        return (uint64_t)(int64_t)ns_rfork((int)a1);

    case SYS_ABI:
        return (uint64_t)BOLT_ABI_VERSION;

    case SYS_FBPRESENT:
        return do_fbpresent(a1);
    case SYS_FBEND:
        g_fb_exclusive = 0;
        return 0;
    default:         return (uint64_t)-1;
    }
}
