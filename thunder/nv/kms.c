// The screen half: NVIDIA's display code wants a small system of its own, and drm.c wants a struct gpu.
#include "ours.h"
#include "nvkms-kapi.h"
#include "nvidia-modeset-os-interface.h"
#include "nvkms.h"
#include "nvkms-ioctl.h"
#include "../kernel/gpu.h"
#include <stdarg.h>
#define KMS 254

static struct gate big;        // they call it nvkms_lock, and every way in takes it
struct nvkms_per_open { void *data; int kernel, news; struct nvf *n; struct NvKmsKapiDevice *dev; struct job j; volatile int due; };
static struct os_work_queue kq;

// ---- the small system
NvBool nvkms_output_rounding_fix(void) { return NV_TRUE; }
NvBool nvkms_disable_hdmi_frl(void) { return NV_FALSE; }
NvBool nvkms_disable_vrr_memclk_switch(void) { return NV_FALSE; }
NvBool nvkms_hdmi_deepcolor(void) { return NV_TRUE; }
NvBool nvkms_vblank_sem_control(void) { return NV_TRUE; }
NvBool nvkms_opportunistic_display_sync(void) { return NV_TRUE; }
NvBool nvkms_allow_write_combining(void) { return NV_TRUE; }
NvBool nvkms_syncpt_op(enum NvKmsSyncPtOp op, NvKmsSyncPtOpParams *p) { (void)op; (void)p; return NV_FALSE; }
void nvkms_call_rm(void *ops) { rm_kernel_rmapi_op(0, ops); }
void *nvkms_alloc(size_t n, NvBool zero) { return zero ? kmz(n) : km(n); }
void nvkms_free(void *p, size_t n) { (void)n; if (p) kmf(p); }
void *nvkms_memset(void *p, NvU8 c, size_t n) { return memset(p, c, n); }
void *nvkms_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *nvkms_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
int nvkms_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
size_t nvkms_strlen(const char *s) { return strlen(s); }
int nvkms_strcmp(const char *a, const char *b) { return strcmp(a, b); }
char *nvkms_strncpy(char *d, const char *s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
void nvkms_usleep(NvU64 us) { nap_us(us); }
NvU64 nvkms_get_usec(void) { return now_ns() / 1000; }
int nvkms_copyin(void *k, NvU64 u, size_t n) { return copy_in(k, u, n) ? -EFAULT : 0; }
int nvkms_copyout(NvU64 u, const void *k, size_t n) { return copy_out(u, k, n) ? -EFAULT : 0; }
void nvkms_yield(void) { os_schedule(); }
void nvkms_dump_stack(void) { os_dump_stack(); }
int nvkms_vsnprintf(char *b, size_t n, const char *f, va_list a) { return vsnprintf(b, n, f, a); }
int nvkms_snprintf(char *b, size_t n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
void nvkms_log(const int lvl, const char *gpu, const char *m) { if (lvl || strstr(g_cmdline, "nvtalk")) kprintf("nvidia-modeset: %s%s\n", gpu, m); }
struct nvkms_backlight_device *nvkms_register_backlight(NvU32 g, NvU32 d, void *p, NvU32 b) { (void)g; (void)d; (void)p; (void)b; return 0; }
void nvkms_unregister_backlight(struct nvkms_backlight_device *b) { (void)b; }
nvkms_sema_handle_t *nvkms_sema_alloc(void) { return os_alloc_semaphore(1); }
void nvkms_sema_free(nvkms_sema_handle_t *s) { kmf(s); }
void nvkms_sema_down(nvkms_sema_handle_t *s) { gate_down((struct gate *)s, 1); }
void nvkms_sema_up(nvkms_sema_handle_t *s) { gate_up((struct gate *)s); }

// Something several people hold on to. Whoever comes back for it may find it gone.
struct nvkms_ref_ptr { volatile int n; void *volatile p; };
struct nvkms_ref_ptr *nvkms_alloc_ref_ptr(void *p) { struct nvkms_ref_ptr *r = kmz(sizeof *r); if (r) { r->n = 1; r->p = p; } return r; }
void nvkms_inc_ref(struct nvkms_ref_ptr *r) { __atomic_add_fetch(&r->n, 1, __ATOMIC_ACQ_REL); }
void *nvkms_dec_ref(struct nvkms_ref_ptr *r) { void *p = r->p; if (!__atomic_sub_fetch(&r->n, 1, __ATOMIC_ACQ_REL)) { kmf(r); p = 0; } return p; }
void nvkms_free_ref_ptr(struct nvkms_ref_ptr *r) { if (r) { r->p = 0; nvkms_dec_ref(r); } }

// Timers. at: 1 waiting for its time, 2 in the queue, 3 done. Freed in the queue means nobody may call it, and the queue sweeps it up.
struct nvkms_timer_t { struct timer t; struct job j; nvkms_timer_proc_t *fn; void *a; struct nvkms_ref_ptr *r; NvU32 u; int at, gone, own; };
static lk_t tl;
static void t_ring(struct timer *t) { struct nvkms_timer_t *h = container_of(t, struct nvkms_timer_t, t); lk(&tl); int go = h->at == 1; if (go) h->at = 2; ulk(&tl); if (go) q_push(&kq, &h->j); }
static void t_go(void *a) {
    struct nvkms_timer_t *h = a; gate_down(&big, 2); u64 f = irq_save(); lk(&tl); h->at = 3; int gone = h->gone, own = h->own; ulk(&tl); irq_restore(f);
    if (!gone) { void *p = h->r ? nvkms_dec_ref(h->r) : h->a; if (!h->r || p) h->fn(p, h->u); }
    gate_up(&big); if (gone || own) kmf(h);      // one without an owner is ours. One with, only if it was given back while it waited in the queue
}
static struct nvkms_timer_t *t_new(nvkms_timer_proc_t *fn, void *a, struct nvkms_ref_ptr *r, NvU32 u, NvU64 us) {
    struct nvkms_timer_t *h = kmz(sizeof *h); if (!h) return 0; h->fn = fn; h->a = a; h->r = r; h->u = u; h->own = r != 0; h->j.fn = t_go; h->j.a = h; h->t.fn = t_ring; if (r) nvkms_inc_ref(r);
    if (!us) { h->at = 2; q_push(&kq, &h->j); return h; }
    h->at = 1; u64 f = irq_save(); timer_add(&h->t, now_ns() + us * 1000); irq_restore(f); return h;
}
nvkms_timer_handle_t *nvkms_alloc_timer(nvkms_timer_proc_t *fn, void *a, NvU32 u, NvU64 us) { return t_new(fn, a, 0, u, us); }
NvBool nvkms_alloc_timer_with_ref_ptr(nvkms_timer_proc_t *fn, struct nvkms_ref_ptr *r, NvU32 u, NvU64 us) { return t_new(fn, 0, r, u, us) != 0; }
void nvkms_free_timer(nvkms_timer_handle_t *h) {
    if (!h) return; u64 f = irq_save(); timer_del(&h->t); lk(&tl); int now = h->at != 2; if (!now) h->gone = 1; ulk(&tl); irq_restore(f); if (now) kmf(h);
}

// ---- who's asking
NvBool nvkms_open_gpu(NvU32 id) { return g_have && id == g_card.nv.gpu_id; }
void nvkms_close_gpu(NvU32 id) { (void)id; }
NvU32 nvkms_enumerate_gpus(nv_gpu_info_t *g) {
    if (!g_have) return 0; nv_pci_info_t *p = &g_card.nv.pci_info; memset(g, 0, sizeof *g); g->gpu_id = g_card.nv.gpu_id; g->os_device_ptr = &g_card;
    g->pci_info.domain = p->domain; g->pci_info.bus = p->bus; g->pci_info.slot = p->slot; g->pci_info.function = p->function; return 1;
}
static struct nvf *by_fd(int fd) { u64 fl = irq_save(); struct file *f = cur->fd ? fd_grab(cur->fd, fd) : 0; struct nvf *n = f && f->op == &nv_fops ? nvf_of(f) : 0; irq_restore(fl); if (f) nv_put_file_private(f); return n; }      // the caller is inside a call on that very table, so it stays
void *nvkms_get_per_open_data(int fd) { struct nvf *n = by_fd(fd); struct nvkms_per_open *o = n && n->minor == KMS ? n->kms : 0; return o ? o->data : 0; }
NvBool nvkms_fd_is_nvidia_chardev(int fd) { return by_fd(fd) != 0; }
static void news(void *a) { struct nvkms_per_open *o = a; o->due = 0; nvKmsKapiHandleEventQueueChange(o->dev); }
void nvkms_event_queue_changed(nvkms_per_open_handle_t *o, NvBool any) {
    o->news = any; if (!any) return; if (!o->kernel) bell(o->n); else if (!__atomic_exchange_n(&o->due, 1, __ATOMIC_SEQ_CST)) q_push(&kq, &o->j);
}
static struct nvkms_per_open *o_new(struct nvf *n, struct NvKmsKapiDevice *d) {
    struct nvkms_per_open *o = kmz(sizeof *o); if (!o) return 0; o->n = n; o->dev = d; o->kernel = d != 0; o->j.fn = news; o->j.a = o;
    gate_down(&big, 1); o->data = nvKmsOpen(d ? 0 : os_get_current_process(), d ? NVKMS_CLIENT_KERNEL_SPACE : NVKMS_CLIENT_USER_SPACE, o); gate_up(&big); if (!o->data) { kmf(o); return 0; } return o;
}
static void o_end(struct nvkms_per_open *o) { gate_down(&big, 1); nvKmsClose(o->data); gate_up(&big); if (o->kernel) os_flush_work_queue(&kq); kmf(o); }
struct nvkms_per_open *nvkms_open_from_kapi(struct NvKmsKapiDevice *d) { return o_new(0, d); }
void nvkms_close_from_kapi(struct nvkms_per_open *o) { o_end(o); }
NvBool nvkms_ioctl_from_kapi(struct nvkms_per_open *o, NvU32 cmd, void *p, const size_t n) { gate_down(&big, 1); NvBool r = nvKmsIoctl(o->data, cmd, (NvU64)p, n); gate_up(&big); return r; }

// /dev/nvidia-modeset, for the libraries that bring a picture to the screen themselves
long kms_ioctl(struct nvf *n, u32 cmd, u64 arg) {
    struct NvKmsIoctlParams p; if (!g_have) return -ENODEV; if ((cmd >> 8 & 255) != NVKMS_IOCTL_MAGIC || (cmd & 255) != NVKMS_IOCTL_CMD || copy_in(&p, arg, sizeof p)) return -EINVAL; IO_OPEN(); long r = -ENOMEM;
    if (!n->kms) n->kms = o_new(n, 0); struct nvkms_per_open *o = n->kms;
    if (o) { gate_down(&big, 1); r = nvKmsIoctl(o->data, p.cmd, p.address, p.size) ? 0 : -EPERM; gate_up(&big); }
    IO_CLOSE(); return r;
}
void kms_close(struct nvf *n) { if (n->kms) o_end(n->kms); n->kms = 0; }
int kms_news(struct nvf *n) { struct nvkms_per_open *o = n->kms; return o && o->news; }

// ---- screens. The desktop draws into ordinary memory (pix), and what changed goes to whichever of two pictures in the card's memory isn't being shown.
static struct NvKmsKapiFunctionsTable K; static struct NvKmsKapiDevice *D; static struct NvKmsKapiDeviceResourcesInfo R;
struct shot { struct NvKmsKapiMemory *m; struct NvKmsKapiSurface *s; void *pa; u8 *va; u32 np; i32 d[4]; };
struct scr { NvKmsKapiDisplay dpy; NvU32 head, w, h, p; int lit, back; u8 *pix; struct shot b[2], c; struct NvKmsKapiDisplayMode mode, *ms; u32 nm; int best, cx, cy, con; };
static struct scr S[4]; static int ns; static struct gate paint; static struct job later; static volatile int isdue; static struct NvKmsKapiRequestedModeSetConfig *Q; static struct NvKmsKapiModeSetReplyConfig A;
static u32 hz(const struct NvKmsKapiDisplayMode *m) { return (m->timings.refreshRate + 500) / 1000; } static u32 away(const struct NvKmsKapiDisplayMode *m) { u32 h = hz(m); return h > 60 ? h - 60 : 60 - h; }

static void drop(struct shot *b) { if (b->s) K.destroySurface(D, b->s); if (b->va) kv_unmap(b->va, b->np); if (b->pa) K.unmapMemory(D, b->m, NVKMS_KAPI_MAPPING_TYPE_USER, b->pa); if (b->m) K.freeMemory(D, b->m); memset(b, 0, sizeof *b); }
static int make(struct shot *b, u32 w, u32 h, u32 p, int alpha) {
    NvU8 z = 0; u64 n = PG_UP((u64)p * h); memset(b, 0, sizeof *b); b->m = K.allocateVideoMemory(D, NvKmsSurfaceMemoryLayoutPitch, NVKMS_KAPI_ALLOCATION_TYPE_SCANOUT, n, &z); if (!b->m) return -ENOMEM;
    struct NvKmsKapiCreateSurfaceParams c = { 0 }; c.planes[0].memory = b->m; c.planes[0].pitch = p; c.width = w; c.height = h; c.format = alpha ? NvKmsSurfaceMemoryFormatA8R8G8B8 : NvKmsSurfaceMemoryFormatX8R8G8B8;
    if (!(b->s = K.createSurface(D, &c)) || !K.mapMemory(D, b->m, NVKMS_KAPI_MAPPING_TYPE_USER, &b->pa) || !(b->va = kv_map(0, (u64)b->pa, (u32)(n >> 12), PTE_PWT))) { drop(b); return -EIO; }
    b->np = (u32)(n >> 12); memset(b->va, 0, n); return 0;
}
static struct NvKmsKapiHeadRequestedConfig *ask(struct scr *s) {
    memset(Q, 0, sizeof *Q); memset(&A, 0, sizeof A); Q->headsMask = 1u << s->head; struct NvKmsKapiHeadRequestedConfig *q = &Q->headRequestedConfig[s->head];
    q->modeSetConfig.bActive = NV_TRUE; q->modeSetConfig.numDisplays = 1; q->modeSetConfig.displays[0] = s->dpy; q->modeSetConfig.mode = s->mode;
    struct NvKmsKapiCursorRequestedConfig *c = &q->cursorRequestedConfig; c->surface = s->con ? s->c.s : 0; c->compParams.compMode = NVKMS_COMPOSITION_BLENDING_MODE_PREMULT_ALPHA; c->dstX = (NvS16)s->cx; c->dstY = (NvS16)s->cy; return q;
}
static void picture(struct scr *s, struct NvKmsKapiHeadRequestedConfig *q, struct shot *b) {
    struct NvKmsKapiLayerRequestedConfig *l = &q->layerRequestedConfig[NVKMS_KAPI_LAYER_PRIMARY_IDX]; struct NvKmsKapiLayerConfig *c = &l->config; c->surface = b->s; c->compParams.compMode = NVKMS_COMPOSITION_BLENDING_MODE_OPAQUE;
    c->rrParams.rotation = NVKMS_ROTATION_0; c->minPresentInterval = 1; c->srcWidth = c->dstWidth = (NvU16)s->w; c->srcHeight = c->dstHeight = (NvU16)s->h; l->flags.surfaceChanged = NV_TRUE;
}
static void grow(i32 *d, const i32 *r) { if (d[0] >= d[2]) { memcpy(d, r, 16); return; } d[0] = MIN(d[0], r[0]); d[1] = MIN(d[1], r[1]); d[2] = MAX(d[2], r[2]); d[3] = MAX(d[3], r[3]); }
static void wait_flip(struct scr *s) { NvBool p = NV_TRUE; for (u64 t = now_ns(); now_ns() - t < 100000000ull;) { if (!K.getFlipPendingStatus(D, s->head, NVKMS_KAPI_LAYER_PRIMARY_IDX, &p) || !p) return; nap_us(300); } }
static void swap(struct scr *s) {      // with paint
    struct shot *b = &s->b[s->back]; i32 *d = b->d; if (!s->lit || d[0] >= d[2]) return; wait_flip(s);
    for (i32 y = d[1]; y < d[3]; y++) memcpy(b->va + (u64)y * s->p + (u32)d[0] * 4, s->pix + (u64)y * s->p + (u32)d[0] * 4, (u64)(d[2] - d[0]) * 4);
    os_flush_cpu_write_combine_buffer(); memset(d, 0, 16); picture(s, ask(s), b); if (K.applyModeSetConfig(D, Q, &A, NV_TRUE)) s->back ^= 1; else { i32 all[4] = { 0, 0, (i32)s->w, (i32)s->h }; grow(d, all); }
}
static void n_show(int x, int y, int w, int h) { struct scr *s = &S[g_head]; i32 r[4] = { MAX(x, 0), MAX(y, 0), MIN(x + w, (i32)s->w), MIN(y + h, (i32)s->h) }; if (!s->lit || r[0] >= r[2] || r[1] >= r[3]) return; u64 f = irq_save(); static lk_t l; lk(&l); grow(s->b[0].d, r); grow(s->b[1].d, r); ulk(&l); irq_restore(f); }
static void all(void *a) { (void)a; isdue = 0; gate_down(&paint, 2); for (int i = 0; i < ns; i++) swap(&S[i]); gate_up(&paint); }
extern int dying;
static void n_turn(void) {
    if (dying) { for (int k = 0; k < 2; k++) if (S[0].b[k].va) for (u32 y = 0; y < S[0].h; y++) memcpy(S[0].b[k].va + (u64)y * S[0].p, S[0].pix + (u64)y * S[0].p, S[0].w * 4ull); return; }      // the last words, on whichever one is showing
    if (!may_nap()) { if (!__atomic_exchange_n(&isdue, 1, __ATOMIC_SEQ_CST)) q_push(&kq, &later); return; }      // the kernel itself wrote something, from wherever it was
    gate_down(&paint, 1); swap(&S[g_head]); gate_up(&paint);
}
static int n_many(void) { return ns; }
static int n_want(u32 *w, u32 *h) { struct scr *s = &S[g_head]; if (g_head >= ns || !s->nm) return 0; *w = s->ms[s->best].timings.hVisible; *h = s->ms[s->best].timings.vVisible; return 1; }
static int n_modes(u32 (*wh)[2], int most) {
    struct scr *s = &S[g_head]; int n = 0; for (u32 i = 0; i < s->nm && n < most; i++) { u32 w = s->ms[i].timings.hVisible, h = s->ms[i].timings.vVisible; int k = 0; while (k < n && (wh[k][0] != w || wh[k][1] != h)) k++; if (k < n || w < 800 || h < 600) continue; wh[n][0] = w; wh[n++][1] = h; } return n;
}
static int n_mode(u32 w, u32 h) {
    struct scr *s = &S[g_head]; int k = -1; if (g_head >= ns) return -ENODEV;      // of the same size, the one closest to 60 a second: that's what the desktop is paced for
    for (u32 i = 0; i < s->nm; i++) { struct NvKmsKapiDisplayModeTimings *t = &s->ms[i].timings; if (t->hVisible != w || t->vVisible != h || t->flags.interlaced || t->flags.doubleScan) continue; if (k < 0 || away(&s->ms[i]) < away(&s->ms[k])) k = (int)i; }
    if (k < 0) return -EINVAL; u32 al = MAX(R.caps.pitchAlignment, 64u), p = (w * 4 + al - 1) / al * al; struct scr n = *s; n.w = w; n.h = h; n.p = p; n.mode = s->ms[k]; n.back = 1; n.con = 0; memset(n.b, 0, sizeof n.b);
    if (!(n.pix = kmz((u64)p * h))) return -ENOMEM; int e = make(&n.b[0], w, h, p, 0); if (!e) e = make(&n.b[1], w, h, p, 0);
    gate_down(&paint, 1); if (!e) { wait_flip(s); struct NvKmsKapiHeadRequestedConfig *q = ask(&n); picture(&n, q, &n.b[0]); q->flags.activeChanged = q->flags.displaysChanged = q->flags.modeChanged = NV_TRUE; if (!K.applyModeSetConfig(D, Q, &A, NV_FALSE) || !K.applyModeSetConfig(D, Q, &A, NV_TRUE)) e = -EIO; }
    if (e) { gate_up(&paint); drop(&n.b[0]); drop(&n.b[1]); kmf(n.pix); kprintf("[nvidia] screen %d won't do %ux%u at %u (%d)\n", g_head + 1, w, h, hz(&n.mode), e); return e; }
    struct scr old = *s; n.lit = 1; *s = n; struct pic *o = &g_pic[g_head]; extern u8 *g_fb; extern u32 g_fbw, g_fbh, g_fbp; extern int g_fbswap;
    if (g_head) { *o->fb = n.pix; *o->w = w; *o->h = h; *o->p = p; *o->swap = 0; } else { g_fb = n.pix; g_fbw = w; g_fbh = h; g_fbp = p; g_fbswap = 0; } gate_up(&paint);
    kprintf("[nvidia] screen %d: %ux%u at %u\n", g_head + 1, w, h, hz(&n.mode));
    if (old.lit) { drop(&old.b[0]); drop(&old.b[1]); nap_us(20000); kmf(old.pix); } return 0;      // somebody may be halfway through a line of the old one
}
static int n_cursor(const u32 *px, int on) {
    struct scr *s = &S[g_head]; if (!s->lit) return -EIO; gate_down(&paint, 1); int e = 0; if (on && !s->c.s) e = make(&s->c, 64, 64, 256, 1);
    if (!e) { if (on) { memcpy(s->c.va, px, 16384); os_flush_cpu_write_combine_buffer(); } s->con = on; struct NvKmsKapiHeadRequestedConfig *q = ask(s); q->cursorRequestedConfig.flags.surfaceChanged = q->cursorRequestedConfig.flags.dstXYChanged = NV_TRUE; if (!K.applyModeSetConfig(D, Q, &A, NV_TRUE)) { s->con = 0; e = -EIO; } }
    gate_up(&paint); return e;
}
static void n_at(int x, int y) { struct scr *s = &S[g_head]; s->cx = x; s->cy = y; if (!s->con) return; gate_down(&paint, 1); ask(s)->cursorRequestedConfig.flags.dstXYChanged = NV_TRUE; K.applyModeSetConfig(D, Q, &A, NV_TRUE); gate_up(&paint); }
static struct gpu nvg = { .name = "NVIDIA", .maxw = 7680, .maxh = 4320, .mode = n_mode, .want = n_want, .show = n_show, .turn = n_turn, .many = n_many, .modes = n_modes, .cursor = n_cursor, .at = n_at };

static void told(const struct NvKmsKapiEvent *e) { if (e->type == NVKMS_EVENT_TYPE_DPY_CHANGED || e->type == NVKMS_EVENT_TYPE_DYNAMIC_DPY_CONNECTED) kprintf("[nvidia] a monitor came or went. It counts from the next start\n"); }
static void look(NvKmsKapiDisplay d, u32 *used) {
    struct NvKmsKapiStaticDisplayInfo *i = kmz(sizeof *i); struct NvKmsKapiDynamicDisplayParams *y = kmz(sizeof *y); struct NvKmsKapiConnectorInfo c = { 0 }; if (!i || !y || !K.getStaticDisplayInfo(D, d, i)) goto out;
    y->handle = d; if (!K.getDynamicDisplayInfo(D, y) || !y->connected || ns == 4) goto out; K.getConnectorInfo(D, i->connectorHandle, &c);
    u32 can = i->headMask & ~*used & ((1u << R.numHeads) - 1); if (!can) goto out; struct scr *s = &S[ns]; memset(s, 0, sizeof *s); s->dpy = d; s->head = (u32)__builtin_ctz(can); if (!(s->ms = kmz(128 * sizeof *s->ms))) goto out;
    for (u32 k = 0; k < 400 && s->nm < 128; k++) { NvBool ok = NV_FALSE, top = NV_FALSE; int r = K.getDisplayMode(D, d, k, &s->ms[s->nm], &ok, &top); if (r <= 0) break; if (!ok) continue; if (top) s->best = (int)s->nm; s->nm++; }
    if (!s->nm) { kmf(s->ms); goto out; } *used |= 1u << s->head; ns++;
    kprintf("[nvidia] monitor %d on %s, %u modes, likes %ux%u at %u\n", ns, NvKmsConnectorTypeString(c.type), s->nm, s->ms[s->best].timings.hVisible, s->ms[s->best].timings.vVisible, hz(&s->ms[s->best]));
out: kmf(i); kmf(y);
}
#ifdef NVFAKE
#include "../test/nvfake.c"
#endif
int kms_start(void) {
    gate_set(&big, 1); gate_set(&paint, 1); later.fn = all; q_start(&kq, "nvidia-screen"); int drm_newcard(struct gpu *g);
    gate_down(&big, 1); NvBool ok = nvKmsModuleLoad(); gate_up(&big); if (!ok) { kprintf("[nvidia] the screen part didn't start\n"); return -EIO; }
#ifdef NVFAKE
    fake();
#else
    if (!g_have || strstr(g_cmdline, "nvidia=noscreen")) return 0; if (!nvKmsKapiGetFunctionsTableInternal(&K)) return -EIO;
#endif
    Q = kmz(sizeof *Q);
    struct NvKmsKapiAllocateDeviceParams p = { .gpuId = g_card.nv.gpu_id, .eventCallback = told }; if (!Q || !(D = K.allocateDevice(&p))) { kprintf("[nvidia] no way to the monitors\n"); return -EIO; }
    static NvKmsKapiDisplay d[64]; NvU32 n = 0; u32 used = 0;
    if (!K.getDeviceResourcesInfo(D, &R) || !K.getDisplays(D, &n, 0) || !n) { kprintf("[nvidia] it won't say what's plugged in\n"); return -EIO; } n = MIN(n, 64u); if (!K.getDisplays(D, &n, d)) return -EIO;
    if (!K.grabOwnership(D)) { kprintf("[nvidia] somebody else has the screens\n"); return -EIO; }
    K.declareEventInterest(D, 1u << NVKMS_EVENT_TYPE_DPY_CHANGED | 1u << NVKMS_EVENT_TYPE_DYNAMIC_DPY_CONNECTED | 1u << NVKMS_EVENT_TYPE_FLIP_OCCURRED);
    for (u32 i = 0; i < n; i++) look(d[i], &used);
    int e = ns ? drm_newcard(&nvg) : -ENODEV; if (e) { K.releaseOwnership(D); kprintf("[nvidia] keeping the picture the firmware set up (%d)\n", e); } return 0;      // the 3D part works either way
}
