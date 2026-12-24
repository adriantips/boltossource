// A picture driver that lives on a pretend graphics card, for trying the loader's way of starting those. On its first run, when the firmware finds it, it plays dead: that's a PC with CSM on.
#include <stdint.h>
typedef uint64_t N; typedef void *H; typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } G;
#define E __attribute__((ms_abi))
#define ERR(x) (0x8000000000000000ull | (x))
struct bs { char h[24]; void *tpl[2], *pages[2], *map; N (E *pool)(int, N, void **); void *free, *ev[6], *install[3]; N (E *get)(H, G *, void **); void *r[5]; void *load, *start, *exit, *unload, *ebs, *mono; N (E *stall)(N); void *dog, *conn, *disc; N (E *open)(H, G *, void **, H, H, uint32_t); N (E *close)(H, G *, H, H); void *oinf, *pph, *lhb, *lp; N (E *many)(H *, ...), (E *less)(H, ...); };
struct rt { char h[24]; void *t[6]; N (E *get)(uint16_t *, G *, uint32_t *, N *, void *); void *next; N (E *set)(uint16_t *, G *, uint32_t, N, void *); };
struct st { char h[24]; void *v; uint32_t r; H ih; void *in; H oh; void *out; H eh; void *err; struct rt *rt; struct bs *bs; };
struct pio { void *poll[2], *mem[2]; void *ior; N (E *iow)(struct pio *, int, uint8_t, uint64_t, N, void *); N (E *cfg)(struct pio *, int, uint32_t, N, void *); };
struct bind { N (E *is)(struct bind *, H, void *), (E *go)(struct bind *, H, void *), (E *stop)(struct bind *, H, N, H *); uint32_t ver; H image, me; };
struct info { uint32_t v, w, h, f, mask[4], line; }; struct mode { uint32_t max, now; struct info *i; N isz; uint64_t fb; N fsz; };
struct gop { N (E *query)(struct gop *, uint32_t, N *, struct info **), (E *set)(struct gop *, uint32_t), (E *blt)(struct gop *, uint32_t *, int, N, N, N, N, N, N, N); struct mode *m; };
static G PIO = { 0x4cf5b200, 0x68b8, 0x4ca5, { 0x9e, 0xec, 0xb2, 0x3e, 0x3f, 0x50, 0x02, 0x9a } }, BND = { 0x18a031ab, 0xb443, 0x4d1a, { 0xa5, 0xc0, 0x0c, 0x09, 0x26, 0x1e, 0x9f, 0x71 } }, GOP = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } }, MINE = { 0x7a11face, 1, 2, { 3 } };
static struct bs *BS; static H child; static uint32_t FBW = 1856, FBH = 560;
static struct info in = { 0, 1856, 560, 1, { 0 }, 1856 }; static struct mode md = { 1, 0, &in, sizeof in, 0, 1856 * 560 * 4 };
static void reg(uint16_t i, uint16_t v) { __asm__ volatile("outw %0, %1" :: "a"(i), "Nd"((uint16_t)0x1CE)); __asm__ volatile("outw %0, %1" :: "a"(v), "Nd"((uint16_t)0x1CF)); }
static E N query(struct gop *g, uint32_t m, N *z, struct info **o) { (void)g; if (m) return ERR(2); *z = sizeof in; BS->pool(4, sizeof in, (void **)o); **o = in; return 0; }
static E N set(struct gop *g, uint32_t m) { (void)g; if (m) return ERR(3); reg(4, 0); reg(1, (uint16_t)FBW); reg(2, (uint16_t)FBH); reg(3, 32); reg(6, (uint16_t)FBW); reg(4, 0x41); return 0; }
static E N blt(struct gop *g, uint32_t *b, int op, N sx, N sy, N dx, N dy, N w, N h, N d) {
    (void)g; volatile uint32_t *f = (void *)md.fb; if (!d) d = w * 4;
    if (op != 0 && op != 2) return ERR(3); for (N y = 0; y < h; y++) for (N x = 0; x < w; x++) f[(dy + y) * FBW + dx + x] = op ? b[(sy + y) * (d / 4) + sx + x] : *b; return 0;
}
static struct gop gop = { query, set, blt, &md };
static E N is(struct bind *b, H c, void *r) { (void)b; (void)r; struct pio *p; uint32_t id = 0; if (BS->get(c, &PIO, (void **)&p)) return ERR(3); p->cfg(p, 2, 0, 1, &id); return id == 0x11111234 ? 0 : ERR(3); }
static E N go(struct bind *b, H c, void *r) {
    (void)r; struct pio *p, *q; uint32_t bar = 0; N e = BS->open(c, &PIO, (void **)&p, b->me, c, 0x10); if (e) return e;       // refused as long as the other driver has it
    p->cfg(p, 2, 0x10, 1, &bar); md.fb = bar & ~15u; set(&gop, 0); if ((e = BS->many(&child, &GOP, &gop, (void *)0))) return e; return BS->open(c, &PIO, (void **)&q, b->me, child, 8);      // this is how the firmware knows whose child it is
}
static E N stop(struct bind *b, H c, N n, H *k) {
    (void)k;
#ifdef STUCK
    return ERR(7);
#endif
    if (n) { N e = BS->less(child, &GOP, &gop, (void *)0); child = 0; return e; } return BS->close(c, &PIO, b->me, c);
}
static struct bind bind = { is, go, stop, 0x10, 0, 0 };
E N efi_main(H me, struct st *s) {
    static uint16_t nm[] = { 'T', 'h', 'R', 'o', 'm', 0 }; uint8_t v = 1; N n = 1; BS = s->bs;
    if (s->rt->get(nm, &MINE, 0, &n, &v)) { s->rt->set(nm, &MINE, 2, 1, &v); return ERR(3); }
#ifdef HANG
    for (;;) {}
#endif
#ifdef USELESS
    FBW = in.w = in.line = 800;
#endif
    bind.image = bind.me = me; return BS->many(&bind.me, &BND, &bind, (void *)0);
}
