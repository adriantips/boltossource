// Graphics cards. Picture on the screen, at the right size, without tearing. 3D is still the processor's job.
#include "gpu.h"
#include "hw.h"
#include "io.h"
#include "virtio.h"
extern u8 *g_fb; extern u64 g_fbpa; extern u32 g_fbw, g_fbh, g_fbp; extern int g_fbcon, g_fbswap; extern char g_cmdline[];
struct gpu *g_gpu; char g_gpuname[64] = "The picture the firmware set up"; int pci_list(struct pci_dev *o, int n);
static void clear(void) { for (u32 y = 0; y < g_fbh; y++) memset(g_fb + (u64)y * g_fbp, 0, g_fbw * 4ull); }

// ---- the plain VGA that QEMU, Bochs and VirtualBox give you
static u16 di(int i) { outw(0x1CE, (u16)i); return inw(0x1CF); }
static void dw(int i, u32 v) { outw(0x1CE, (u16)i); outw(0x1CF, (u16)v); }
static int bochs_mode(u32 w, u32 h) {
    static u32 vram; if (!vram) vram = (u32)di(10) << 16; if (!vram) vram = 16 << 20;
    if ((u64)w * h * 4 > vram) return -EINVAL;
    dw(4, 0); dw(1, w); dw(2, h); dw(3, 32); dw(6, w); dw(8, 0); dw(9, 0); dw(4, 0x41);
    if (di(1) != w || di(2) != h) return -EIO;
    if ((u64)w * h * 4 > (u64)g_fbp * g_fbh || !g_fb) g_fb = map_mmio(g_fbpa, (u64)w * h * 4, 1);
    g_fbw = w; g_fbh = h; g_fbp = w * 4; g_fbswap = 0; clear(); return 0;
}
// What the monitor says about itself: the first timing it lists is the one it's made for.
static int edid_size(const u8 *d, u32 *w, u32 *h) { if (d[0] || d[1] != 0xFF || d[6] != 0xFF || d[7] || !(d[54] | d[55])) return 0; *w = d[56] | (d[58] & 0xF0u) << 4; *h = d[59] | (d[61] & 0xF0u) << 4; return *w >= 640 && *h >= 480; }
static struct pci_dev bdev;
static int bochs_want(u32 *w, u32 *h) { struct pci_bar b; if (pci_bar(&bdev, 2, &b) || !b.phys) return 0; volatile u8 *m = map_mmio(b.phys, 4096, 0); u8 e[128]; for (int i = 0; i < 128; i++) e[i] = m[i]; return edid_size(e, w, h); }
static struct gpu bochs = { .name = "standard VGA", .maxw = 2560, .maxh = 1600, .mode = bochs_mode, .want = bochs_want };

static u8 **pages(u32 np) { u8 **p = kmalloc(np * 8ull); for (u32 i = 0; i < np; i++) { p[i] = pg_va(alloc_pages(0, A_ZERO)); } return p; }

