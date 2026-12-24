// A USB stick, so the real driver (usbdisk.c) has somebody to talk to. It knows just enough of the language: an order, the bytes, an answer.
// Some are moody. They say no, give half, answer to something else, fall silent, or somebody pulls them out and puts them back.
#include "usb.h"
#include "report.h"
extern const struct usb_driver usbstor_driver; int usbdisk_gone(struct usbdev *d, int pulled);
struct usb_pipe { struct usbdev *d; int depth, stall; u32 halted, sub, head, at, len[16], got[16]; u8 cc[16], done[16], *buf[16]; struct waitq q; };
struct usbdev { int gone, boot[2]; struct usb_pipe in, out; struct waitq q; u32 sense[2]; };
static struct usbdev *plugged; static int cfg_usb3, cfg_moody, cfg_pull, cfg_cache, cfg_shy, noted, odds[12]; static struct undo { struct undo *next; u64 lba, z; u8 *b; } *undos;
void say(const char *f, ...) { (void)f; } void usb_turn(void) { } void usb_done(void) { } void drm_note(const char *a, const char *b) { (void)b; noted = a != 0; if (loud) P("    on the screen: %s\n", a ? a : "nothing"); }

// ---- what the controller does for the driver
static int home(void); static void plug(void); static void unplug(struct usbdev *d, int pulled);
int usb_find_eps(const struct usb_iface *f, uint8_t num, uint8_t alt, struct usb_ep *e, int max) { (void)f; (void)num; (void)alt; (void)max; for (int i = 0; i < 2; i++) e[i] = (struct usb_ep){ .addr = i ? 2 : 0x81, .type = 2, .mps = cfg_usb3 ? 1024 : 512 }; return 2; }
struct usb_ep *usb_pick_ep(struct usb_ep *e, int n, uint8_t type, int in) { for (int i = 0; i < n; i++) if (e[i].type == type && e[i].addr >> 7 == in) return e + i; return 0; }
int usb_open(struct usbdev *d, struct usb_ep *e, int n) {
    if (e[0].depth > 2 && one_in(5)) return -1;                     // no room for that much
    for (int i = 0; i < n; i++) { struct usb_pipe *p = e[i].addr >> 7 ? &d->in : &d->out; if (p->depth) DIE("opened twice\n"); p->d = d; p->depth = e[i].depth; for (int k = 0; k < p->depth; k++) p->buf[k] = h_get(65536); e[i].pipe = p; } return 0;
}
static void alive_(const struct usb_pipe *p) { if (!p->depth) DIE("somebody still talks to a stick that's gone\n"); }
int usb_inflight(const struct usb_pipe *p) { alive_(p); return (int)(p->sub - p->head); } uint16_t usb_mps(const struct usb_pipe *p) { alive_(p); return cfg_usb3 ? 1024 : 512; } int usb_why(const struct usb_pipe *p) { return (int)p->halted; }
uint8_t *usb_txbuf(struct usb_pipe *p) { alive_(p); return p->sub - p->head >= (u32)p->depth ? 0 : p->buf[p->sub % (u32)p->depth]; }
int usb_submit(struct usb_pipe *p, const void *data, uint32_t len) {
    alive_(p); if (p->halted || p->sub - p->head >= (u32)p->depth) return -1; if (data || !len || len > 65536) DIE("a transfer of %u bytes\n", len);
    u32 s = p->sub++ % (u32)p->depth; p->len[s] = len; p->done[s] = 0; wq_wake(&p->d->q, 1); if (one_in(6)) yield(); return 0;
}
int usb_reap(struct usb_pipe *p, uint8_t **d) { alive_(p); u32 s = p->head % (u32)p->depth; if (p->head == p->sub || !p->done[s]) return USB_EAGAIN; p->head++; p->done[s] = 0; *d = p->buf[s]; return p->cc[s] == 1 || p->cc[s] == 13 ? (int)p->got[s] : USB_EIO; }
int usb_wait(struct usb_pipe *p, uint8_t **d, u32 ms, const volatile int *off) {
    for (u64 end = vnow + ms * 1000000ull;;) { int r = usb_reap(p, d); if (r != USB_EAGAIN || p->head == p->sub) return r; if (*off || vnow >= end) return USB_EAGAIN; nap(&p->q, MIN(end, vnow + 20000000)); }
}
int usb_pipe_reset(struct usb_pipe *p) { alive_(p); nap(0, vnow + 100000 + dice(400000)); if (p->halted && p->halted != 6) DIE("that needs more than a reset\n"); p->head = p->at = p->sub; p->halted = 0; p->stall = 0; wq_wake(&p->d->q, 1); return 0; }
int usb_control(struct usbdev *d, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *buf, uint16_t len) {
    (void)type; (void)value; (void)index; alive_(&d->in); nap(0, vnow + 300000); u8 *b = buf; if (d->gone) return -1; if (req == 0xFE) { b[0] = (u8)cfg_keep; return cfg_keep || one_in(2) ? 1 : -1; } if (req == 6) { memset(b, 0, len); b[16] = 3; return len; } DIE("a strange question: %u\n", req);
}
int usb_string(struct usbdev *d, uint8_t index, char *out, int cap) { (void)index; (void)cap; if (d->gone) return -1; strcpy(out, "THE-ONLY-ONE"); return 12; }
static void port(void *a) { struct usbdev *d = a; nap(0, vnow + dice(300000000)); if (d == plugged) { unplug(d, 0); nap(0, vnow + 50000000 + dice(200000000)); plug(); } }
int usb_again(struct usbdev *d) { if (one_in(8)) return -1; if (one_in(12)) { if (home()) return -1; broken = 1; return 0; } task_new_kernel(port, d, "port"); return 1; }

