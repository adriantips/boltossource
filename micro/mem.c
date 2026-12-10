// Memory: 4 KiB frames from the E820 map, one address space per task, and
// the only two ways across one: as_copy for small messages, elf_load at birth.
#include "kernel.h"

uint64_t boot_cr3;

struct e820 { uint64_t base, len; uint32_t type, attr; } __attribute__((packed));
static struct e820 *e8;
static int e8n, e8i = -1;
static uint64_t next, end, floor_, freelist, nfree;
extern char __kernel_end[];

void frames_init(struct bootinfo *bi) {
    e8 = P2V(bi->e820_addr);
    e8n = (int)bi->e820_count;
    floor_ = ((uint64_t)__kernel_end - KVBASE + 0xFFFFF) & ~0xFFFFFull;
    if (floor_ < 0x400000) floor_ = 0x400000;
    boot_cr3 = read_cr3() & ~0xFFFull;
}

static uint64_t frame_alloc(void) {
    uint64_t p;
    if (freelist) {
        p = freelist;
        freelist = *(uint64_t *)P2V(p);
        nfree--;
    } else {
        while (next + 4096 > end) {
            if (++e8i >= e8n) return 0;
            if (e8[e8i].type != 1) continue;
            uint64_t a = e8[e8i].base, b = a + e8[e8i].len;
            if (a < floor_) a = floor_;
            if (b > 0x100000000ull) b = 0x100000000ull;     // the direct map stops at 4 GiB
            next = (a + 4095) & ~4095ull;
            end = b & ~4095ull;
            if (next > end) next = end;
        }
        p = next;
        next += 4096;
    }
    memset(P2V(p), 0, 4096);
    return p;
}

static void frame_free(uint64_t p) {
    *(uint64_t *)P2V(p) = freelist;
    freelist = p;
    nfree++;
}

uint64_t frames_free(void) {
    uint64_t n = nfree + (end - next) / 4096;
    for (int i = e8i + 1; i < e8n; i++)
        if (e8[i].type == 1 && e8[i].base + e8[i].len > floor_ && e8[i].base < 0x100000000ull) {
            uint64_t a = e8[i].base < floor_ ? floor_ : e8[i].base, b = e8[i].base + e8[i].len;
            if (b > 0x100000000ull) b = 0x100000000ull;
            n += (b - a) / 4096;
        }
    return n;
}

#define ADDR(e) ((e) & 0x000FFFFFFFFFF000ull)

uint64_t as_new(void) {
    uint64_t p = frame_alloc();
    if (!p) return 0;
    uint64_t *n = P2V(p), *k = P2V(boot_cr3);
    for (int i = 256; i < 512; i++) n[i] = k[i];    // the kernel half, shared and not user
    return p;
}

static uint64_t *walk(uint64_t cr3, uint64_t va, int make) {
    uint64_t *t = P2V(cr3);
    for (int sh = 39; sh > 12; sh -= 9) {
        uint64_t *e = &t[(va >> sh) & 511];
        if (!(*e & PTE_P)) {
            if (!make) return 0;
            uint64_t f = frame_alloc();
            if (!f) return 0;
            *e = f | PTE_P | PTE_W | PTE_U;
        }
        if (*e & 0x80) return 0;    // a 2 MiB page: kernel territory
        t = P2V(ADDR(*e));
    }
    return &t[(va >> 12) & 511];
}

int as_map(uint64_t cr3, uint64_t va, uint64_t pa, uint64_t flags) {
    uint64_t *e = walk(cr3, va, 1);
    if (!e) return -1;
    if (!pa && !(*e & PTE_P) && !(pa = frame_alloc())) return -1;
    if (pa) *e = pa | flags | PTE_P;
    else *e |= flags;
    return 0;
}

static void free_level(uint64_t tab, int level) {
    uint64_t *t = P2V(tab);
    for (int i = 0; i < (level == 4 ? 256 : 512); i++) {
        if (!(t[i] & PTE_P)) continue;
        if (level > 1) free_level(ADDR(t[i]), level - 1);
        else if (!(t[i] & PTE_DEV)) frame_free(ADDR(t[i]));
    }
    frame_free(tab);
}

void as_free(uint64_t cr3) { free_level(cr3, 4); }

int as_ok(uint64_t cr3, uint64_t va, uint64_t n, int write) {
    if (!n) return 1;
    if (va >= USER_TOP || n > USER_TOP - va) return 0;
    for (uint64_t p = va & ~4095ull; p < va + n; p += 4096) {
        uint64_t *e = walk(cr3, p, 0);
        if (!e || !(*e & PTE_P) || !(*e & PTE_U) || (write && !(*e & PTE_W))) return 0;
    }
    return 1;
}

// copy between kernel memory and any task's user memory, page by page
// through the direct map; refuses anything the task couldn't touch itself
int as_copy(uint64_t cr3, uint64_t va, void *k, uint64_t n, int to_user) {
    if (!as_ok(cr3, va, n, to_user)) return E_FAULT;
    uint8_t *kb = k;
    while (n) {
        uint64_t off = va & 4095, c = 4096 - off;
        if (c > n) c = n;
        uint8_t *u = (uint8_t *)P2V(ADDR(*walk(cr3, va, 0))) + off;
        if (to_user) memcpy(u, kb, c); else memcpy(kb, u, c);
        va += c; kb += c; n -= c;
    }
    return 0;
}

typedef struct {
    uint8_t  ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} ehdr_t;

typedef struct { uint32_t type, flags; uint64_t off, vaddr, paddr, filesz, memsz, align; } phdr_t;

int elf_load(uint64_t cr3, const uint8_t *img, uint64_t size, uint64_t *entry) {
    const ehdr_t *h = (const ehdr_t *)img;
    if (size < sizeof *h || img[0] != 0x7F || img[1] != 'E' || h->machine != 62) return -1;
    for (int i = 0; i < h->phnum; i++) {
        const phdr_t *p = (const phdr_t *)(img + h->phoff + (uint64_t)i * h->phentsize);
        if (p->type != 1) continue;
        if (p->vaddr >= USER_TOP || p->memsz > USER_TOP - p->vaddr || p->off + p->filesz > size) return -1;
        uint64_t fl = PTE_U | ((p->flags & 2) ? PTE_W : 0);    // text stays read-only
        for (uint64_t va = p->vaddr & ~4095ull; va < p->vaddr + p->memsz; va += 4096)
            if (as_map(cr3, va, 0, fl)) return -1;
        for (uint64_t o = 0; o < p->filesz; ) {    // through the direct map: text isn't writable
            uint64_t va = p->vaddr + o, c = 4096 - (va & 4095);
            if (c > p->filesz - o) c = p->filesz - o;
            memcpy((uint8_t *)P2V(ADDR(*walk(cr3, va, 0))) + (va & 4095), img + p->off + o, c);
            o += c;
        }
    }
    *entry = h->entry;
    return 0;
}
