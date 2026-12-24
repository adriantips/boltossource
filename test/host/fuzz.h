#ifndef BOLTOS_FUZZ_H
#define BOLTOS_FUZZ_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <signal.h>
#include <time.h>

#ifdef __APPLE__   // a Mac has these as macros already, net.h brings its own
#undef htons
#undef ntohs
#undef htonl
#undef ntohl
#endif

static uint64_t fz_state = 0x2545F4914F6CDD1Dull;

static void fz_srand(uint64_t s) { fz_state = s ? s : 0x9E3779B97F4A7C15ull; }

static uint64_t fz_rand(void) {
    uint64_t x = fz_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    fz_state = x;
    return x * 0x2545F4914F6CDD1Dull;
}

static uint32_t fz_below(uint32_t n) { return n ? (uint32_t)(fz_rand() % n) : 0; }

#define FZ_RED       32
#define FZ_QUAR      512
#define FZ_LIVE      0x4C495645u
#define FZ_DEAD      0x44454144u

typedef struct fz_blk {
    uint64_t size;
    uint32_t serial;
    uint32_t state;
    struct fz_blk *prev, *next;
} fz_blk;

static fz_blk  *fz_live_list;
static uint32_t fz_serial;
static uint64_t fz_bytes_live, fz_bytes_cap = 96u << 20;
static uint64_t fz_alloc_calls;
static fz_blk  *fz_quar[FZ_QUAR];
static int      fz_quar_head;

static int64_t  fz_oom_in = -1;
static uint64_t fz_oom_hits;
static int      fz_no_oom;
static int      fz_poison = 1;
static int      fz_trace;
static int      fz_keep;
static int64_t  fz_oom_force = -2;
static int64_t  fz_oom_chosen = -1;

static const char *fz_fault;
static char        fz_fault_buf[512];

static void fz_fail(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(fz_fault_buf, sizeof fz_fault_buf, fmt, ap);
    va_end(ap);
    fz_fault = fz_fault_buf;
}

static uint8_t fz_pat(uint32_t serial, uint32_t i) {
    return (uint8_t)(0xA5u ^ (serial * 31u + i * 17u));
}

static void fz_paint(fz_blk *b) {
    uint8_t *p = (uint8_t *)(b + 1);
    for (uint32_t i = 0; i < FZ_RED; i++) {
        p[i] = fz_pat(b->serial, i);
        p[FZ_RED + b->size + i] = fz_pat(b->serial, i + FZ_RED);
    }
}

static int fz_guards_ok(fz_blk *b, const char **where) {
    uint8_t *p = (uint8_t *)(b + 1);
    for (uint32_t i = 0; i < FZ_RED; i++) {
        if (p[i] != fz_pat(b->serial, i))                  { *where = "under"; return 0; }
        if (p[FZ_RED + b->size + i] != fz_pat(b->serial, i + FZ_RED)) { *where = "over"; return 0; }
    }
    return 1;
}

void *kmalloc(uint64_t size) {
    fz_alloc_calls++;
    if (fz_oom_in == 0) { fz_oom_hits++; return NULL; }
    if (fz_oom_in > 0)  fz_oom_in--;
    if (!size) size = 1;
    if (size > (1u << 28) || fz_bytes_live + size > fz_bytes_cap) return NULL;

    fz_blk *b = (fz_blk *)malloc(sizeof(fz_blk) + size + 2 * FZ_RED);
    if (!b) return NULL;
    b->size   = size;
    b->serial = ++fz_serial;
    b->state  = FZ_LIVE;
    b->prev   = NULL;
    b->next   = fz_live_list;
    if (fz_live_list) fz_live_list->prev = b;
    fz_live_list = b;
    fz_bytes_live += size;
    fz_paint(b);
    if (fz_poison) memset((uint8_t *)(b + 1) + FZ_RED, 0x5A, (size_t)size);
    return (uint8_t *)(b + 1) + FZ_RED;
}

static void fz_release(fz_blk *b) {
    uint8_t *p = (uint8_t *)(b + 1) + FZ_RED;
    for (uint64_t i = 0; i < b->size; i++)
        if (p[i] != 0xDF) {
            fz_fail("write to freed block #%u at +%llu (use after free)",
                    b->serial, (unsigned long long)i);
            break;
        }
    free(b);
}