// ---- the stick's own side
static int next_up(struct usbdev *d, struct usb_pipe *p) {          // the next transfer on this pipe, or -1: it's not in there any more
    for (;;) { if (d->gone) return -1; if (p->at == p->sub) { nap(&d->q, FOREVER); continue; } u32 was = p->at; if (!one_in(4)) nap(0, vnow + 3000 + dice(60000)); if (!d->gone && p->at == was && p->at != p->sub) return (int)(p->at++ % (u32)p->depth); }
}
static void hand_in(struct usb_pipe *p, int s, u32 got, u8 cc) { p->got[s] = got; p->cc[s] = cc; p->done[s] = 1; if (cc != 1 && cc != 13) p->halted = cc; wq_wake(&p->q, 1); }
static int take(struct usbdev *d, u8 *to, u32 room) { int s = next_up(d, &d->out); if (s < 0) return -1; u32 n = d->out.len[s]; if (n > room) DIE("%u bytes, where %u were coming\n", n, room); memcpy(to, d->out.buf[s], n); hand_in(&d->out, s, n, 1); return (int)n; }
static int give(struct usbdev *d, const u8 *from, u32 n) { u32 o = 0; do { int s = next_up(d, &d->in); if (s < 0) return -1; u32 l = d->in.len[s], k = MIN(l, n - o); memcpy(d->in.buf[s], from + o, k); hand_in(&d->in, s, k, k < l ? 13 : 1); o += k; } while (o < n); return 0; }
static int stall(struct usbdev *d, struct usb_pipe *p) { int s = next_up(d, p); if (s < 0) return -1; p->stall = 1; hand_in(p, s, 0, 6); while (!d->gone && p->stall) nap(&d->q, FOREVER); return d->gone ? -1 : 0; }
static void silence(struct usbdev *d) { while (!d->gone) nap(&d->q, FOREVER); }
static void saved(void) { while (undos) { struct undo *u = undos; undos = u->next; h_give(u->b); h_give(u); } }
static void tear(void) { u32 n = 0; for (struct undo *u = undos; u; u = u->next) n++; if (!cfg_cache) return; if (!cfg_keep || !home()) { broken = 1; say_(TORN, 0, 0, 0, 0, 0); } n = dice(n + 1); if (loud) P("    without power, and the last %u writes are gone\n", n); while (n-- && undos) { struct undo *u = undos; undos = u->next; wrote(u->lba, u->z, u->b, sh->nev); h_give(u->b); h_give(u); } saved(); }
static void hand(void *a) {                                         // pulls it out, and changes its mind
    struct usbdev *d = a; nap(0, vnow + dice(one_in(2) ? 200000 : 30000000)); if (d != plugged) return; if (loud) P("    pulled out\n"); if (!home()) broken = 1;        // while it's being mounted, nobody has to wait for it
    unplug(d, 1); nap(0, vnow + 100000000 + dice(1500000000)); if (loud) P("    and in again\n"); plug();
}
static u64 rbe(const u8 *p, int n) { u64 v = 0; while (n--) v = v << 8 | *p++; return v; } static void wbe(u8 *p, u64 v, int n) { while (n--) { p[n] = (u8)v; v >>= 8; } }
enum { GOOD, HALF, WRONG, SILENT, EMPTY_, REFUSE, REGRET, LATE, PULL, ODDS };
static void brain(void *a) {
    struct usbdev *d = a; u8 c[31], s[256], *b = h_get(1 << 20);
    for (;;) {
        int r = take(d, c, 31); if (r < 0) break; if (r != 31 || memcmp(c, "USBC", 4)) DIE("that's not an order\n");
        u32 tag, len, n = 0, key = 0; memcpy(&tag, c + 4, 4); memcpy(&len, c + 8, 4); int in = c[12] >> 7, lun = c[13], wr = 0, flush = 0; u64 lba = 0, z = 0, from = sh->nev; const u8 *q = c + 15, *out = s; if (lun > cfg_keep) DIE("nobody lives at %d\n", lun);
        int odd = cfg_moody && one_in((u32)cfg_moody) ? 1 + (int)dice(ODDS - 1) : 0; u32 ss = cfg_4k ? 4096 : 512; u64 all = (lun ? bsize : dsize) / ss; if (cfg_pull && one_in((u32)cfg_pull)) odd = PULL; odds[odd]++; if (loud && odd) P("    odd %d at order %02x\n", odd, q[0]); if (odd == PULL) task_new_kernel(hand, d, "hand");
        if (odd == REFUSE) key = 0xB4700; else if (d->boot[lun] && q[0] != 0x12 && q[0] != 3) key = --d->boot[lun] ? 0x20401 : 0x62900;        // still waking up, and then "something happened"
        else switch (q[0]) {
        case 0: case 0x1B: break;
        case 3: memset(s, 0, 18); s[0] = 0x70; s[2] = (u8)(d->sense[lun] >> 16); s[7] = 10; s[12] = (u8)(d->sense[lun] >> 8); s[13] = (u8)d->sense[lun]; n = 18; break;
        case 0x12: memset(s, ' ', 36); s[0] = 0; s[1] = cfg_cache ? 0 : 0x80; s[4] = 31; memcpy(s + 8, "Rig     Stick", 13); n = 36; break;
        case 0x1A: if (cfg_shy) odd = SILENT; memset(s, 0, 24); s[0] = 23; s[4] = 8; s[5] = 18; s[6] = cfg_cache ? 4 : 0; n = 24; break;
        case 0x25: wbe(s, all - 1, 4); wbe(s + 4, ss, 4); n = 8; break;
        case 0x28: case 0x2A: lba = rbe(q + 2, 4); z = rbe(q + 7, 2); wr = q[0] & 2; break;
        case 0x35: flush = 1; break;
        default: key = 0x52000;
        }
        lba *= ss / 512; z *= ss / 512; if (z) { sane(lun, lba, z, wr); if (len != z * 512) DIE("an order for %llu bytes that says %u\n", z * 512, len); if (!wr && !key) { void *v[256]; for (int i = 0; i < 256; i++) v[i] = b + i * 4096; pour(lun, lba, z, v); out = b; n = (u32)z * 512; } }
        if (len && in) {                                            // the bytes
            n = MIN(n, len); if (odd == HALF) n = n / 2 & ~511u; if (!one_in(3)) nap(0, vnow + dice(200000)); if (odd == SILENT) { silence(d); break; }
            if (key || (!n && one_in(2)) ? stall(d, &d->in) : give(d, out, n)) break; if (n && n < len && !(n & 511) && one_in(2) && stall(d, &d->in)) break;       // short, and some say so twice
        } else if (len) {
            u32 o = 0; if (key && one_in(2)) { if (stall(d, &d->out)) break; } else { while (o < len && (r = take(d, b + o, len - o)) >= 0) o += (u32)r; if (r < 0) break; } n = o;
        }
        if (wr && !key) {
            if (sh->nev >= breaks) { broken = 1; key = 0x30C00; }
            else { u64 k = odd == SILENT || odd == REGRET ? (u64)dice((u32)z + 1) : z; if (k) { if (cfg_cache) { struct undo *u = h_get(sizeof *u); *u = (struct undo){ undos, lba, k, h_get(k * 512) }; memcpy(u->b, disk + lba * 512, k * 512); undos = u; } wait_io(); wrote(lba, k, b, from); if (!cfg_cache) flushed(sh->nev); } }        // without a cache it's safe as soon as it says so
        }
        if (flush && sh->nev >= breaks) { broken = 1; key = 0x30C00; } else if (flush && !key) { wait_io(); flushed(from); saved(); }
        if (d->gone) break; if (odd == SILENT) { silence(d); break; } if (odd == REGRET && !key) key = 0xB4700; if (q[0] != 3) d->sense[lun] = key; if (odd == LATE) { if (stall(d, &d->in)) break; } if (odd == EMPTY_ && give(d, s, 0)) break;
        memcpy(s, "USBS", 4); if (odd == WRONG) tag ^= 5; memcpy(s + 4, &tag, 4); n = len - n; memcpy(s + 8, &n, 4); s[12] = key != 0; if (give(d, s, 13)) break;
    }
    h_give(b);
}
static void unplug(struct usbdev *d, int pulled) {
    plugged = 0; d->gone = 1; wq_wake(&d->q, 1); if (pulled) tear(); usbdisk_gone(d, pulled); for (int i = 0; i < 2; i++) { struct usb_pipe *p = i ? &d->in : &d->out; for (int k = 0; k < p->depth; k++) h_give(p->buf[k]); p->depth = 0; }      // and nobody may touch it from here on
}
static void plug(void) {
    struct usbdev *d = h_get(sizeof *d); memset(d, 0, sizeof *d); plugged = d; for (int i = 0; i < 2; i++) d->boot[i] = one_in(2) ? 1 + (int)dice(4) : 0; task_new_kernel(brain, d, "stick");
    struct usb_iface f = { .dev = d, .vendor = 0x1D6B, .product = 7, .cls = 8, .sub = 6, .proto = 0x50 }; if (usbstor_driver.probe(&f, usbstor_driver.ids)) DIE("the driver doesn't want it\n");
}
static void moods(void) { cfg_usb3 = one_in(2); cfg_moody = one_in(2) ? 0 : 40 + (int)dice(600); cfg_pull = one_in(3) ? 300 + (int)dice(3000) : 0; cfg_cache = one_in(3); cfg_shy = one_in(8); }