// ---- virtio-gpu. The card is given a list of pages for every picture and reads them itself.
static struct { struct vdev v; struct virtq c, q; struct dma_buf b, cb; int next; struct { struct gfb own; int cres, cx, cy, shown; } s[4]; } V;
#define VS V.s[g_head]
struct vh { u32 ty, fl; u64 fence; u32 ctx, ring; };
static int vsend(struct virtq *q, struct dma_buf *b, u32 n, u32 back) {
    volatile struct vring_desc *d = q->desc; u32 *r = (u32 *)((u8 *)b->virt + b->size - 1024); r[0] = 0;
    d[0].addr = b->phys; d[0].len = n; d[0].flags = back ? VRING_F_NEXT : 0; d[0].next = 1; d[1].addr = b->phys + b->size - 1024; d[1].len = back; d[1].flags = VRING_F_WRITE; d[1].next = 0; vio_push(q, 0);
    u64 t = now_ns(); while (vio_pop(q, 0) < 0) { cpu_pause(); if (now_ns() - t > 500000000ull) return -ETIMEDOUT; }
    return !back || (r[0] >= 0x1100 && r[0] < 0x1200) ? 0 : -EIO;
}
static u32 *vcmd(struct dma_buf *b, u32 ty) { struct vh *h = b->virt; memset(h, 0, 96); h->ty = ty; return (u32 *)(h + 1); }
static int v_make(struct gfb *f, u32 fmt) {
    int id = V.next++; u32 *p = vcmd(&V.b, 0x101); p[0] = (u32)id; p[1] = fmt; p[2] = f->wpx; p[3] = f->h; if (vsend(&V.c, &V.b, 40, 24)) return -EIO;
    p = vcmd(&V.b, 0x106); p[0] = (u32)id; u32 *e = p + 2, n = 0, need = (u32)(PG_UP((u64)f->wpx * f->h * 4) >> 12); if (need > f->np) return -EINVAL;
    for (u32 i = 0; i < need; i++) { u64 a = V2P_DIRECT(f->pg[i]); if (n && *(u64 *)(e + n * 4 - 4) + e[n * 4 - 2] == a) { e[n * 4 - 2] += 4096; continue; } if (32 + (n + 1) * 16 > V.b.size - 1024) return -E2BIG; *(u64 *)(e + n * 4) = a; e[n * 4 + 2] = 4096; e[n * 4 + 3] = 0; n++; }
    p[1] = n; if (vsend(&V.c, &V.b, 32 + n * 16, 24)) return -EIO; f->res = id; return 0;
}
static void v_forget(struct gfb *f) { if (!f->res) return; for (int i = 0; i < 4; i++) if (V.s[i].shown == f->res) V.s[i].shown = 0; u32 *p = vcmd(&V.b, 0x107); p[0] = (u32)f->res; vsend(&V.c, &V.b, 32, 24); p = vcmd(&V.b, 0x102); p[0] = (u32)f->res; vsend(&V.c, &V.b, 32, 24); f->res = 0; }
static int v_direct(struct gfb *f, u32 w, u32 h, i32 (*r)[4], int n) {
    i32 all[1][4] = { { 0, 0, (i32)w, (i32)h } }; if (!f->res && v_make(f, 2)) return -EIO;
    int swap = VS.shown != f->res; if (swap) { r = all; n = 1; }      // the host has its own copy of each buffer, so a newly shown one gets refreshed whole
    for (int i = 0; i < n; i++) {
        i32 x = MAX(r[i][0], 0), y = MAX(r[i][1], 0), a = MIN(r[i][2], (i32)w) - x, b = MIN(r[i][3], (i32)h) - y; if (a <= 0 || b <= 0) continue;
        u32 *p = vcmd(&V.b, 0x105); p[0] = (u32)x; p[1] = (u32)y; p[2] = (u32)a; p[3] = (u32)b; *(u64 *)(p + 4) = ((u64)y * f->wpx + (u64)x) * 4; p[6] = (u32)f->res; if (vsend(&V.c, &V.b, 56, 24)) return -EIO;
        if (swap) { p = vcmd(&V.b, 0x103); p[2] = w; p[3] = h; p[4] = (u32)g_head; p[5] = (u32)f->res; if (vsend(&V.c, &V.b, 48, 24)) return -EIO; VS.shown = f->res; swap = 0; }
        p = vcmd(&V.b, 0x104); p[0] = (u32)x; p[1] = (u32)y; p[2] = (u32)a; p[3] = (u32)b; p[4] = (u32)f->res; if (vsend(&V.c, &V.b, 48, 24)) return -EIO;
    }
    return 0;
}
static void v_show(int x, int y, int w, int h) { if (!VS.own.pg) return; i32 r[1][4] = { { x, y, x + w, y + h } }; v_direct(&VS.own, VS.own.wpx, VS.own.h, r, 1); }
static int v_mode(u32 w, u32 h) {
    u32 np = (u32)(PG_UP((u64)w * h * 4) >> 12); struct gfb old = VS.own; struct pic *o = &g_pic[g_head]; u8 *at;
    VS.own = (struct gfb){ 0, w, h, np, pages(np) }; at = map_pages(VS.own.pg, np, 0); if (g_head) { *o->fb = at; *o->w = w; *o->h = h; *o->p = w * 4; *o->swap = 0; } else { g_fb = at; g_fbw = w; g_fbh = h; g_fbp = w * 4; g_fbswap = 0; }
    v_show(0, 0, (int)w, (int)h);
    v_forget(&old); for (u32 i = 0; i < old.np; i++) pg_put(va_pg(old.pg[i])); kfree(old.pg); return VS.shown == VS.own.res && VS.shown ? 0 : -EIO;
}
static int v_cursor(const u32 *px, int on) {
    static struct gfb c; static struct dma_buf m; static u8 *pg[4];
    if (!c.pg) { if (dma_alloc(16384, &m)) return -ENOMEM; for (int i = 0; i < 4; i++) pg[i] = (u8 *)pg_va(pa_pg(m.phys)) + i * 4096; c = (struct gfb){ 0, 64, 64, 4, pg }; if (v_make(&c, 1)) { c.pg = 0; return -EIO; } }
    if (on) { memcpy(m.virt, px, 16384); u32 *p = vcmd(&V.b, 0x105); p[2] = p[3] = 64; p[6] = (u32)c.res; if (vsend(&V.c, &V.b, 56, 24)) return -EIO; }
    u32 *p = vcmd(&V.cb, 0x300); p[0] = (u32)g_head; p[1] = (u32)VS.cx; p[2] = (u32)VS.cy; p[4] = on ? (u32)c.res : 0; VS.cres = on ? c.res : 0; return vsend(&V.q, &V.cb, 56, 0);
}
static void v_at(int x, int y) { VS.cx = x; VS.cy = y; u32 *p = vcmd(&V.cb, 0x301); p[0] = (u32)g_head; p[1] = (u32)x; p[2] = (u32)y; p[4] = (u32)VS.cres; vsend(&V.q, &V.cb, 56, 0); }
static int v_want(u32 *w, u32 *h) { vcmd(&V.b, 0x100); if (vsend(&V.c, &V.b, 24, 408)) return 0; u32 *r = (u32 *)((u8 *)V.b.virt + V.b.size - 1024) + 6 + g_head * 6; if (!r[4]) return 0; *w = r[2]; *h = r[3]; return *w >= 640 && *h >= 480; }
static int v_many(void) { return V.v.devcfg ? (int)*(volatile u32 *)(V.v.devcfg + 8) : 1; }
static struct gpu virt = { .many = v_many, .name = "virtio-gpu", .maxw = 5120, .maxh = 2880, .mode = v_mode, .want = v_want, .show = v_show, .direct = v_direct, .forget = v_forget, .cursor = v_cursor, .at = v_at };
static int v_open(struct pci_dev *p) {
    if (vio_open(p, &V.v, 1ull << 32) < 0 || vio_queue(&V.v, 0, 64, &V.c) < 0 || vio_queue(&V.v, 1, 16, &V.q) < 0 || dma_alloc(262144, &V.b) || dma_alloc(4096, &V.cb)) return -EIO;
    vio_ready(&V.v); V.next = 1; vcmd(&V.b, 0x100); if (vsend(&V.c, &V.b, 24, 408)) return -EIO;
    u32 *r = (u32 *)((u8 *)V.b.virt + V.b.size - 1024) + 6; if (!g_fb) { u32 w = r[2], h = r[3]; if (!r[4] || w < 640 || h < 480 || w > 5120) { w = 1280; h = 800; } return v_mode(w & ~7u, h); }
    return 0;
}

