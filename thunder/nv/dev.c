// /dev/nvidiactl, /dev/nvidia0 and /dev/nvidia-modeset: where NVIDIA's OpenGL and Vulkan libraries knock.
#include "ours.h"
#include "nv-ioctl.h"
#include "nv-ioctl-numbers.h"
#include "nv_escape.h"
#include "nvos.h"
#include "nv-unix-nvos-params-wrappers.h"
#define CTL 255
#define KMS 254
u64 nvmem_pa(struct nvmem *m, u64 i); void nvmem_put(struct nvmem *m); long kms_ioctl(struct nvf *n, u32 cmd, u64 arg); void kms_close(struct nvf *n); int kms_news(struct nvf *n);
#define NVF(x) container_of(x, struct nvf, p)

// A file gets its private part when it's first used. Until then priv is just the minor number, plus one.
struct nvf *nvf_of(struct file *f) {
    if ((u64)f->priv > 4096) return f->priv;
    struct nvf *n = kmz(sizeof *n); if (!n) return 0; n->minor = (int)(u64)f->priv - 1; n->f = f; f->priv = n; return n;
}
static nv_state_t *nv_of(struct nvf *n) { return n->minor == CTL ? &g_ctl : &g_card.nv; }

// ---- events. The card can call from an interrupt, where nobody may touch a wait queue, so a thread rings the bell.
static struct { lk_t l; struct nvf *h; struct gate g; } bl;
void bell(struct nvf *n) { u64 f = irq_save(); lk(&bl.l); if (!n->rung) { n->rung = 1; n->ring = bl.h; bl.h = n; } ulk(&bl.l); irq_restore(f); gate_up(&bl.g); }
static void ringer(void *a) {      // keeps the big lock while it looks at a file, and so does close
    (void)a; for (;;) { gate_down(&bl.g, 2); lk(&bl.l); struct nvf *n = bl.h; if (n) { bl.h = n->ring; n->rung = 0; } ulk(&bl.l); if (n) wq_wake(&n->wq, POLLIN | POLLPRI); }
}
void nv_post_event(nv_event_t *e, NvHandle h, NvU32 i, NvU32 i32, NvU16 i16, NvBool data) {
    struct nvf *n = NVF(e->nvfp); struct nvev *v = data ? kmz(sizeof *v) : 0; if (data && !v) return;
    if (v) { v->e = *e; v->e.hObject = h; v->e.index = i; v->e.info32 = i32; v->e.info16 = i16; }
    u64 f = irq_save(); lk(&n->l); if (v) { if (n->h) n->t->next = v; else n->h = v; n->t = v; } else n->plain = 1; ulk(&n->l); irq_restore(f); bell(n);
}
NvS32 nv_get_event(nv_file_private_t *p, nv_event_t *e, NvU32 *more) {
    struct nvf *n = NVF(p); u64 f = irq_save(); lk(&n->l); struct nvev *v = n->h; if (v) { n->h = v->next; *e = v->e; *more = n->h != 0; } ulk(&n->l); irq_restore(f);
    if (!v) return NV_ERR_GENERIC; kmf(v); return NV_OK;
}
static u32 n_poll(struct file *f, struct waitq **q) {
    struct nvf *n = nvf_of(f); if (!n) return POLLERR; q[0] = &n->wq; if (n->minor == KMS) return kms_news(n) ? POLLIN | POLLPRI : 0;
    lk(&n->l); int any = n->h || n->plain; n->plain = 0; ulk(&n->l); return any ? POLLIN | POLLPRI : 0;
}