void kfree(void *ptr) {
    if (!ptr) return;
    fz_blk *b = (fz_blk *)((uint8_t *)ptr - FZ_RED) - 1;
    if (b->state == FZ_DEAD) { fz_fail("double free of block #%u", b->serial); return; }
    if (b->state != FZ_LIVE) { fz_fail("kfree(%p) of memory the heap never handed out", ptr); return; }

    const char *where;
    if (!fz_guards_ok(b, &where))
        fz_fail("heap %sflow: block #%u of %llu bytes was written outside it",
                where, b->serial, (unsigned long long)b->size);

    if (b->prev) b->prev->next = b->next; else fz_live_list = b->next;
    if (b->next) b->next->prev = b->prev;
    fz_bytes_live -= b->size;
    b->state = FZ_DEAD;
    memset(ptr, 0xDF, (size_t)b->size);

    fz_blk *old = fz_quar[fz_quar_head];
    fz_quar[fz_quar_head] = b;
    fz_quar_head = (fz_quar_head + 1) % FZ_QUAR;
    if (old) fz_release(old);
}

static void fz_heap_audit(void) {
    const char *where;
    for (fz_blk *b = fz_live_list; b; b = b->next)
        if (!fz_guards_ok(b, &where)) {
            fz_fail("heap %sflow: block #%u of %llu bytes was written outside it",
                    where, b->serial, (unsigned long long)b->size);
            return;
        }
}

static uint32_t fz_leak_count(void) {
    uint32_t n = 0;
    for (fz_blk *b = fz_live_list; b; b = b->next) n++;
    return n;
}

static void fz_heap_reset(void) {
    while (fz_live_list) {
        fz_blk *b = fz_live_list;
        fz_live_list = b->next;
        free(b);
    }
    for (int i = 0; i < FZ_QUAR; i++) { if (fz_quar[i]) free(fz_quar[i]); fz_quar[i] = NULL; }
    fz_quar_head = 0;
    fz_bytes_live = 0;
    fz_oom_in = -1;
}

void kheap_init(void) { }
void kheap_usage(uint64_t *used, uint64_t *total) {
    if (used) *used = fz_bytes_live;
    if (total) *total = fz_bytes_cap;
}
int kheap_check(void) { return 0; }

#define FZ_MAXLEN (1u << 18)

typedef struct { const uint8_t *d; uint32_t n; } fz_seed;

static const uint8_t fz_interesting8[] = {
    0x00, 0x01, 0x7F, 0x80, 0xFF, 0x20, 0x3C, 0x3E, 0x2F, 0x22, 0x27, 0x5C,
    0x0A, 0x0D, 0x09, 0x3B, 0x7B, 0x7D, 0x28, 0x29, 0x25, 0x26, 0x23, 0x2E,
};
static const uint16_t fz_interesting16[] = { 0, 1, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x3FFF };

static uint32_t fz_mutate(uint8_t *out, uint32_t cap,
                          const fz_seed *corpus, int ncorpus) {
    const fz_seed *s = &corpus[fz_below((uint32_t)ncorpus)];
    uint32_t n = s->n;
    if (n > cap) n = cap;
    memcpy(out, s->d, n);

    if (fz_below(64) == 0) return n;

    uint32_t rounds = 1 + fz_below(8);
    for (uint32_t r = 0; r < rounds && n > 0; r++) {
        switch (fz_below(10)) {
        case 0:
            out[fz_below(n)] ^= (uint8_t)(1u << fz_below(8));
            break;
        case 1:
            out[fz_below(n)] = fz_interesting8[fz_below(sizeof fz_interesting8)];
            break;
        case 2: {
            if (n < 2) break;
            uint32_t at = fz_below(n - 1);
            uint16_t v = fz_interesting16[fz_below(sizeof fz_interesting16 / 2)];
            if (fz_rand() & 1) { out[at] = (uint8_t)(v >> 8); out[at + 1] = (uint8_t)v; }
            else               { out[at] = (uint8_t)v; out[at + 1] = (uint8_t)(v >> 8); }
            break;
        }
        case 3: {
            uint32_t at = fz_below(n), len = 1 + fz_below(n - at);
            memmove(out + at, out + at + len, n - at - len);
            n -= len;
            break;
        }
        case 4: {
            uint32_t at = fz_below(n), len = 1 + fz_below(64);
            if (n + len > cap) break;
            memmove(out + at + len, out + at, n - at);
            memset(out + at, out[at], len);
            n += len;
            break;
        }
        case 5: {
            uint32_t at = fz_below(n), len = 1 + fz_below(n - at);
            uint32_t times = 1 + fz_below(8);
            for (uint32_t k = 0; k < times && n + len <= cap; k++) {
                memmove(out + at + len, out + at, n - at);
                memcpy(out + at, out + at + len, len);
                n += len;
            }
            break;
        }
        case 6: {
            const fz_seed *o = &corpus[fz_below((uint32_t)ncorpus)];
            if (!o->n) break;
            uint32_t at = fz_below(n), len = 1 + fz_below(o->n);
            uint32_t from = fz_below(o->n - len + 1);
            if (n + len > cap) break;
            memmove(out + at + len, out + at, n - at);
            memcpy(out + at, o->d + from, len);
            n += len;
            break;
        }
        case 7:
            n = 1 + fz_below(n);
            break;
        case 8: {
            const fz_seed *o = &corpus[fz_below((uint32_t)ncorpus)];
            if (!o->n) break;
            uint32_t len = 1 + fz_below(o->n < n ? o->n : n);
            uint32_t at = fz_below(n - len + 1);
            memcpy(out + at, o->d + fz_below(o->n - len + 1), len);
            break;
        }
        default: {
            if (n < 4) break;
            uint32_t half = n / 2, len = 1 + fz_below(half);
            uint32_t a = fz_below(half), b = half + fz_below(half - len + 1);
            for (uint32_t k = 0; k < len; k++) {
                uint8_t t = out[a + k]; out[a + k] = out[b + k]; out[b + k] = t;
            }
            break;
        }
        }
    }
    return n;
}