// ---- VMware's
static u16 sp; static volatile u32 *sf; static u32 scap;
static u32 sr(u32 i) { outl(sp, i); return inl((u16)(sp + 1)); }
static void sw(u32 i, u32 v) { outl(sp, i); outl((u16)(sp + 1), v); }
static void s_put(const u32 *v, u32 n) {
    for (u32 i = 0; i < n; i++) { u32 at = sf[2], nx = at + 4 == sf[1] ? sf[0] : at + 4; if (nx == sf[3]) { sw(21, 1); for (int k = 0; k < 1000000 && sr(22); k++) cpu_pause(); if (nx == sf[3]) return; } sf[at / 4] = v[i]; __atomic_thread_fence(__ATOMIC_SEQ_CST); sf[2] = nx; }
}
static void s_show(int x, int y, int w, int h) { u32 c[5] = { 1, (u32)x, (u32)y, (u32)w, (u32)h }; s_put(c, 5); }
static int s_mode(u32 w, u32 h) {
    sw(2, w); sw(3, h); sw(7, 32); sw(1, 1); u32 p = sr(12); if (sr(2) != w || sr(3) != h || p < w * 4) return -EIO;
    sf[0] = 1172; sf[1] = MIN(sr(19), 262144u); sf[2] = sf[3] = 1172; sw(20, 1);
    g_fbpa = (u64)sr(13) + sr(14); g_fb = map_mmio(g_fbpa, (u64)p * h, 1); g_fbw = w; g_fbh = h; g_fbp = p; g_fbswap = 0; clear(); s_show(0, 0, (int)w, (int)h); return 0;
}
static int s_cursor(const u32 *px, int on) { if (on) { u32 c[6] = { 22, 0, 0, 0, 64, 64 }; s_put(c, 6); s_put(px, 4096); } sw(24, 0); sw(27, (u32)on); return 0; }
static void s_at(int x, int y) { sw(24, 0); sw(25, (u32)MAX(x, 0)); sw(26, (u32)MAX(y, 0)); sw(27, 1); }
static struct gpu vmw = { .name = "VMware SVGA", .mode = s_mode, .show = s_show };
static int s_open(struct pci_dev *p) {
    struct pci_bar a, f; if (pci_bar(p, 0, &a) || pci_bar(p, 2, &f)) return -EIO; pci_write16(p, 4, pci_read16(p, 4) | 7); sp = (u16)(pci_read32(p, 0x10) & ~3u);
    sw(0, 0x90000002); if (sr(0) != 0x90000002) return -EIO; scap = sr(17); u64 fp = pci_read32(p, 0x18) & ~15u; sf = map_mmio(fp, MIN(sr(19), 262144u), 0); vmw.maxw = MIN(sr(4), 3840u); vmw.maxh = MIN(sr(5), 2160u);
    if (scap & 0x200) { vmw.cursor = s_cursor; vmw.at = s_at; } return 0;
}