// ---- files, from their side
nv_file_private_t *nv_get_file_private(NvS32 fd, NvBool ctl, void **priv) {
    u64 fl = irq_save(); struct file *f = cur->fd ? fd_grab(cur->fd, fd) : 0; struct nvf *n = f && f->op == &nv_fops ? nvf_of(f) : 0; irq_restore(fl);
    if (n && n->minor != KMS && (n->minor == CTL) == !!ctl) { *priv = f; return &n->p; }
    if (f) nv_put_file_private(f); return 0;
}
void nv_put_file_private(void *f) { IO_CLOSE(); file_put(f); IO_OPEN(); }
NV_STATUS nv_add_mapping_context_to_file(nv_state_t *nv, nv_usermap_access_params_t *a, NvU32 prot, void *m, NvU64 idx, NvU32 fd) {
    void *pf; int ctl = NV_IS_CTL_DEVICE(nv) != 0; nv_file_private_t *p = nv_get_file_private((NvS32)fd, (NvBool)ctl, &pf); if (!p) return NV_ERR_INVALID_ARGUMENT;
    struct nvmap *c = &NVF(p)->map; NV_STATUS r = NV_OK;
    if (c->ok) r = NV_ERR_STATE_IN_USE;
    else { *c = (struct nvmap){ .dev = !ctl, .cache = (int)a->caching, .wr = (prot & NV_PROTECT_WRITEABLE) != 0, .m = m, .idx = idx, .pa = a->mmap_start, .len = a->mmap_size }; if (ctl) { c->cache = c->m->cache; c->len = PG_UP((a->addr & 4095) + a->size); } c->ok = 1; }
    nv_put_file_private(pf); return r;
}
NV_STATUS nv_get_usermap_access_params(nv_state_t *nv, nv_usermap_access_params_t *a) { (void)nv; a->remap_prot_extra = 0; return NV_OK; }

// ---- mmap: the call before it said what this file stands for now
static u64 n_pfn(struct vma *v, u64 i) { struct nvmem *m = v->priv; return m ? nvmem_pa(m, i) >> 12 : i; }
static void n_dup(struct vma *v) { struct nvmem *m = v->priv; if (m) __atomic_add_fetch(&m->ref, 1, __ATOMIC_ACQ_REL); }
static void n_drop(struct vma *v) { if (v->priv) nvmem_put(v->priv); }
static long n_mmap(struct file *f, struct vma *v) {
    struct nvf *n = nvf_of(f); if (!n || n->minor == KMS) return -EINVAL; struct nvmap *c = &n->map; u64 len = v->end - v->start; if (!c->ok || len > PG_UP(c->len)) return -EINVAL;
    if ((v->prot & PROT_WRITE) && !c->wr) return -EACCES;
    if (c->dev) { v->pfn = c->pa >> 12; v->cache = c->cache == NV_MEMORY_WRITECOMBINED ? 1 : 2; }
    else { if (c->idx + (len >> 12) > c->m->np) return -EINVAL; v->pfn = c->idx; v->priv = c->m; v->cache = c->cache == NV_MEMORY_WRITECOMBINED ? 1 : c->cache == NV_MEMORY_CACHED || c->cache == NV_MEMORY_WRITEBACK ? 0 : 2; n_dup(v); }
    v->flags |= VMF_PFN; c->ok = 0; return 0;
}

