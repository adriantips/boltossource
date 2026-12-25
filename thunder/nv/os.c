// What NVIDIA's core stands on: memory, locks, clocks, threads, interrupts. Their side is in build/nv/src and stays as it came.
#include "ours.h"
#include "mod.h"
#include <stdarg.h>

NvU32 os_page_size = 4096; NvU64 os_page_mask = ~4095ull; NvU8 os_page_shift = 12;
NvBool os_cc_enabled, os_cc_sev_snp_enabled, os_cc_snp_vtom_enabled, os_cc_tdx_enabled, os_dma_buf_enabled, os_imex_channel_is_supported; nv_cap_t *nvidia_caps_root;
static volatile int inirq[MAXCPU]; static struct os_work_queue g_q;

// ---- memory. Our allocator wants interrupts off, theirs calls from anywhere
void *km(u64 n) { u64 f = irq_save(); void *p = n > 32768 ? big_alloc(n) : kmalloc(n); irq_restore(f); return p; }
void *kmz(u64 n) { void *p = km(n); if (p) memset(p, 0, n); return p; }
void kmf(void *p) { u64 f = irq_save(); if (kv_has(p)) big_free(p); else kfree(p); irq_restore(f); }
NV_STATUS os_alloc_mem(void **p, NvU64 n) { *p = km(n); return *p ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_mem(void *p) { kmf(p); }
void *os_mem_copy(void *d, const void *s, NvU32 n) { return memcpy(d, s, n); }
void *os_mem_set(void *d, NvU8 c, NvU32 n) { return memset(d, c, n); }
NvS32 os_mem_cmp(const NvU8 *a, const NvU8 *b, NvU32 n) { return memcmp(a, b, n); }
NV_STATUS os_memcpy_from_user(void *d, const void *s, NvU32 n) { return copy_in(d, (u64)s, n) ? NV_ERR_INVALID_ADDRESS : NV_OK; }
NV_STATUS os_memcpy_to_user(void *d, const void *s, NvU32 n) { return copy_out((u64)d, s, n) ? NV_ERR_INVALID_ADDRESS : NV_OK; }

// ---- words
char *os_string_copy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)); return r; }
NvU32 os_string_length(const char *s) { return (NvU32)strlen(s); }
NvS32 os_string_compare(const char *a, const char *b) { return strcmp(a, b); }
NvU32 os_strtoul(const char *s, char **e, NvU32 base) {
    u64 v = 0; if (s[0] == '0' && (s[1] | 32) == 'x' && (!base || base == 16)) { s += 2; base = 16; } if (!base) base = 10;
    for (;; s++) { u32 c = (u8)*s, d = c - '0' < 10u ? c - '0' : (c | 32) - 'a' < 26u ? (c | 32) - 'a' + 10 : 99; if (d >= base) break; v = v * base + d; }
    if (e) *e = (char *)s; return (NvU32)v;
}
NvS32 os_vsnprintf(char *b, NvU32 n, const char *f, va_list a) { return vsnprintf(b, n, f, a); }
NvS32 os_snprintf(char *b, NvU32 n, const char *f, ...) { va_list a; va_start(a, f); int r = vsnprintf(b, n, f, a); va_end(a); return r; }
void out_string(const char *s) { kprintf("%s", s); }
static u32 talk = NV_DBG_ERRORS;
static void say(const char *f, va_list a) { char b[400]; vsnprintf(b, sizeof b, f, a); kprintf("%s", b); }
int nv_printf(NvU32 lvl, const char *f, ...) { if (lvl < talk) return 0; va_list a; va_start(a, f); say(f, a); va_end(a); return 0; }
void os_log_error(const char *f, va_list a) { say(f, a); }
NV_STATUS nv_log_error(nv_state_t *nv, NvU32 no, const char *f, va_list a) { (void)nv; kprintf("NVRM: Xid %u: ", no); say(f, a); kprintf("\n"); return NV_OK; }
void os_dbg_init(void) { if (strstr(g_cmdline, "nvtalk")) talk = NV_DBG_INFO; }
void os_dbg_breakpoint(void) {}
void os_dbg_set_level(NvU32 l) { talk = l; }
void os_dump_stack(void) { void backtrace(u64); backtrace((u64)__builtin_frame_address(0)); }
void os_bug_check(NvU32 c, const char *s) { kprintf("NVRM: bug check %x: %s\n", c, s); }