// ---- Intel, 9th generation graphics and later (Skylake on). The firmware already lit the panel, so none of the scary parts are touched: we only give the
// main plane a second picture and swap the two between refreshes. Written from Intel's public manuals and never run on the real thing, hence only with gpu=intel.
static struct { volatile u8 *r; u32 pl, home, ga[2]; u8 *va[2]; int back, bad; i32 d[2][4]; } N;
static u32 nr(u32 o) { return *(volatile u32 *)(N.r + o); }
static void nw(u32 o, u32 v) { *(volatile u32 *)(N.r + o) = v; }
static void n_grow(i32 *d, i32 *r) { if (d[0] >= d[2]) { memcpy(d, r, 16); return; } d[0] = MIN(d[0], r[0]); d[1] = MIN(d[1], r[1]); d[2] = MAX(d[2], r[2]); d[3] = MAX(d[3], r[3]); }
static void n_show(int x, int y, int w, int h) { i32 r[4] = { x, y, x + w, y + h }; n_grow(N.d[N.back ^ 1], r); }
static void n_turn(void) {
    if (N.bad) return; int b = N.back; nw(N.pl + 0x1C, N.ga[b]); u64 t = now_ns(); while ((nr(N.pl + 0x2C) & ~4095u) != N.ga[b]) { cpu_pause(); if (now_ns() - t > 100000000ull) { nw(N.pl + 0x1C, N.home); g_fb = map_mmio(g_fbpa, (u64)g_fbp * g_fbh, 1); N.bad = 1; g_gpu = 0; kprintf("[gpu] the Intel display didn't answer, back to the firmware's picture\n"); return; } }
    // The other one is ours to draw on now, once it has caught up.
    N.back = b ^= 1; i32 *d = N.d[b]; for (i32 y = d[1]; y < d[3]; y++) memcpy(N.va[b] + (u64)y * g_fbp + d[0] * 4, N.va[b ^ 1] + (u64)y * g_fbp + d[0] * 4, (u64)(d[2] - d[0]) * 4); d[0] = d[2] = 0; g_fb = N.va[b];
}
static struct gpu intel = { .name = "Intel display", .show = n_show, .turn = n_turn };
static int n_open(struct pci_dev *p) {
    if (!strstr(g_cmdline, "gpu=intel")) return -ENODEV; u64 ba = (pci_read32(p, 0x10) & ~15u) | (u64)pci_read32(p, 0x14) << 32; if (!ba || !g_fb) return -EIO; N.r = map_mmio(ba, 16 << 20, 0);
    for (u32 i = 0; i < 4 && !N.pl; i++) if (nr(0x70008 + i * 0x1000) >> 31 && nr(0x70180 + i * 0x1000) >> 31) N.pl = 0x70180 + i * 0x1000; if (!N.pl) return -ENODEV;
    u32 c = nr(N.pl), sz = nr(N.pl + 0x10); if ((c >> 10 & 7) || (sz & 0x1FFF) + 1 != g_fbw || (sz >> 16 & 0x1FFF) + 1 != g_fbh || (nr(N.pl + 8) & 0x7FF) * 64 != g_fbp || nr(N.pl + 0x24)) return -EINVAL;      // not the simple picture we expected
    N.home = nr(N.pl + 0x1C) & ~4095u; volatile u64 *pt = (volatile u64 *)(N.r + (8 << 20)); u32 np = (u32)(PG_UP((u64)g_fbp * g_fbh) >> 12); u64 fl = pt[N.home >> 12] & 0xFFF;
    for (int k = 0; k < 2; k++) { u8 **pg = pages(np); N.ga[k] = 0x40000000u + (u32)k * 0x4000000u; for (u32 i = 0; i < np; i++) { for (u32 a = 0; a < 4096; a += 64) __asm__ volatile("clflush %0" : "+m"(*((volatile u8 *)pg[i] + a))); pt[(N.ga[k] >> 12) + i] = V2P_DIRECT(pg[i]) | fl | 1; } N.va[k] = map_pages(pg, np, 1); }
    (void)pt[(N.ga[1] >> 12) + np - 1]; nw(0x101008, 1); for (int k = 0; k < 2; k++) memcpy(N.va[k], g_fb, (u64)g_fbp * g_fbh); g_fb = N.va[0]; return 0;
}

