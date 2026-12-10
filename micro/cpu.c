// The machine underneath: serial, GDT and TSS (with the I/O bitmap that
// keeps drivers to their own ports), IDT, the 8259s, the PIT and the TSC.
#include "kernel.h"

void *memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = d; const uint8_t *b = s;
    while (n--) *a++ = *b++;
    return d;
}

void *memset(void *d, int c, size_t n) {
    uint8_t *a = d;
    while (n--) *a++ = (uint8_t)c;
    return d;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}

static void kputc(char c) {
    if (c == '\n') kputc('\r');
    for (int i = 0; i < 100000 && !(inb(0x3FD) & 0x20); i++) { }
    outb(0x3F8, (uint8_t)c);
}

static void kputs(const char *s) { while (*s) kputc(*s++); }

static void kputn(uint64_t v, int base, int width, int neg) {
    char b[24]; int n = 0;
    do { b[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    if (neg) b[n++] = '-';
    while (n < width) b[n++] = ' ';
    while (n) kputc(b[--n]);
}

void kprintf(const char *f, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    for (; *f; f++) {
        if (*f != '%') { kputc(*f); continue; }
        int w = 0, l = 0;
        while (f[1] >= '0' && f[1] <= '9') w = w * 10 + (*++f - '0');
        while (f[1] == 'l') { l = 1; f++; }
        switch (*++f) {
        case 's': kputs(__builtin_va_arg(ap, const char *)); break;
        case 'c': kputc((char)__builtin_va_arg(ap, int)); break;
        case 'd': { int64_t v = l ? __builtin_va_arg(ap, int64_t) : __builtin_va_arg(ap, int);
                    kputn(v < 0 ? (uint64_t)-v : (uint64_t)v, 10, w, v < 0); break; }
        case 'u': kputn(l ? __builtin_va_arg(ap, uint64_t) : __builtin_va_arg(ap, unsigned), 10, w, 0); break;
        case 'x': kputn(l ? __builtin_va_arg(ap, uint64_t) : __builtin_va_arg(ap, unsigned), 16, w, 0); break;
        case 'p': kputs("0x"); kputn((uint64_t)__builtin_va_arg(ap, void *), 16, 0, 0); break;
        default: kputc(*f);
        }
    }
    __builtin_va_end(ap);
}

static uint64_t gdt[7];
static struct tss {
    uint32_t r0;
    uint64_t rsp0, rsp1, rsp2, r1, ist[7], r2;
    uint16_t r3, iopb_off;
    uint8_t  iopb[129];     // ports 0..1023, one bit each, 1 = no; past that is a #GP
} __attribute__((packed)) tss;

static struct idte {
    uint16_t lo, sel;
    uint8_t  ist, type;
    uint16_t mid;
    uint32_t hi, zero;
} __attribute__((packed)) idt[256];

extern const uint64_t isr_table[256];
void gdt_load(void *gdtr);

void tss_switch(uint64_t rsp0, const uint8_t *iopb) {
    tss.rsp0 = rsp0;
    memcpy(tss.iopb, iopb, 128);
}

static uint8_t pic_mask[2] = { 0xFA, 0xFF };    // timer and the cascade line open

void irq_mask(int irq, int masked) {
    uint8_t *m = &pic_mask[irq >> 3], bit = (uint8_t)(1u << (irq & 7));
    *m = masked ? (*m | bit) : (*m & ~bit);
    outb(irq < 8 ? 0x21 : 0xA1, *m);
}

void irq_eoi(int irq) {
    if (irq >= 8) outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

void cpu_init(void) {
    outb(0x3F9, 0); outb(0x3FB, 0x80); outb(0x3F8, 1); outb(0x3F9, 0);
    outb(0x3FB, 3); outb(0x3FA, 0xC7); outb(0x3FC, 0x0B);

    uint64_t base = (uint64_t)&tss, lim = sizeof tss - 1;
    gdt[1] = 0x00AF9A000000FFFFull;     // kernel code
    gdt[2] = 0x00CF92000000FFFFull;     // kernel data
    gdt[3] = 0x00CFF2000000FFFFull;     // user data, 0x1B
    gdt[4] = 0x00AFFA000000FFFFull;     // user code, 0x23
    gdt[5] = (lim & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ull << 40) |
             (((lim >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;
    tss.iopb_off = (uint16_t)__builtin_offsetof(struct tss, iopb);
    memset(tss.iopb, 0xFF, sizeof tss.iopb);
    struct { uint16_t lim; uint64_t base; } __attribute__((packed)) gr = { sizeof gdt - 1, (uint64_t)gdt };
    gdt_load(&gr);

    for (int i = 0; i < 256; i++) {
        uint64_t a = isr_table[i];
        idt[i] = (struct idte){ (uint16_t)a, 0x08, 0, i == 0x80 ? 0xEE : 0x8E,
                                (uint16_t)(a >> 16), (uint32_t)(a >> 32), 0 };
    }
    struct { uint16_t lim; uint64_t base; } __attribute__((packed)) ir = { sizeof idt - 1, (uint64_t)idt };
    __asm__ volatile("lidt %0" :: "m"(ir));

    // 8259s to vectors 32..47, everything shut but the timer
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 32);   outb(0xA1, 40);
    outb(0x21, 4);    outb(0xA1, 2);
    outb(0x21, 1);    outb(0xA1, 1);
    outb(0x21, pic_mask[0]); outb(0xA1, pic_mask[1]);

    outb(0x43, 0x34);                   // PIT channel 0, 1000 Hz
    outb(0x40, 1193 & 0xFF); outb(0x40, 1193 >> 8);
}

// count TSC ticks across 50 ms of PIT channel 2
uint64_t tsc_calibrate(void) {
    const uint16_t latch = 1193182 / 20;
    outb(0x61, (inb(0x61) & ~0x02) | 0x01);
    outb(0x43, 0xB0);
    outb(0x42, latch & 0xFF); outb(0x42, latch >> 8);
    uint64_t t0 = rdtsc();
    for (uint64_t i = 0; !(inb(0x61) & 0x20) && i < 100000000ull; i++) { }
    return (rdtsc() - t0) * 20;
}

void panic(const char *what, regs_t *r) {
    kprintf("\n[micro] kernel panic: %s", what);
    if (r) kprintf(" (vector %lu, err %lx, rip %lx, cr2 %lx)", r->vec, r->err, r->rip, read_cr2());
    kprintf("\n");
    for (;;) __asm__ volatile("cli; hlt");
}