// ---- time
NV_STATUS os_get_current_time(NvU32 *s, NvU32 *us) { u64 t = wall_ns(); *s = (NvU32)(t / 1000000000); *us = (NvU32)(t % 1000000000 / 1000); return NV_OK; }
NvU64 os_get_current_tick(void) { return now_ns(); }
NvU64 os_get_current_tick_hr(void) { return now_ns(); }
NvU64 os_get_tick_resolution(void) { return 1000; }
int may_nap(void) { u64 f; __asm__ volatile("pushfq; pop %0" : "=r"(f)); return (f & 0x200) && !inirq[cpu()->id]; }
static void spin_us(u64 us) { u64 e = now_ns() + us * 1000; while (now_ns() < e) { u64 f = irq_save(); flush_poll(cpu()); irq_restore(f); cpu_pause(); } }
void nap_us(u64 us) { if (us < 100 || !may_nap()) { spin_us(us); return; } u64 f = irq_save(); sleep_for(us * 1000); irq_restore(f); }
NV_STATUS os_delay(NvU32 ms) { nap_us(ms * 1000ull); return NV_OK; }
NV_STATUS os_delay_us(NvU32 us) { nap_us(us); return NV_OK; }
NvU64 os_get_cpu_frequency(void) { static u64 hz; if (!hz) { u64 t = now_ns(), c = rdtsc(); while (now_ns() - t < 1000000) cpu_pause(); hz = (rdtsc() - c) * 1000; } return hz; }
NV_STATUS os_schedule(void) { if (!may_nap()) return NV_ERR_ILLEGAL_ACTION; u64 f = irq_save(); sched_yield_now(); irq_restore(f); return NV_OK; }

// ---- who's calling
static struct proc *me(void) { return cur ? cur->p : 0; }
NvU32 os_get_current_process(void) { return me() ? (NvU32)me()->pid : 0; }
void os_get_current_process_name(char *b, NvU32 n) { strlcpy(b, me() ? me()->comm : cur->comm, n); }
NV_STATUS os_get_current_thread(NvU64 *t) { *t = inirq[cpu()->id] ? 0 : (NvU64)cur->tid; return NV_OK; }
NvBool os_is_administrator(void) { return !me() || ns_cap(21); }
NvBool os_allow_priority_override(void) { return !me() || ns_cap(23); }
NV_STATUS os_get_euid(NvU32 *u) { *u = me() ? me()->euid : 0; return NV_OK; }
void *os_get_pid_info(void) { return (void *)(u64)(os_get_current_process() | 1ull << 32); }
void os_put_pid_info(void *p) { (void)p; }
NV_STATUS os_find_ns_pid(void *p, NvU32 *o) { *o = (NvU32)(u64)p; return p ? NV_OK : NV_ERR_OBJECT_NOT_FOUND; }
NvU32 os_get_cpu_count(void) { return (NvU32)g_ncpu; }
NvU32 os_get_cpu_number(void) { return (NvU32)cpu()->id; }
NvBool os_is_isr(void) { return inirq[cpu()->id] != 0; }
NvU64 os_get_max_user_va(void) { return USER_TOP + 1; }
NV_STATUS os_get_version_info(os_version_info *v) { memset(v, 0, sizeof *v); v->os_major_version = 6; v->os_minor_version = 12; v->os_build_version_str = "ThunderOS"; v->os_build_date_plus_str = ""; return NV_OK; }

