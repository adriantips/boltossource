// A pretend NVIDIA card with two monitors, for the emulator. Only built with NVFAKE=1, never shipped. What the first monitor shows ends up in the emulator's picture.
static struct { u8 *fb; u32 w, h, p; } fk; struct NvKmsKapiMemory { u64 pa, n; int o; }; struct NvKmsKapiSurface { struct NvKmsKapiMemory *m; u32 w, h, p; };
static struct { struct NvKmsKapiSurface *s, *c; int x, y, flips, on; u64 busy; } fh[2]; static struct NvKmsKapiDevice *const FD = (void *)8; static int flive;
static const u16 fmodes[2][5][3] = { { { 1920, 1080, 144 }, { 1920, 1080, 60 }, { 1680, 1050, 60 }, { 1280, 720, 60 }, { 1366, 768, 60 } }, { { 1280, 1024, 60 }, { 1024, 768, 75 }, { 1024, 768, 60 }, { 800, 600, 60 } } };
static struct NvKmsKapiDevice *f_dev(const struct NvKmsKapiAllocateDeviceParams *p) { (void)p; return FD; }
static NvBool f_yes(struct NvKmsKapiDevice *d) { return d == FD; }
static void f_nop(struct NvKmsKapiDevice *d) { (void)d; }
static NvBool f_int(const struct NvKmsKapiDevice *d, const NvU32 m) { (void)m; return d == FD; }
static NvBool f_res(struct NvKmsKapiDevice *d, struct NvKmsKapiDeviceResourcesInfo *r) { (void)d; memset(r, 0, sizeof *r); r->numHeads = 4; r->caps.pitchAlignment = 256; return NV_TRUE; }
static NvBool f_dis(struct NvKmsKapiDevice *d, NvU32 *n, NvKmsKapiDisplay *h) { (void)d; if (h) for (u32 i = 0; i < *n; i++) h[i] = 1u << i; *n = 3; return NV_TRUE; }
static NvBool f_con(struct NvKmsKapiDevice *d, NvKmsKapiConnector c, struct NvKmsKapiConnectorInfo *i) { (void)d; i->type = c & 1 ? NVKMS_CONNECTOR_TYPE_HDMI : NVKMS_CONNECTOR_TYPE_DP; return NV_TRUE; }
static NvBool f_sta(struct NvKmsKapiDevice *d, NvKmsKapiDisplay y, struct NvKmsKapiStaticDisplayInfo *i) { (void)d; i->handle = y; i->connectorHandle = y >> 1; i->headMask = 15; return NV_TRUE; }
static NvBool f_dyn(struct NvKmsKapiDevice *d, struct NvKmsKapiDynamicDisplayParams *p) { (void)d; p->connected = p->handle != 2; return NV_TRUE; }      // the one in the middle isn't plugged in
static int f_mod(struct NvKmsKapiDevice *d, NvKmsKapiDisplay y, NvU32 i, struct NvKmsKapiDisplayMode *m, NvBool *ok, NvBool *top) { (void)d; int k = y == 4; if (i > 4 || !fmodes[k][i][0]) return 0; memset(m, 0, sizeof *m); m->timings.hVisible = fmodes[k][i][0]; m->timings.vVisible = fmodes[k][i][1]; m->timings.refreshRate = fmodes[k][i][2] * 1000u - 60; *ok = NV_TRUE; *top = i == 0; return 1; }
// The card's memory comes in one piece, ours in 4 MB blocks. So take a lot of blocks, keep some that are neighbours, and give the rest back.
#define BLK (4ull << 20)
static u64 row(u64 n) {
    static u64 b[96]; int k = 0, w = (int)((n + BLK - 1) / BLK); u64 f = irq_save(), r = 0; while (k < 96) { struct page *p = alloc_pages(10, A_ZERO); if (!p) break; u64 a = pg_pa(p); int i = k++; while (i && b[i - 1] > a) b[i] = b[i - 1], i--; b[i] = a; }
    for (int i = 0; i + w <= k && !r; i++) if (b[i + w - 1] == b[i] + (u64)(w - 1) * BLK) r = b[i];
    for (int i = 0; i < k; i++) if (!r || b[i] < r || b[i] >= r + (u64)w * BLK) free_pages(pa_pg(b[i]), 10); irq_restore(f); return r;
}
static struct NvKmsKapiMemory *f_mem(struct NvKmsKapiDevice *d, enum NvKmsSurfaceMemoryLayout l, enum NvKmsKapiAllocationType t, NvU64 n, NvU8 *c) { (void)d; (void)l; (void)t; (void)c; struct NvKmsKapiMemory *m = kmz(sizeof *m); m->n = n; if (!(m->pa = row(n))) { kmf(m); return 0; } flive++; return m; }
static void f_fre(struct NvKmsKapiDevice *d, struct NvKmsKapiMemory *m) { (void)d; u64 f = irq_save(); if (m->n <= BLK) free_pages(pa_pg(m->pa), 10); else for (u64 o = 0; o < m->n; o += BLK) free_pages(pa_pg(m->pa + o), 10); irq_restore(f); kmf(m); flive--; }
static NvBool f_map(const struct NvKmsKapiDevice *d, const struct NvKmsKapiMemory *m, NvKmsKapiMappingType t, void **o) { (void)d; (void)t; *o = (void *)m->pa; return NV_TRUE; }
static void f_unm(const struct NvKmsKapiDevice *d, const struct NvKmsKapiMemory *m, NvKmsKapiMappingType t, const void *a) { (void)d; (void)t; if ((u64)a != m->pa) panic("fake card: unmapped something else"); }
static struct NvKmsKapiSurface *f_sur(struct NvKmsKapiDevice *d, struct NvKmsKapiCreateSurfaceParams *p) { (void)d; struct NvKmsKapiSurface *s = kmz(sizeof *s); *s = (struct NvKmsKapiSurface){ p->planes[0].memory, p->width, p->height, p->planes[0].pitch }; if (p->planes[0].pitch & 63 || (u64)s->p * s->h > PG_UP(s->m->n)) panic("fake card: bad surface"); flive++; return s; }
static void f_des(struct NvKmsKapiDevice *d, struct NvKmsKapiSurface *s) { (void)d; for (int i = 0; i < 2; i++) if (fh[i].s == s) panic("fake card: freed what's on screen"); kmf(s); flive--; }
static NvBool f_pen(const struct NvKmsKapiDevice *d, const NvU32 h, const NvU32 l, NvBool *p) { (void)d; (void)l; *p = now_ns() < fh[h].busy; return NV_TRUE; }
static NvBool f_set(struct NvKmsKapiDevice *d, const struct NvKmsKapiRequestedModeSetConfig *q, struct NvKmsKapiModeSetReplyConfig *r, const NvBool go) {
    (void)d; (void)r; if (!may_nap()) panic("fake card: asked from the wrong place");
    for (u32 h = 0; h < 2; h++) if (q->headsMask >> h & 1) {
        const struct NvKmsKapiHeadRequestedConfig *c = &q->headRequestedConfig[h]; const struct NvKmsKapiLayerRequestedConfig *l = &c->layerRequestedConfig[0]; int mode = c->flags.modeChanged;
        if (mode || l->flags.surfaceChanged) { struct NvKmsKapiSurface *s = l->config.surface; if (!s || l->config.srcWidth != s->w || c->modeSetConfig.mode.timings.hVisible != s->w || c->modeSetConfig.mode.timings.vVisible != s->h || c->modeSetConfig.displays[0] != (h ? 4u : 1u)) panic("fake card: that picture doesn't fit"); if (!go) return NV_TRUE; if (!mode && now_ns() < fh[h].busy) panic("fake card: swapped too soon"); fh[h].s = s; fh[h].flips++; fh[h].busy = (now_ns() / 16666667 + 1) * 16666667; }
        if (c->cursorRequestedConfig.flags.surfaceChanged || mode) fh[h].c = c->cursorRequestedConfig.surface;
        if (c->cursorRequestedConfig.flags.dstXYChanged || mode) { fh[h].x = c->cursorRequestedConfig.dstX; fh[h].y = c->cursorRequestedConfig.dstY; }
        struct NvKmsKapiSurface *s = fh[h].s, *k = fh[h].c; if (h || !s) continue; const u8 *v = P2V(s->m->pa);
        for (u32 y = 0; y < fk.h; y++) { u32 *o = (u32 *)(fk.fb + (u64)y * fk.p); if (y < s->h) memcpy(o, v + (u64)y * s->p, MIN(s->w, fk.w) * 4ull); if (s->w < fk.w || y >= s->h) memset(o + (y < s->h ? s->w : 0), 0, (fk.w - (y < s->h ? s->w : 0)) * 4ull); }
        if (k) for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { u32 px = ((u32 *)P2V(k->m->pa))[y * 64 + x]; int X = fh[h].x + x, Y = fh[h].y + y; if (px >> 24 > 127 && X >= 0 && Y >= 0 && X < (int)fk.w && Y < (int)fk.h) ((u32 *)(fk.fb + (u64)Y * fk.p))[X] = px; }
    }
    static u64 told; if (now_ns() - told > 5000000000ull) { told = now_ns(); kprintf("[fake] flips %d and %d, %d things alive\n", fh[0].flips, fh[1].flips, flive); } return NV_TRUE;
}
static void fake(void) {
    extern u8 *g_fb; extern u32 g_fbw, g_fbh, g_fbp; fk.fb = g_fb; fk.w = g_fbw; fk.h = g_fbh; fk.p = g_fbp;
    K = (struct NvKmsKapiFunctionsTable){ .allocateDevice = f_dev, .grabOwnership = f_yes, .releaseOwnership = f_nop, .declareEventInterest = f_int, .getDeviceResourcesInfo = f_res, .getDisplays = f_dis, .getConnectorInfo = f_con, .getStaticDisplayInfo = f_sta, .getDynamicDisplayInfo = f_dyn, .getDisplayMode = f_mod,
        .allocateVideoMemory = f_mem, .freeMemory = f_fre, .mapMemory = f_map, .unmapMemory = f_unm, .createSurface = f_sur, .destroySurface = f_des, .getFlipPendingStatus = f_pen, .applyModeSetConfig = f_set };
}
