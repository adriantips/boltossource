// Drivers too big to carry around for everyone. They're loaded from a file once their card turns up, and the file has to be made for exactly this kernel.
#include "k.h"
#include "mod.h"
#include "hw.h"
#include "vmm.h"
extern char __text_end[], __ro_end[]; int word(const char *w); int pci_list(struct pci_dev *o, int n);
#define ESTALE 116
#define FAIL(...) do { kprintf("[mod] " __VA_ARGS__); return -EINVAL; } while (0)

struct eh { u8 id[16]; u16 type, mach; u32 ver; u64 entry, phoff, shoff; u32 fl; u16 ehsz, phsz, phn, shsz, shn, shx; };
struct ph { u32 type, fl; u64 off, va, pa, fsz, msz, al; };

static u64 kernel_mark(void) { u64 h = 0xCBF29CE484222325ull; for (const u8 *p = (u8 *)__text_end; p < (u8 *)__ro_end; p++) h = (h ^ *p) * 0x100000001B3ull; return h; }

static long mod_load(const char *path, int (**start)(void)) {
    struct file *f = file_open(0, path, 0, 0); if (IS_ERR(f)) return PTR_ERR(f);
    struct eh e; struct ph p[8]; long r = file_kread(f, 0, &e, sizeof e); u64 top = MOD_BASE;
    if (r != sizeof e || memcmp(e.id, "\177ELF\2\1", 6) || e.type != 2 || e.mach != 62 || !e.phn || e.phn > 8 || e.phsz != sizeof *p) { file_put(f); FAIL("%s isn't a driver\n", path); }
    r = file_kread(f, e.phoff, p, e.phn * sizeof *p); if (r != (long)(e.phn * sizeof *p)) { file_put(f); return -EIO; }
    struct modhead m; if (p[0].type != 1 || p[0].va != MOD_BASE || file_kread(f, p[0].off, &m, sizeof m) != sizeof m || memcmp(m.magic, "THUNDER", 8)) { file_put(f); FAIL("%s isn't one of ours\n", path); }
    if (m.mark != kernel_mark()) { file_put(f); kprintf("[mod] %s was made for another kernel\n", path); return -ESTALE; }
    for (int i = 0; i < e.phn; i++) {
        if (p[i].type != 1 || !p[i].msz) continue;
        if (p[i].va < top || p[i].va & 4095 || p[i].fsz > p[i].msz || p[i].msz > MOD_MOST || p[i].va + p[i].msz > MOD_BASE + MOD_MOST) { file_put(f); FAIL("%s: a piece that doesn't fit\n", path); }
        for (u64 o = 0; o < p[i].msz; o += PG_SZ) {
            struct page *g = alloc_pages(0, A_ZERO); if (!g) { file_put(f); return -ENOMEM; }
            if (o < p[i].fsz) { u64 n = MIN(p[i].fsz - o, PG_SZ); if (file_kread(f, p[i].off + o, pg_va(g), n) != (long)n) { file_put(f); return -EIO; } }
            kv_set(p[i].va + o, pg_pa(g), PTE_PRESENT | (p[i].fl & 2 ? PTE_WRITE : 0) | (p[i].fl & 1 ? 0 : PTE_NX));
        }
        top = PG_UP(p[i].va + p[i].msz);
    }
    file_put(f);
    kprintf("[mod] %s, %lu KiB\n", m.name, (top - MOD_BASE) >> 10); *start = m.start; return 0;
}
// A letter on the disk says how it stands: t try it, x trying, k it's good, y and z trying the good one again, n it didn't work.
// It changes before the card is touched. So a start that goes dark does that once, and twice if it always worked before.
#define LETTER "/var/lib/thunder/nvidia"
static const char *how; static char old, now; static volatile int done, awake; static struct waitq dq;
static char look(void) { char c = 0; struct file *f = file_open(0, LETTER, 0, 0); if (IS_ERR(f)) return 0; if (file_kread(f, 0, &c, 1) != 1) c = 0; file_put(f); return c; }
static int put(char c) {
    struct file *f = file_open(0, LETTER, O_WRONLY | O_CREAT, 0644); if (IS_ERR(f)) return -1; long r = file_kwrite(f, 0, &c, 1); if (r == 1) r = vfs_fsync(f->i, 0) < 0 ? 0 : 1;
    file_put(f); if (r != 1) return -1; vfs_sync(); now = c; return look() == c ? 0 : -1;
}
// What the driver says while it starts goes to the disk as it comes. If the PC goes dark, the last line says where.
static u64 told0, told1;
static void tell(void) {
    extern u64 *g_logn; void klog_read(char *b, u64 *n); u64 end = *g_logn, n = end - told0, was = told1 - told0; if (n > 60000) n = 60000; if (end == told1 || n <= was) return; char *b = kmalloc(65536); if (!b) return;
    u64 k = end - told0; if (k <= 60000) { klog_read(b, &k); struct file *f = file_open(0, LETTER ".log", O_WRONLY | O_CREAT | (was ? 0 : O_TRUNC), 0644); if (!IS_ERR(f)) { if (file_kwrite(f, was, b + was, k - was) > 0) { vfs_fsync(f->i, 0); told1 = told0 + k; } file_put(f); } } kfree(b);
}
static void go(void *a) {
    (void)a; int (*start)(void) = 0; long r = -ENOENT;      // the first start after an update has the new kernel, but the files only move in later
    static const char *const at[] = { "/usr/lib/thunder/nvidia.mod", "/var/lib/thunder/next/files/usr/lib/thunder/nvidia.mod", "/var/lib/thunder/previous/files/usr/lib/thunder/nvidia.mod" };
    for (int i = 0; i < 3 && (r == -ENOENT || r == -ESTALE); i++) { long k = mod_load(at[i], &start); if (k != -ENOENT) r = k; }
    if (!r && old && put(old == 't' ? 'x' : old == 'k' ? 'y' : 'z')) r = -EROFS;      // can't remember it, so better not
    if (r) { kprintf("[mod] no NVIDIA driver (%ld)\n", r); how = "none"; }
    else if ((r = start())) { kprintf("[mod] the NVIDIA driver gave up (%ld)\n", r); how = "failed"; if (old) put('n'); }
    else { how = old == 't' || !old ? "ok" : "kept"; awake = 1; }
    done = 1; wq_wake(&dq, 1);
    if (awake) { sleep_on(0, now_ns() + 20000000000ull); tell(); }      // and how the screens did
    // It was fine before, and it's fine again once the desktop has been up for a while
    if (awake && old && old != 't') { sleep_on(0, now_ns() + 10000000000ull); if (now == 'y' || now == 'z') put('k'); }
}
void mod_bye(void) { if (awake && (now == 'y' || now == 'z')) put('k'); }      // switched off in an orderly way counts too
const char *mod_how(void) { return how; }
// The open driver knows the cards from the GTX 16 and RTX 20 up to the RTX 40.
void mod_go(void) {
    int test = strstr(g_cmdline, "nvidia=test") != 0, ours = test, n; struct pci_dev *d = kmalloc(128 * sizeof *d); n = d ? pci_list(d, 128) : 0;
    for (int i = 0; i < n; i++) if (d[i].class == 3 && d[i].vendor == 0x10DE && d[i].device >= 0x1E00 && d[i].device < 0x2900) ours = 1;
    kfree(d); if (!ours) return; how = "can"; now = old = look(); int again_tries(void);
    if (old == 'x' || old == 'z') { how = "failed"; put('n'); return; } if (old == 'n') { how = "none"; return; }
    if (word("rescue") || word("nvidia=off") || again_tries() > 1) { how = "off"; return; }
    if (old != 't' && old != 'k' && old != 'y') { old = 0; if (!word("nvidia")) return; }
    // The desktop has to wait: once it draws, the screens can't change hands anymore
    void splash_say(const char *t); task_new_kernel(go, 0, "nvidia"); extern u64 *g_logn; told0 = told1 = *g_logn; u64 t = now_ns(), end = t + 40000000000ull;
    while (!done && now_ns() < end) { sleep_on(&dq, now_ns() + 300000000); tell(); } if (!done) { extern int g_fbhold; kprintf("[mod] the NVIDIA driver takes too long, going on without it\n"); how = "failed"; __atomic_store_n(&g_fbhold, 0, __ATOMIC_SEQ_CST); }
    kprintf("[mod] NVIDIA: %s, %lu ms\n", how, (now_ns() - t) / 1000000);
}