// ---- ioctl
static long cards(void *a, u32 sz) {
    u32 k = sz / sizeof(nv_ioctl_card_info_t); nv_ioctl_card_info_t *c = a; if (!k) return -EINVAL; memset(a, 0, sz); if (!g_have) return 0; nv_state_t *nv = &g_card.nv;
    c->valid = NV_TRUE; c->pci_info = nv->pci_info; c->gpu_id = nv->gpu_id; c->interrupt_line = (NvU16)nv->interrupt_line; c->reg_address = nv->regs->cpu_address; c->reg_size = nv->regs->size; c->fb_address = nv->fb->cpu_address; c->fb_size = nv->fb->size; c->minor_number = 0; return 0;
}
static long talk_to(struct nvf *n, u32 nr, void *a, u32 sz) {
    #define NEED(T) if (sz < sizeof(T)) return -EINVAL
    switch (nr) {
    case NV_ESC_CARD_INFO: return cards(a, sz);
    case NV_ESC_CHECK_VERSION_STR: return rm_perform_version_check(0, a, sz) == NV_OK ? 0 : -EINVAL;
    case NV_ESC_ATTACH_GPUS_TO_FD: for (u32 i = 0; i < sz / 4; i++) if (((NvU32 *)a)[i] && (!g_have || ((NvU32 *)a)[i] != g_card.nv.gpu_id)) return -EINVAL; return 0;
    case NV_ESC_SYS_PARAMS: NEED(nv_ioctl_sys_params_t); ((nv_ioctl_sys_params_t *)a)->memblock_size = 0; return 0;
    case NV_ESC_WAIT_OPEN_COMPLETE: NEED(nv_ioctl_wait_open_complete_t); ((nv_ioctl_wait_open_complete_t *)a)->rc = 0; ((nv_ioctl_wait_open_complete_t *)a)->adapterStatus = NV_OK; return 0;
    case NV_ESC_QUERY_DEVICE_INTR: { NEED(nv_ioctl_query_device_intr); if (n->minor == CTL) return -EINVAL; nv_ioctl_query_device_intr *q = a; q->intrStatus = g_card.nv.regs->map[NV_RM_DEVICE_INTR_ADDRESS >> 2]; q->status = NV_OK; return 0; }
    case NV_ESC_EXPORT_TO_DMABUF_FD: return -EINVAL;
    }
    return rm_ioctl(0, nv_of(n), &n->p, nr, a, sz) == NV_OK ? 0 : -EINVAL;
}
static long n_ioctl(struct file *f, u32 cmd, u64 arg) {
    struct nvf *n = nvf_of(f); if (!n) return -ENOMEM; if (n->minor == KMS) return kms_ioctl(n, cmd, arg); if (n->minor != CTL && !g_have) return -EIO;
    u32 nr = cmd & 255, sz = cmd >> 16 & 0x3FFF; if ((cmd >> 8 & 255) != NV_IOCTL_MAGIC) return -ENOTTY; long r = 0; IO_OPEN();
    if (nr == NV_ESC_IOCTL_XFER_CMD) { nv_ioctl_xfer_t x; if (sz != sizeof x || copy_in(&x, arg, sizeof x)) { r = -EFAULT; goto out; } nr = x.cmd; sz = x.size; arg = (u64)x.ptr; if (sz > NV_ABSOLUTE_MAX_IOCTL_SIZE) { r = -EINVAL; goto out; } }
    void *a = sz ? km(sz) : 0; if (sz && !a) { r = -ENOMEM; goto out; }
    if (sz && copy_in(a, arg, sz)) r = -EFAULT; else { r = talk_to(n, nr, a, sz); if (sz && copy_out(arg, a, sz)) r = -EFAULT; }
    kmf(a);
out: IO_CLOSE(); return r;
}
static void n_close(struct file *f) {
    if ((u64)f->priv <= 4096) return; struct nvf *n = f->priv; IO_OPEN(); if (n->minor == KMS) kms_close(n); else rm_cleanup_file_private(0, nv_of(n), &n->p); IO_CLOSE();
    lk(&bl.l); if (n->rung) { struct nvf **p = &bl.h; while (*p && *p != n) p = &(*p)->ring; if (*p) *p = n->ring; } ulk(&bl.l);
    for (struct nvev *v = n->h, *x; v; v = x) { x = v->next; kmf(v); } f->priv = 0; kmf(n);
}
const struct fops nv_fops = { .poll = n_poll, .ioctl = n_ioctl, .mmap = n_mmap, .close = n_close, .vma_dup = n_dup, .vma_drop = n_drop, .pfn = n_pfn };

void dev_start(void) {
    IO_CLOSE(); task_new_kernel(ringer, 0, "nvidia-bell"); sys_add("/sys/module/nvidia/version", "550.163.01\n"); sys_add("/sys/module/nvidia/initstate", "live\n");
    dev_add("/dev/nvidiactl", S_IFCHR | 0666, MKDEV(195, CTL), &nv_fops, (void *)(CTL + 1)); dev_add("/dev/nvidia-modeset", S_IFCHR | 0666, MKDEV(195, KMS), &nv_fops, (void *)(KMS + 1));
    if (g_have) dev_add("/dev/nvidia0", S_IFCHR | 0666, MKDEV(195, 0), &nv_fops, (void *)1); IO_OPEN();
}