typedef void (*fz_target_fn)(const uint8_t *data, uint32_t len);

int fz_selftest(void);

typedef struct {
    const char    *name;
    fz_target_fn   fn;
    const fz_seed *corpus;
    int            ncorpus;
    int            check_leaks;
} fz_target;

static uint8_t       fz_input[FZ_MAXLEN];
static uint32_t      fz_input_len;
static const char   *fz_cur_name = "?";
static uint64_t      fz_cur_seed, fz_cur_iter;
static volatile int  fz_in_target;

#ifdef _WIN32
typedef struct fz_exc_rec {
    unsigned long code, flags;
    struct fz_exc_rec *inner;
    void *address;
} fz_exc_rec;
typedef struct { fz_exc_rec *rec; void *ctx; } fz_exc_ptrs;
__declspec(dllimport) void *__stdcall GetModuleHandleA(const char *);
__declspec(dllimport) void *__stdcall AddVectoredExceptionHandler(
    unsigned long first, long (__stdcall *handler)(fz_exc_ptrs *));

static uintptr_t fz_fault_rip, fz_image_delta;
static void fz_save_case(const char *why);

static long __stdcall fz_vectored(fz_exc_ptrs *ep) {
    unsigned long c = ep->rec->code;
    if (c == 0xC0000005u || c == 0xC000001Du || c == 0xC0000094u ||
        c == 0xC0000095u || c == 0xC00000FDu || c == 0xC000008Cu)
        fz_fault_rip = (uintptr_t)ep->rec->address;

    if ((c == 0xC0000094u || c == 0xC0000095u) && fz_in_target) {
        fz_save_case("a divide error -- a division with no representable answer");
        _Exit(1);
    }
    return 0;
}

static void fz_where_init(const char *exe) {
    AddVectoredExceptionHandler(1, fz_vectored);

    const unsigned char *base = (const unsigned char *)GetModuleHandleA(NULL);
    FILE *f = exe ? fopen(exe, "rb") : NULL;
    if (!f || !base) { if (f) fclose(f); return; }
    int32_t lfanew = 0; uint64_t linked = 0;
    if (fseek(f, 0x3C, SEEK_SET) == 0 && fread(&lfanew, sizeof lfanew, 1, f) == 1 &&
        lfanew > 0 && fseek(f, lfanew + 0x30, SEEK_SET) == 0 &&
        fread(&linked, sizeof linked, 1, f) == 1)
        fz_image_delta = (uintptr_t)linked - (uintptr_t)base;
    fclose(f);
}

static void fz_where_print(const char *exe) {
    if (!fz_fault_rip) return;
    unsigned long long a = (unsigned long long)(fz_fault_rip + fz_image_delta);
    fprintf(stderr, "  faulted at 0x%llx -- addr2line -e %s -f -C -i 0x%llx\n", a, exe, a);
}
#else
static void fz_where_init(const char *exe) { (void)exe; }
static void fz_where_print(const char *exe) { (void)exe; }
#endif
static const char *fz_exe = "the harness";

