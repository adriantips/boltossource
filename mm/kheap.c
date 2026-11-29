#include <stdint.h>
#include "kheap.h"
#include "pmm.h"
#include "mm.h"
#include "io.h"
#include "kprintf.h"

#define KHEAP_SIZE  0x6000000ull
#define KHEAP_MIN   0x2000000ull

#define MIN_PAYLOAD 16u
#define BLK_MAGIC   0x424C4B31u

typedef struct block {
    uint64_t      size;
    struct block *prev, *next;
    uint32_t      free;
    uint32_t      magic;
} block_t;

typedef struct { struct block *prev, *next; } freelink;

static block_t *head;
static block_t *freehead;
static uint64_t heap_base, heap_size;
static uint8_t *heap_lo;
static uint64_t g_failures, g_bad_frees;

static freelink *fl(block_t *b)      { return (freelink *)((uint8_t *)b + sizeof(block_t)); }
static void     *payload(block_t *b) { return (uint8_t *)b + sizeof(block_t); }

void kheap_window(uint64_t *phys, uint64_t *bytes) {
    if (phys) *phys = heap_base;
    if (bytes) *bytes = heap_size;
}

static void fl_insert(block_t *b) {
    fl(b)->prev = 0;
    fl(b)->next = freehead;
    if (freehead) fl(freehead)->prev = b;
    freehead = b;
}
static void fl_remove(block_t *b) {
    block_t *p = fl(b)->prev, *n = fl(b)->next;
    if (p) fl(p)->next = n; else freehead = n;
    if (n) fl(n)->prev = p;
}

void kheap_init(void) {
    heap_base = 0;
    for (heap_size = KHEAP_SIZE; heap_size >= KHEAP_MIN; heap_size -= 0x1000000ull)
        if ((heap_base = pmm_alloc_contig(heap_size / PAGE_SIZE)) != 0) break;
    if (!heap_base) panic("kheap: no contiguous run of 32 MiB of free RAM");
    head = (block_t *)P2V(heap_base);
    heap_lo = (uint8_t *)head;
    head->size  = heap_size - sizeof(block_t);
    head->prev  = head->next = 0;
    head->free  = 1;
    head->magic = BLK_MAGIC;
    freehead = 0;
    fl_insert(head);
    g_failures = g_bad_frees = 0;
}

static void split(block_t *b, uint64_t size) {
    block_t *nb = (block_t *)((uint8_t *)b + sizeof(block_t) + size);
    nb->size  = b->size - size - sizeof(block_t);
    nb->free  = 1;
    nb->magic = BLK_MAGIC;
    nb->prev  = b;
    nb->next  = b->next;
    if (nb->next) nb->next->prev = nb;
    b->next = nb;
    b->size = size;
    fl_insert(nb);
}

void *kmalloc(uint64_t size) {
    if (size == 0) size = 1;
    uint64_t f = irq_save();
    if (size <= heap_size) {
        size = (size + 15) & ~15ull;
        for (block_t *b = freehead; b; b = fl(b)->next) {
            if (b->size < size) continue;
            fl_remove(b);
            if (b->size >= size + sizeof(block_t) + MIN_PAYLOAD) split(b, size);
            b->free = 0;
            irq_restore(f);
            return payload(b);
        }
    }
    g_failures++;
    irq_restore(f);
    return 0;
}

static void merge_next(block_t *b) {
    block_t *n = b->next;
    if (!n || !n->free) return;
    fl_remove(n);
    n->magic = 0;
    b->size += sizeof(block_t) + n->size;
    b->next  = n->next;
    if (b->next) b->next->prev = b;
}

void kfree(void *p) {
    if (!p) return;
    uint8_t *q = (uint8_t *)p;
    if (q < heap_lo + sizeof(block_t) || q >= heap_lo + heap_size) {
        g_bad_frees++;
        return;
    }
    block_t *b = (block_t *)(q - sizeof(block_t));
    uint64_t f = irq_save();
    if (b->magic != BLK_MAGIC || b->free) {
        g_bad_frees++;
        irq_restore(f);
        return;
    }
    b->free = 1;
    fl_insert(b);
    merge_next(b);
    if (b->prev && b->prev->free) merge_next(b->prev);
    irq_restore(f);
}

void kheap_usage(uint64_t *used, uint64_t *total) {
    kheap_stats st;
    kheap_get_stats(&st);
    if (used)  *used  = st.used;
    if (total) *total = st.total;
}

void kheap_get_stats(kheap_stats *s) {
    uint64_t used = 0, total = 0, freeb = 0, largest = 0;
    uint32_t blocks = 0, freeblocks = 0;
    uint64_t f = irq_save();
    for (block_t *b = head; b; b = b->next) {
        total += b->size + sizeof(block_t);
        blocks++;
        if (b->free) {
            freeblocks++;
            freeb += b->size;
            if (b->size > largest) largest = b->size;
        } else {
            used += b->size;
        }
    }
    s->used = used; s->total = total; s->free_bytes = freeb;
    s->largest_free = largest;
    s->blocks = blocks; s->free_blocks = freeblocks;
    s->failures = g_failures; s->bad_frees = g_bad_frees;
    irq_restore(f);
}

int kheap_check(void) {
    uint64_t f = irq_save();
#define KHEAP_BAD(code) do { irq_restore(f); return (code); } while (0)
    uint64_t span = 0;
    uint32_t frees = 0;
    block_t *prev = 0;
    for (block_t *b = head; b; prev = b, b = b->next) {
        if (b->magic != BLK_MAGIC)            KHEAP_BAD(-1);
        if (b->prev != prev)                  KHEAP_BAD(-2);
        if (prev && (uint8_t *)b != (uint8_t *)prev + sizeof(block_t) + prev->size)
                                              KHEAP_BAD(-3);
        if (prev && prev->free && b->free)    KHEAP_BAD(-4);
        span += b->size + sizeof(block_t);
        if (b->free) frees++;
    }
    if (span != heap_size)                    KHEAP_BAD(-5);
    uint32_t seen = 0;
    block_t *fprev = 0;
    for (block_t *b = freehead; b; fprev = b, b = fl(b)->next) {
        if (!b->free || b->magic != BLK_MAGIC) KHEAP_BAD(-6);
        if (fl(b)->prev != fprev)              KHEAP_BAD(-7);
        if (++seen > frees)                    KHEAP_BAD(-8);
    }
    if (seen != frees)                         KHEAP_BAD(-9);
#undef KHEAP_BAD
    irq_restore(f);
    return 0;
}
