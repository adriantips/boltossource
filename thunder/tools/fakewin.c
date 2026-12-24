// Windows, as far as our start menu can tell. Says hello on the serial port and does nothing else. -DWORD changes who it says it is.
typedef unsigned long long u64; typedef unsigned short c16;
typedef struct O { void *r; u64 (__attribute__((ms_abi)) *out)(struct O *, c16 *); } O;
typedef struct { char h[24]; void *a; unsigned b; void *c, *d, *e; O *o; } T;
static inline void ob(unsigned short p, unsigned char v) { __asm__ volatile("outb %0, %1" :: "a"(v), "Nd"(p)); }
u64 __attribute__((ms_abi)) efi_main(void *i, T *t) { (void)i; t->o->out(t->o, u"\r\n  This is Windows (pretend)\r\n"); for (const char *s = "WINDOWS STARTED\n"; *s; s++) ob(0x3F8, (unsigned char)*s); for (;;) __asm__("hlt"); }