void gpu_text(void) { if (g_gpu && g_gpu->show) { g_gpu->show(0, 0, (int)g_fbw, (int)g_fbh); if (g_gpu->turn) g_gpu->turn(); } }      // the text console drew something
void gpu_init(void) {
    struct pci_dev d[64]; int n = pci_list(d, 64); if (strstr(g_cmdline, "gpu=none")) return;
    for (int i = 0; i < n && !g_gpu; i++) {
        struct pci_dev *p = &d[i]; if (p->class != 3 && !(p->vendor == 0x1AF4 && p->device == 0x1050)) continue;
        struct gpu *g = 0; u32 id = (u32)p->vendor << 16 | p->device; if (id == 0x12341111 || id == 0x80EEBEEF) { if (g_fb && (di(0) & 0xFFF0) == 0xB0C0) { g = &bochs; bdev = *p; } } else if (id == 0x1AF41050) { if (!v_open(p)) g = &virt; } else if (id == 0x15AD0405) { if (!s_open(p)) g = &vmw; } else if (p->vendor == 0x8086) { if (!n_open(p)) g = &intel; }
        const char *who = p->vendor == 0x8086 ? "Intel" : p->vendor == 0x1002 ? "AMD" : p->vendor == 0x10DE ? "NVIDIA" : "graphics"; if (g) kprintf("[gpu] %s\n", g->name); else kprintf("[gpu] %s %04x:%04x, using the picture the firmware set up\n", who, p->vendor, p->device); g_gpu = g; if (g) snprintf(g_gpuname, 64, "%s, our own driver", g->name); else snprintf(g_gpuname, 64, "%s %04x:%04x, no driver yet", who, p->vendor, p->device);
    }
}