static void fz_hexdump(const uint8_t *d, uint32_t n) {
    if (n > 512) n = 512;
    for (uint32_t i = 0; i < n; i += 16) {
        fprintf(stderr, "  %04x  ", i);
        for (uint32_t j = 0; j < 16; j++)
            if (i + j < n) fprintf(stderr, "%02x ", d[i + j]); else fprintf(stderr, "   ");
        fprintf(stderr, " |");
        for (uint32_t j = 0; j < 16 && i + j < n; j++) {
            uint8_t c = d[i + j];
            fputc(c >= 32 && c < 127 ? c : '.', stderr);
        }
        fprintf(stderr, "|\n");
    }
}

static void fz_save_case(const char *why) {
    char path[256];
    snprintf(path, sizeof path, "test/out/crash-%s-%llu-%llu.bin",
             fz_cur_name, (unsigned long long)fz_cur_seed,
             (unsigned long long)fz_cur_iter);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(fz_input, 1, fz_input_len, f); fclose(f); }
    fprintf(stderr, "\nFAIL %s: %s\n", fz_cur_name, why);
    fprintf(stderr, "  seed %llu iteration %llu, %u bytes", (unsigned long long)fz_cur_seed,
            (unsigned long long)fz_cur_iter, fz_input_len);
    if (fz_oom_chosen >= 0)
        fprintf(stderr, ", heap refusing from allocation %lld on", (long long)fz_oom_chosen);
    fputc('\n', stderr);
    if (!f) fprintf(stderr, "  could not write %s\n", path);
    else if (fz_oom_chosen >= 0)
        fprintf(stderr, "  replay with --target %s --case %s --oom %lld\n",
                fz_cur_name, path, (long long)fz_oom_chosen);
    else
        fprintf(stderr, "  replay with --target %s --case %s\n", fz_cur_name, path);
    fz_where_print(fz_exe);
    fz_hexdump(fz_input, fz_input_len);
    fflush(stderr);
}

static void fz_signal(int sig) {
    const char *what = sig == SIGSEGV ? "SIGSEGV -- a bad pointer"
                     : sig == SIGILL  ? "SIGILL -- an undefined-behaviour trap (see the ubsan flags)"
                     : sig == SIGFPE  ? "SIGFPE -- a divide by zero or an overflowing division"
                     : sig == SIGABRT ? "SIGABRT"
                     : "a fatal signal";
    if (!fz_in_target) { fprintf(stderr, "\n%s outside the target\n", what); _Exit(2); }
    fz_save_case(what);
    _Exit(1);
}

// A harness with a handler of its own sets this. It goes last, or ours lands on top of it.
static void (*fz_more_handlers)(void);

static void fz_install_handlers(void) {
    signal(SIGSEGV, fz_signal);
    signal(SIGILL,  fz_signal);
    signal(SIGFPE,  fz_signal);
    signal(SIGABRT, fz_signal);
    if (fz_more_handlers) fz_more_handlers();
}

static void fz_keep_pending(const fz_target *t, const uint8_t *d, uint32_t n) {
    char path[256];
    snprintf(path, sizeof path, "test/out/pending-%s.bin", t->name);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(d, 1, n, f); fclose(f); }
}

static int fz_once(const fz_target *t, const uint8_t *d, uint32_t n) {
    if (fz_keep) fz_keep_pending(t, d, n);
    fz_fault = NULL;
    fz_heap_reset();

    if (fz_oom_force != -2)                 fz_oom_in = fz_oom_force;
    else if (!fz_no_oom && (fz_rand() & 7) == 0) fz_oom_in = (int64_t)fz_below(1u << fz_below(13));
    fz_oom_chosen = fz_oom_in;

    clock_t t0 = clock();
    fz_in_target = 1;
    t->fn(d, n);
    fz_in_target = 0;
    clock_t dt = clock() - t0;

    fz_heap_audit();
    if (!fz_fault && t->check_leaks && fz_oom_in < 0) {
        uint32_t leaked = fz_leak_count();
        if (leaked) fz_fail("%u allocation%s not freed", leaked, leaked == 1 ? "" : "s");
    }
    if (!fz_fault && dt > 10 * CLOCKS_PER_SEC)
        fz_fail("took %.1fs for %u bytes -- a parser this slow is a denial of service",
                (double)dt / CLOCKS_PER_SEC, n);
    fz_heap_reset();
    return fz_fault ? -1 : 0;
}

static int fz_check_failures;
#define FZ_CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "  selftest: %s\n", #cond); fz_check_failures++; } } while (0)