// ---- locks. Theirs are taken from interrupts too, so the small ones switch those off
NV_STATUS os_alloc_spinlock(void **l) { *l = kmz(sizeof(lk_t)); return *l ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_spinlock(void *l) { kmf(l); }
NvU64 os_acquire_spinlock(void *l) { u64 f = irq_save(); lk(l); return f; }
void os_release_spinlock(void *l, NvU64 f) { ulk(l); irq_restore(f); }

// n: how many may come in. w: a writer has it (n counts readers then).
void gate_set(struct gate *g, int n) { memset(g, 0, sizeof *g); g->n = n; }
static void gate_wait(struct gate *g, int wr) {      // called with g->l, comes back without
    struct nap w = { 0, cur, wr, 0 }, **e = &g->q; while (*e) e = &(*e)->next; *e = &w;
    while (!w.up) { __atomic_store_n(&cur->state, T_HARD, __ATOMIC_SEQ_CST); ulk(&g->l); sched(); lk(&g->l); }
    ulk(&g->l);
}
static void gate_let(struct gate *g) { struct nap *w = g->q; g->q = w->next; struct task *t = w->t; __atomic_store_n(&w->up, 1, __ATOMIC_RELEASE); sched_wake(t); }
int gate_down(struct gate *g, int hard) {
    int nap = may_nap(); u64 f = irq_save(); lk(&g->l);
    if (g->n > 0 && !g->q) { g->n--; ulk(&g->l); irq_restore(f); return 1; }
    if (!hard || (hard == 1 && !nap)) { ulk(&g->l); irq_restore(f); return 0; }      // 2: a thread of ours, which knows it may
    gate_wait(g, 0); irq_restore(f); return 1;
}
void gate_up(struct gate *g) { u64 f = irq_save(); lk(&g->l); if (g->q) gate_let(g); else g->n++; ulk(&g->l); irq_restore(f); }

NV_STATUS os_alloc_mutex(void **m) { struct gate *g = kmz(sizeof *g); if (!g) return NV_ERR_NO_MEMORY; g->n = 1; *m = g; return NV_OK; }
void os_free_mutex(void *m) { kmf(m); }
NV_STATUS os_acquire_mutex(void *m) { return gate_down(m, 1) ? NV_OK : NV_ERR_INVALID_REQUEST; }
NV_STATUS os_cond_acquire_mutex(void *m) { return !may_nap() ? NV_ERR_INVALID_REQUEST : gate_down(m, 0) ? NV_OK : NV_ERR_TIMEOUT_RETRY; }
void os_release_mutex(void *m) { gate_up(m); }
void *os_alloc_semaphore(NvU32 n) { struct gate *g = kmz(sizeof *g); if (g) g->n = (int)n; return g; }
void os_free_semaphore(void *s) { kmf(s); }
NV_STATUS os_acquire_semaphore(void *s) { return gate_down(s, 1) ? NV_OK : NV_ERR_INVALID_REQUEST; }
NV_STATUS os_cond_acquire_semaphore(void *s) { return gate_down(s, 0) ? NV_OK : NV_ERR_TIMEOUT_RETRY; }
NV_STATUS os_release_semaphore(void *s) { gate_up(s); return NV_OK; }
NvBool os_semaphore_may_sleep(void) { return may_nap(); }

void *os_alloc_rwlock(void) { return kmz(sizeof(struct gate)); }
void os_free_rwlock(void *l) { kmf(l); }
static NV_STATUS rw_in(struct gate *g, int wr, int hard) {
    int nap = may_nap(); u64 f = irq_save(); lk(&g->l); NV_STATUS r = NV_OK;
    if (!g->q && !g->w && (!wr || !g->n)) { if (wr) g->w = 1; else g->n++; ulk(&g->l); }
    else if (hard && nap) gate_wait(g, wr);
    else { ulk(&g->l); r = hard ? NV_ERR_INVALID_REQUEST : NV_ERR_TIMEOUT_RETRY; }
    irq_restore(f); return r;
}
static void rw_out(struct gate *g, int wr) {
    u64 f = irq_save(); lk(&g->l); if (wr) g->w = 0; else g->n--;
    if (!g->w && !g->n && g->q && g->q->wr) { g->w = 1; gate_let(g); }
    else if (!g->w) while (g->q && !g->q->wr) { g->n++; gate_let(g); }
    ulk(&g->l); irq_restore(f);
}
NV_STATUS os_acquire_rwlock_read(void *l) { return rw_in(l, 0, 1); }
NV_STATUS os_acquire_rwlock_write(void *l) { return rw_in(l, 1, 1); }
NV_STATUS os_cond_acquire_rwlock_read(void *l) { return rw_in(l, 0, 0); }
NV_STATUS os_cond_acquire_rwlock_write(void *l) { return rw_in(l, 1, 0); }
void os_release_rwlock_read(void *l) { rw_out(l, 0); }
void os_release_rwlock_write(void *l) { rw_out(l, 1); }

struct os_wait_queue { struct gate g; };       // opens once, for everybody
NV_STATUS os_alloc_wait_queue(os_wait_queue **q) { *q = kmz(sizeof **q); return *q ? NV_OK : NV_ERR_NO_MEMORY; }
void os_free_wait_queue(os_wait_queue *q) { kmf(q); }
void os_wait_uninterruptible(os_wait_queue *q) { if (gate_down(&q->g, 1)) gate_up(&q->g); }
void os_wait_interruptible(os_wait_queue *q) { os_wait_uninterruptible(q); }
void os_wake_up(os_wait_queue *q) { gate_up(&q->g); }

// ---- work for later
void q_push(struct os_work_queue *q, struct job *j) { j->next = 0; u64 f = irq_save(); lk(&q->l); if (q->h) q->t->next = j; else q->h = j; q->t = j; ulk(&q->l); irq_restore(f); gate_up(&q->g); }
static void q_run(void *a) {
    struct os_work_queue *q = a; IO_OPEN();
    for (;;) { gate_down(&q->g, 2); u64 f = irq_save(); lk(&q->l); struct job *j = q->h; if (j) q->h = j->next; ulk(&q->l); irq_restore(f); if (j) j->fn(j->a); }
}
void q_start(struct os_work_queue *q, const char *name) { task_new_kernel(q_run, q, name); }
struct rmjob { struct job j; void *data; };
static void rm_later(void *a) { struct rmjob *j = a; rm_execute_work_item(0, j->data); kmf(j); }
NV_STATUS os_queue_work_item(struct os_work_queue *q, void *d) { struct rmjob *j = kmz(sizeof *j); if (!j) return NV_ERR_NO_MEMORY; j->data = d; j->j.fn = rm_later; j->j.a = j; q_push(q ? q : &g_q, &j->j); return NV_OK; }
static void ding(void *a) { gate_up(a); }
NV_STATUS os_flush_work_queue(struct os_work_queue *q) { if (!may_nap()) return NV_ERR_ILLEGAL_ACTION; struct gate g; gate_set(&g, 0); struct job j = { 0, ding, &g }; q_push(q ? q : &g_q, &j); gate_down(&g, 1); return NV_OK; }

// ---- the card's settings
static struct pcih { struct pci_dev d; u32 key; volatile u8 *far; } hnd[64]; static int nhnd;
// Past the first 256 bytes the settings are only reachable as memory. MCFG says where.
static volatile u8 *far_page(const struct pci_dev *d) {
    const struct acpi_sdt_header *acpi_find(const char *sig); const u8 *t = (const u8 *)acpi_find("MCFG"); if (!t) return 0; u32 n = *(const u32 *)(t + 4);
    for (u32 o = 44; o + 16 <= n; o += 16) if (!*(const u16 *)(t + o + 8) && d->bus >= t[o + 10] && d->bus <= t[o + 11]) return kv_map(0, *(const u64 *)(t + o) + ((u64)d->bus << 20 | (u64)d->slot << 15 | (u64)d->func << 12), 1, PTE_PCD);
    return 0;
}
void *os_pci_init_handle(NvU32 dom, NvU8 bus, NvU8 slot, NvU8 fn, NvU16 *ven, NvU16 *dev) {
    if (dom || slot > 31 || fn > 7) return 0; u32 id = pci_cfg_read32(bus, slot, fn, 0); if ((id & 0xFFFF) == 0xFFFF) return 0;
    if (ven) *ven = (NvU16)id; if (dev) *dev = (NvU16)(id >> 16); u32 key = 1u << 31 | bus << 8 | slot << 3 | fn;
    for (int i = 0; i < nhnd; i++) if (hnd[i].key == key) return &hnd[i].d;
    if (nhnd == 64) return 0; hnd[nhnd].d = (struct pci_dev){ .bus = bus, .slot = slot, .func = fn, .vendor = (u16)id, .device = (u16)(id >> 16) }; hnd[nhnd].far = far_page(&hnd[nhnd].d); hnd[nhnd].key = key; return &hnd[nhnd++].d;
}
#define AT(h, o) ((struct pci_dev *)(h))->bus, ((struct pci_dev *)(h))->slot, ((struct pci_dev *)(h))->func, (u8)(o)
#define CFG(T, n, bits, bad) NV_STATUS os_pci_read_##n(void *h, NvU32 o, T *v) { volatile u8 *p = h ? ((struct pcih *)h)->far : 0; if (o > 255 && o < 4096 && p) { *v = *(volatile T *)(p + o); return NV_OK; } if (!h || o > 255) { *v = (T)bad; return NV_ERR_NOT_SUPPORTED; } u64 f = irq_save(); *v = pci_cfg_read##bits(AT(h, o)); irq_restore(f); return NV_OK; } \
    NV_STATUS os_pci_write_##n(void *h, NvU32 o, T v) { volatile u8 *p = h ? ((struct pcih *)h)->far : 0; if (o > 255 && o < 4096 && p) { *(volatile T *)(p + o) = v; return NV_OK; } if (!h || o > 255) return NV_ERR_NOT_SUPPORTED; u64 f = irq_save(); pci_cfg_write##bits(AT(h, o), v); irq_restore(f); return NV_OK; }
CFG(NvU8, byte, 8, 0xFF) CFG(NvU16, word, 16, 0xFFFF) CFG(NvU32, dword, 32, 0xFFFFFFFF)
NvBool os_pci_remove_supported(void) { return NV_FALSE; }
void os_pci_remove(void *h) { (void)h; }
NvU8 os_io_read_byte(NvU32 p) { return inb((u16)p); }
NvU16 os_io_read_word(NvU32 p) { return inw((u16)p); }
NvU32 os_io_read_dword(NvU32 p) { return inl((u16)p); }
void os_io_write_byte(NvU32 p, NvU8 v) { outb((u16)p, v); }
void os_io_write_word(NvU32 p, NvU16 v) { outw((u16)p, v); }
void os_io_write_dword(NvU32 p, NvU32 v) { outl((u16)p, v); }

// ---- the card's memory and registers
static u64 pte_of(u32 mode) { return mode == NV_MEMORY_WRITECOMBINED ? PTE_PWT : mode == NV_MEMORY_CACHED || mode == NV_MEMORY_WRITEBACK ? 0 : PTE_PCD; }
void *os_map_kernel_space(NvU64 pa, NvU64 n, NvU32 mode) { u64 o = pa & 4095; char *v = kv_map(0, pa - o, (u32)(PG_UP(o + n) >> 12), pte_of(mode)); return v ? v + o : 0; }
void os_unmap_kernel_space(void *v, NvU64 n) { u64 o = (u64)v & 4095; if (v) kv_unmap((char *)v - o, (u32)(PG_UP(o + n) >> 12)); }
void *os_map_user_space(NvU64 pa, NvU64 n, NvU32 mode, NvU32 prot, void **priv) { (void)n; (void)mode; (void)prot; (void)priv; return (void *)pa; }      // the real mapping comes with mmap
void os_unmap_user_space(void *v, NvU64 n, void *priv) { (void)v; (void)n; (void)priv; }
void os_flush_cpu_write_combine_buffer(void) { __asm__ volatile("sfence" ::: "memory"); }
NvBool os_pat_supported(void) { return NV_TRUE; }
extern u8 *g_fb; extern u64 g_fbpa; extern u32 g_fbw, g_fbh, g_fbp; extern int g_fbhold; int efi_there(void);
void os_disable_console_access(void) { __atomic_add_fetch(&g_fbhold, 1, __ATOMIC_SEQ_CST); spin_us(200); }
void os_enable_console_access(void) { __atomic_sub_fetch(&g_fbhold, 1, __ATOMIC_SEQ_CST); }
NvBool os_is_efi_enabled(void) { return efi_there() != 0; }
void nv_get_screen_info(nv_state_t *nv, NvU64 *pa, NvU32 *w, NvU32 *h, NvU32 *d, NvU32 *p, NvU64 *n) {
    int ours = nv->fb && g_fbpa >= nv->fb->cpu_address && g_fbpa < nv->fb->cpu_address + nv->fb->size; if (!ours) { *pa = *n = 0; *w = *h = *d = *p = 0; return; }
    *pa = g_fbpa; *w = g_fbw; *h = g_fbh; *d = 32; *p = g_fbp; *n = (u64)g_fbp * g_fbh;
}

// ---- pages for the card
static void flush_page(void *v) { for (u32 i = 0; i < 4096; i += 64) __asm__ volatile("clflush (%0)" :: "r"((char *)v + i)); }
static struct page *one_page(int o, int fl) {
    u64 f = irq_save(); struct page *p = alloc_pages(o, fl); irq_restore(f);
    if (!p && may_nap()) { IO_CLOSE(); p = alloc_pages(o, fl); IO_OPEN(); }      // with the big lock it may throw things out to make room
    return p;
}
static void mem_free(struct nvmem *m) {
    u64 f = irq_save();
    if (m->user) ; else if (m->contig) { if (m->np) free_pages(pa_pg(m->pa[0]), m->order); } else for (u32 i = 0; i < m->np; i++) free_pages(pa_pg(m->pa[i]), 0);
    irq_restore(f); kmf(m);
}
void nvmem_put(struct nvmem *m) { if (m && !__atomic_sub_fetch(&m->ref, 1, __ATOMIC_ACQ_REL)) mem_free(m); }
NV_STATUS nv_alloc_pages(nv_state_t *nv, NvU32 np, NvU64 psz, NvBool contig, NvU32 cache, NvBool zero, NvBool plain, NvS32 node, NvU64 *pte, void **priv) {
    (void)psz; (void)zero; (void)plain; (void)node; int low = nv && nv->force_dma32_alloc ? A_LOW : 0;
    struct nvmem *m = kmz(sizeof *m + (contig ? 1 : (u64)np) * 8); if (!m) return NV_ERR_NO_MEMORY; m->ref = 1; m->contig = contig; m->cache = (u8)cache;
    if (contig) { while ((1ull << m->order) < np) m->order++; struct page *p = one_page(m->order, A_ZERO | low); if (!p) { mem_free(m); return NV_ERR_NO_MEMORY; } m->np = np; m->pa[0] = pg_pa(p); }
    else for (; m->np < np; m->np++) { struct page *p = one_page(0, A_ZERO | low); if (!p) { mem_free(m); return NV_ERR_NO_MEMORY; } m->pa[m->np] = pg_pa(p); }
    if (pte_of(cache)) { for (u32 i = 0; i < np; i++) flush_page(P2V(contig ? m->pa[0] + ((u64)i << 12) : m->pa[i])); __asm__ volatile("mfence"); }
    if (contig) pte[0] = m->pa[0]; else memcpy(pte, m->pa, np * 8ull);
    *priv = m; return NV_OK;
}
NV_STATUS nv_free_pages(nv_state_t *nv, NvU32 np, NvBool contig, NvU32 cache, void *priv) { (void)nv; (void)np; (void)contig; (void)cache; nvmem_put(priv); return NV_OK; }
u64 nvmem_pa(struct nvmem *m, u64 i) { return m->contig ? m->pa[0] + (i << 12) : m->pa[i]; }
void *nv_alloc_kernel_mapping(nv_state_t *nv, void *a, NvU64 i, NvU32 off, NvU64 n, void **priv) {
    (void)nv; struct nvmem *m = a; u32 np = (u32)(PG_UP(off + n) >> 12); *priv = 0; if (i + np > m->np) return 0;
    if (!pte_of(m->cache) && (m->contig || np == 1)) return (char *)P2V(nvmem_pa(m, i)) + off;
    char *v = kv_map(m->contig ? 0 : &m->pa[i], nvmem_pa(m, i), np, pte_of(m->cache)); if (!v) return 0; *priv = (void *)(u64)np; return v + off;
}
NV_STATUS nv_free_kernel_mapping(nv_state_t *nv, void *a, void *v, void *priv) { (void)nv; (void)a; if (priv) kv_unmap((void *)PG_DN(v), (u32)(u64)priv); return NV_OK; }
// The "address" a program gets here is the physical one, only good for finding the page again when it calls mmap.
NV_STATUS nv_alloc_user_mapping(nv_state_t *nv, void *a, NvU64 i, NvU32 off, NvU64 n, NvU32 prot, NvU64 *va, void **priv) { (void)nv; (void)n; (void)prot; (void)priv; if (i >= ((struct nvmem *)a)->np) return NV_ERR_INVALID_ARGUMENT; *va = nvmem_pa(a, i) + off; return NV_OK; }
NV_STATUS nv_free_user_mapping(nv_state_t *nv, void *a, NvU64 va, void *priv) { (void)nv; (void)a; (void)va; (void)priv; return NV_OK; }
NV_STATUS os_match_mmap_offset(void *a, NvU64 off, NvU64 *i) {
    struct nvmem *m = a; if (m->contig) { if (off < m->pa[0] || off >= m->pa[0] + ((u64)m->np << 12)) return NV_ERR_OBJECT_NOT_FOUND; *i = (off - m->pa[0]) >> 12; return NV_OK; }
    for (u32 k = 0; k < m->np; k++) if (m->pa[k] == PG_DN(off)) { *i = k; return NV_OK; }
    return NV_ERR_OBJECT_NOT_FOUND;
}
NV_STATUS nv_get_num_phys_pages(void *a, NvU32 *n) { *n = ((struct nvmem *)a)->np; return NV_OK; }
NV_STATUS nv_get_phys_pages(void *a, void *o, NvU32 *n) { struct nvmem *m = a; *n = MIN(*n, m->np); for (u32 i = 0; i < *n; i++) ((struct page **)o)[i] = pa_pg(nvmem_pa(m, i)); return NV_OK; }

// A program's own memory, held in place while the card uses it.
static void let_go(struct page **pg, u64 n) { IO_CLOSE(); for (u64 i = 0; i < n; i++) pg_put(pg[i]); IO_OPEN(); kmf(pg); }
NV_STATUS os_lock_user_pages(void *va, NvU64 n, void **out, NvU32 fl) {
    if (!cur->mm || !may_nap() || n > 1ull << 28) return NV_ERR_NOT_SUPPORTED; struct page **pg = km(n * 8); if (!pg) return NV_ERR_NO_MEMORY; u64 i = 0;
    for (; i < n; i++) { u64 a = PG_DN(va) + (i << 12); if (!uok(a, PG_SZ)) break; IO_CLOSE(); pg[i] = mm_page(cur->mm, a, fl & 1); IO_OPEN(); if (!pg[i]) break; }
    if (i < n) { let_go(pg, i); return NV_ERR_INVALID_ADDRESS; }
    *out = pg; return NV_OK;
}
NV_STATUS os_unlock_user_pages(NvU64 n, void *pg) { let_go(pg, n); return NV_OK; }
NV_STATUS nv_register_user_pages(nv_state_t *nv, NvU64 n, NvU64 *pa, void *imp, void **priv) {
    (void)nv; (void)imp; struct page **pg = *priv; struct nvmem *m = kmz(sizeof *m + n * 8); if (!m) return NV_ERR_NO_MEMORY; m->ref = 1; m->np = (u32)n; m->user = 1; m->up = pg; m->cache = NV_MEMORY_CACHED;
    for (u64 i = 0; i < n; i++) pa[i] = m->pa[i] = pg_pa(pg[i]); *priv = m; return NV_OK;
}
void nv_unregister_user_pages(nv_state_t *nv, NvU64 n, void **imp, void **priv) { (void)nv; (void)n; (void)imp; struct nvmem *m = *priv; *priv = m->up; nvmem_put(m); }

// ---- no translation between the card and memory, so an address is an address
void nv_set_dma_address_size(nv_state_t *nv, NvU32 b) { nv->dma_mask = b >= 64 ? ~0ull : (1ull << b) - 1; }
NvU64 nv_get_dma_start_address(nv_state_t *nv) { (void)nv; return 0; }
NvBool nv_requires_dma_remap(nv_state_t *nv) { (void)nv; return NV_FALSE; }
NV_STATUS nv_dma_map_alloc(nv_dma_device_t *d, NvU64 n, NvU64 *va, NvBool c, void **p) { (void)d; (void)n; (void)va; (void)c; (void)p; return NV_OK; }
NV_STATUS nv_dma_unmap_alloc(nv_dma_device_t *d, NvU64 n, NvU64 *va, void **p) { (void)d; (void)n; (void)va; (void)p; return NV_OK; }

// ---- firmware, from Debian's package
static const char *fw_name(nv_firmware_chip_family_t c) { return c == NV_FIRMWARE_CHIP_FAMILY_TU10X || c == NV_FIRMWARE_CHIP_FAMILY_TU11X || c == NV_FIRMWARE_CHIP_FAMILY_GA100 ? "gsp_tu10x.bin" : "gsp_ga10x.bin"; }
const void *nv_get_firmware(nv_state_t *nv, nv_firmware_type_t ty, nv_firmware_chip_family_t c, const void **b, NvU32 *n) {
    (void)nv; if (ty != NV_FIRMWARE_TYPE_GSP) return 0; char p[96]; snprintf(p, sizeof p, "/usr/lib/firmware/nvidia/%s/%s", "550.163.01", fw_name(c));
    IO_CLOSE(); struct file *f = file_open(0, p, 0, 0); if (IS_ERR(f)) { IO_OPEN(); kprintf("[nvidia] %s is missing\n", p); return 0; }
    u64 sz = f->i->size; void *m = sz && sz < 256ull << 20 ? big_alloc(sz) : 0; long r = m ? file_kread(f, 0, m, sz) : 0; file_put(f); IO_OPEN();
    if (r != (long)sz || !m) { kprintf("[nvidia] can't read %s (%ld of %lu)\n", p, r, sz); if (m) kmf(m); return 0; }
    *b = m; *n = (NvU32)sz; return m;
}
void nv_put_firmware(const void *h) { if (h) kmf((void *)h); }

// ---- clocks that ring
struct nv_nano_timer { struct timer t; struct job j; void *ev; volatile int busy; };
static void nano_go(void *a) { struct nv_nano_timer *n = a; n->busy = 0; rm_run_nano_timer_callback(0, &g_card.nv, n->ev); }
static void nano_ring(struct timer *t) { struct nv_nano_timer *n = container_of(t, struct nv_nano_timer, t); if (!__atomic_exchange_n(&n->busy, 1, __ATOMIC_SEQ_CST)) q_push(&g_card.q, &n->j); }
void nv_create_nano_timer(nv_state_t *nv, void *ev, nv_nano_timer_t **o) { (void)nv; struct nv_nano_timer *n = kmz(sizeof *n); *o = n; if (!n) return; n->ev = ev; n->t.fn = nano_ring; n->j.fn = nano_go; n->j.a = n; }
void nv_start_nano_timer(nv_state_t *nv, nv_nano_timer_t *n, NvU64 ns) { (void)nv; u64 f = irq_save(); timer_del(&n->t); timer_add(&n->t, now_ns() + ns); irq_restore(f); }
void nv_cancel_nano_timer(nv_state_t *nv, nv_nano_timer_t *n) { (void)nv; u64 f = irq_save(); timer_del(&n->t); irq_restore(f); }
void nv_destroy_nano_timer(nv_state_t *nv, nv_nano_timer_t *n) { nv_cancel_nano_timer(nv, n); if (may_nap()) os_flush_work_queue(&g_card.q); kmf(n); }
static void rc_go(void *a) { struct card *c = a; c->rcbusy = 0; if (c->rcon) rm_run_rc_callback(0, &c->nv); }
static void rc_ring(struct timer *t) { struct card *c = container_of(t, struct card, rc); if (!c->rcon) return; if (!__atomic_exchange_n(&c->rcbusy, 1, __ATOMIC_SEQ_CST)) q_push(&c->q, &c->rcj); timer_add(t, now_ns() + 1000000000ull); }
int nv_start_rc_timer(nv_state_t *nv) { struct card *c = container_of(nv, struct card, nv); if (nv->rc_timer_enabled) return -1; c->rc.fn = rc_ring; c->rcj.fn = rc_go; c->rcj.a = c; c->rcon = 1; nv->rc_timer_enabled = 1; u64 f = irq_save(); timer_add(&c->rc, now_ns() + 1000000000ull); irq_restore(f); return 0; }
int nv_stop_rc_timer(nv_state_t *nv) { struct card *c = container_of(nv, struct card, nv); if (!nv->rc_timer_enabled) return -1; c->rcon = 0; nv->rc_timer_enabled = 0; u64 f = irq_save(); timer_del(&c->rc); irq_restore(f); return 0; }

// ---- interrupts. The quick half answers the card, the slow half has its own thread.
struct card g_card; int g_have; nv_state_t g_ctl;
static void isr(struct registers *r) {
    (void)r; struct card *c = &g_card; if (!c->up) return; int id = cpu()->id;
    bkl_unlock(); inirq[id]++; NvU32 more = 0; rm_isr(0, &c->nv, &more); inirq[id]--; if (more) gate_up(&c->irq); bkl_lock();      // their locks and our big one stay strangers
}
static void slow_half(void *a) { struct card *c = a; IO_OPEN(); for (;;) { gate_down(&c->irq, 2); rm_isr_bh(0, &c->nv); rm_isr_bh_unlocked(0, &c->nv); } }

// ---- hello, card
static int find(struct card *c) {
    int pci_list(struct pci_dev *o, int n); struct pci_dev *d = kmz(128 * sizeof *d); int n = d ? pci_list(d, 128) : 0, i = 0; nv_state_t *nv = &c->nv;
    while (i < n && !(d[i].class == 3 && d[i].vendor == 0x10DE)) i++; if (i == n) { kmf(d); return 0; } c->pd = d[i]; kmf(d); struct pci_dev *p = &c->pd;
    nv->pci_info.bus = p->bus; nv->pci_info.slot = p->slot; nv->pci_info.function = p->func; nv->pci_info.vendor_id = p->vendor; nv->pci_info.device_id = p->device;
    nv->subsystem_vendor = pci_read16(p, 0x2C); nv->subsystem_id = pci_read16(p, 0x2E); nv->os_state = c; nv->queue = &c->q; nv->interrupt_line = pci_interrupt_line(p); nv->cpu_numa_node_id = -1; nv->dma_dev = (void *)c;
    pci_enable_bus_master(p); pci_write16(p, 4, pci_read16(p, 4) | 6);
    for (int b = 0, j = 0; b < 6 && j < NV_GPU_NUM_BARS; b++) { struct pci_bar x; if (pci_bar(p, b, &x) || !x.is_mmio || !x.size) continue; nv->bars[j].offset = 0x10 + (u32)b * 4; nv->bars[j].cpu_address = x.phys; nv->bars[j++].size = x.size; if (x.is_64bit) b++; }
    nv->regs = &nv->bars[NV_GPU_BAR_INDEX_REGS]; nv->fb = &nv->bars[NV_GPU_BAR_INDEX_FB]; nv->handle = os_pci_init_handle(0, p->bus, p->slot, p->func, 0, 0);
    kprintf("[nvidia] %04x:%04x, registers at %lx, %lu MiB window at %lx\n", p->vendor, p->device, nv->regs->cpu_address, nv->fb->size >> 20, nv->fb->cpu_address);
    return 1;
}
// Plain MSI, even if the card could do more: that's what we tell the core.
static int calls_us(struct pci_dev *p, int vec) {
    void apic_msi_compose(uint8_t vector, uint32_t *addr_lo, uint32_t *data); u32 a = 0, d = 0; apic_msi_compose((u8)vec, &a, &d); if (!(pci_read16(p, 6) & 16)) return 0; u8 c = pci_cfg_read8(p->bus, p->slot, p->func, 0x34) & 0xFC;
    for (int i = 0; c && i < 48; i++, c = pci_cfg_read8(p->bus, p->slot, p->func, (u8)(c + 1)) & 0xFC) {
        if (pci_cfg_read8(p->bus, p->slot, p->func, c) != 5) continue; u16 m = pci_read16(p, (u8)(c + 2)); int wide = m >> 7 & 1; pci_write16(p, (u8)(c + 2), m & 0xFF8E);
        pci_write32(p, (u8)(c + 4), a); if (wide) pci_write32(p, (u8)(c + 8), 0); pci_write16(p, (u8)(c + (wide ? 12 : 8)), (u16)d); if (m >> 8 & 1) pci_write32(p, (u8)(c + (wide ? 16 : 12)), 0);
        pci_write16(p, 4, pci_read16(p, 4) | 0x406); pci_write16(p, (u8)(c + 2), (m & 0xFF8E) | 1); return 1;
    }
    return 0;
}
static int wake(struct card *c) {
    nv_state_t *nv = &c->nv; u64 t = now_ns(); int msi_new(irq_handler_t h);
    if (!rm_is_supported_pci_device(c->pd.class, c->pd.subclass, c->pd.vendor, c->pd.device, nv->subsystem_vendor, nv->subsystem_id, NV_TRUE)) { kprintf("[nvidia] this card is too old for the open driver\n"); return -ENODEV; }
    if (!rm_init_private_state(0, nv)) return -EIO;
    if (rm_is_supported_device(0, nv) != NV_OK) { kprintf("[nvidia] the driver doesn't know this card\n"); return -ENODEV; }
    if (!rm_init_event_locks(0, nv)) return -ENOMEM;
    rm_set_rm_firmware_requested(0, nv); rm_init_dynamic_power_management(0, nv, NV_FALSE); rm_ref_dynamic_power(0, nv, NV_DYNAMIC_PM_COARSE);
    gate_set(&c->irq, 0); task_new_kernel(slow_half, c, "nvidia-irq"); q_start(&c->q, "nvidia-work");
    IO_CLOSE(); c->vec = msi_new(isr); c->up = 1; if (!c->vec || !calls_us(&c->pd, c->vec)) { IO_OPEN(); kprintf("[nvidia] the card can't call us\n"); return -ENODEV; } IO_OPEN(); nv->flags |= NV_FLAG_USES_MSI;
    if (!rm_init_adapter(0, nv)) { kprintf("[nvidia] the card didn't start (%lu ms)\n", (now_ns() - t) / 1000000); return -EIO; }
    nv->flags |= NV_FLAG_OPEN; char v[64] = ""; rm_get_firmware_version(0, nv, v, sizeof v); const char *nm = rm_get_device_name(c->pd.device, nv->subsystem_vendor, nv->subsystem_id);
    kprintf("[nvidia] %s is awake, firmware %s, %lu ms\n", nm ? nm : "the card", v, (now_ns() - t) / 1000000); return 0;
}
static int start(void) {      // on a kernel thread of its own, with the big lock
    IO_OPEN(); q_start(&g_q, "nvidia-later"); int r = 0; void dev_start(void);
    if (!rm_init_rm(0)) { kprintf("[nvidia] the core didn't start\n"); r = -EIO; goto out; }
    g_ctl.flags = NV_FLAG_CONTROL; g_ctl.os_state = 0; if (!rm_init_event_locks(0, &g_ctl)) { r = -ENOMEM; goto out; }
    kprintf("[nvidia] core %s\n", pNVRM_ID); int have = find(&g_card);
    if (have) { r = wake(&g_card); g_have = !r; }
#ifndef NVFAKE
    else { kprintf("[nvidia] there's no card here\n"); r = -ENODEV; }
#endif
    if (!r) { dev_start(); r = kms_start(); }
out: IO_CLOSE(); return r;
}
extern const unsigned long long kernel_mark_v;
__attribute__((section(".modhead"), used)) const struct modhead head = { "THUNDER", 0x4B524D4B4B524D4Bull, start, "NVIDIA 550.163.01" };      // build.sh writes the real mark over that number