static int fz_run_case(const fz_target *t, const char *path) {
    if (fz_oom_force == -2) fz_oom_force = -1;

    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return 2; }
    fz_input_len = (uint32_t)fread(fz_input, 1, sizeof fz_input, f);
    fclose(f);
    fz_cur_name = t->name; fz_cur_iter = 0;
    if (fz_once(t, fz_input, fz_input_len) < 0) { fz_save_case(fz_fault); return 1; }
    printf("ok   %-10s %s (%u bytes)\n", t->name, path, fz_input_len);
    return 0;
}

static int fz_run_target(const fz_target *t, uint64_t seed, uint64_t iters, int quiet) {
    fz_cur_name = t->name;
    fz_cur_seed = seed;
    fz_srand(seed ^ ((uint64_t)t->name[0] << 32));

    for (int i = 0; i < t->ncorpus; i++) {
        fz_cur_iter = (uint64_t)i;
        if (fz_trace) fprintf(stderr, "[%s corpus %d]\n", t->name, i);
        fz_input_len = t->corpus[i].n > FZ_MAXLEN ? FZ_MAXLEN : t->corpus[i].n;
        memcpy(fz_input, t->corpus[i].d, fz_input_len);
        if (fz_once(t, fz_input, fz_input_len) < 0) {
            fprintf(stderr, "(corpus entry %d, before any mutation)\n", i);
            fz_save_case(fz_fault);
            return 1;
        }
    }

    uint64_t t0 = (uint64_t)clock();
    for (uint64_t i = 0; i < iters; i++) {
        fz_cur_iter = i;
        if (fz_trace) fprintf(stderr, "[%s %llu]\n", t->name, (unsigned long long)i);
        fz_input_len = fz_mutate(fz_input, FZ_MAXLEN, t->corpus, t->ncorpus);
        if (fz_once(t, fz_input, fz_input_len) < 0) { fz_save_case(fz_fault); return 1; }
    }
    double secs = (double)((uint64_t)clock() - t0) / CLOCKS_PER_SEC;
    if (!quiet)
        printf("ok   %-10s %llu inputs, %d corpus, %llu allocations, %llu refused, %.1fs\n",
               t->name, (unsigned long long)iters, t->ncorpus,
               (unsigned long long)fz_alloc_calls, (unsigned long long)fz_oom_hits, secs);
    return 0;
}

static int fz_main(int argc, char **argv, const fz_target *targets, int ntargets) {
    uint64_t seed = 1, iters = 2000;
    const char *only = NULL, *casefile = NULL;
    int quiet = 0, selftest_only = 0;

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--seed")   && i + 1 < argc) seed  = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--iters")  && i + 1 < argc) iters = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--target") && i + 1 < argc) only  = argv[++i];
        else if (!strcmp(argv[i], "--case")   && i + 1 < argc) casefile = argv[++i];
        else if (!strcmp(argv[i], "--quiet"))     quiet = 1;
        else if (!strcmp(argv[i], "--no-oom"))    fz_no_oom = 1;
        else if (!strcmp(argv[i], "--no-poison")) fz_poison = 0;
        else if (!strcmp(argv[i], "--trace"))     fz_trace = 1;
        else if (!strcmp(argv[i], "--keep"))      fz_keep = 1;
        else if (!strcmp(argv[i], "--selftest"))  selftest_only = 1;
        else if (!strcmp(argv[i], "--oom") && i + 1 < argc)
            fz_oom_force = strtoll(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--list")) {
            for (int t = 0; t < ntargets; t++) printf("%s\n", targets[t].name);
            return 0;
        } else {
            fprintf(stderr, "usage: %s [--target NAME] [--seed N] [--iters N] "
                            "[--case FILE] [--list] [--quiet] [--selftest]\n       [--no-oom] [--no-poison] [--trace] [--keep] [--oom N]\n", argv[0]);
            return 2;
        }
    }

    fz_exe = argv[0];
    fz_where_init(fz_exe);
    fz_install_handlers();
    setvbuf(stdout, NULL, _IOLBF, 0);

    fz_heap_reset();
    if (fz_selftest() != 0) { fprintf(stderr, "FAIL selftest: a check that has to hold before fuzzing does not\n"); return 3; }
    fz_heap_reset();
    if (selftest_only) { printf("ok   selftest\n"); return 0; }

    int rc = 0;
    for (int t = 0; t < ntargets; t++) {
        if (only && strcmp(only, targets[t].name)) continue;
        rc = casefile ? fz_run_case(&targets[t], casefile)
                      : fz_run_target(&targets[t], seed, iters, quiet);
        if (rc) return rc;
    }
    return rc;
}

#endif
