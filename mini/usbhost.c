#include <stdint.h>
#include "mini.h"
#include "sound.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "devids.h"
#include "usbstor.h"

#define HC_CONTROL   0x04
#define HC_CMDSTAT   0x08
#define HC_INTSTAT   0x0C
#define HC_INTDIS    0x14
#define HC_HCCA      0x18
#define HC_CTRLHEAD  0x20
#define HC_CTRLCUR   0x24
#define HC_BULKHEAD  0x28
#define HC_FMINTERVAL 0x34
#define HC_FMNUMBER  0x3C
#define HC_PERSTART  0x40
#define HC_LSTHRESH  0x44
#define HC_RHDESCA   0x48
#define HC_RHSTATUS  0x50
#define HC_RHPORT(n) (0x54 + 4 * (n))
static void a733_phy_say(uintptr_t ohci);

#define PS_CCS   (1u << 0)
#define PS_PES   (1u << 1)
#define PS_PRS   (1u << 4)
#define PS_PPS   (1u << 8)
#define PS_LSDA  (1u << 9)
#define PS_CSC   (1u << 16)
#define PS_PESC  (1u << 17)
#define PS_PRSC  (1u << 20)

typedef struct { volatile uint32_t ctrl, tailp, headp, next; } ed_t;
typedef struct { volatile uint32_t ctrl, cbp, next, be; uint32_t pad[4]; } td_t;

#define TD_SETUP  (0u << 19)
#define TD_OUT    (1u << 19)
#define TD_IN     (2u << 19)
#define TD_DATA0  (2u << 24)
#define TD_DATA1  (3u << 24)
#define TD_CARRY  (0u << 24)
#define TD_NOINT  (7u << 21)
#define TD_ROUND  (1u << 18)
#define TD_CC(t)  (((t)->ctrl >> 28) & 0xF)
#define ED_SKIP   (1u << 14)

#define MAX_HC   4
#define MAX_DEV  16
#define MAX_INT  8
#define MAX_PIPE 8

typedef struct {
    uintptr_t base;
    const char *name;
    int nports;
    uint32_t *hcca;
    ed_t *ctrl_ed;
    ed_t *int_head;
    ed_t *bulk_head;
    td_t *ctrl_td;
    uint8_t *ctrl_buf;
    int port_dev[16];
    int port_tried[16];
    uint64_t port_seen[16];
} hc_t;

typedef struct dev {
    int used, hc, addr, low, mps0;
    int parent, port;
    int is_hub, hub_ports;
    int has_touch;
    uint64_t hub_next_poll;
    int hub_child[8];
    uint16_t vid, pid;
    uint8_t cls;
    uint16_t epmps[32];   // [ep | 16 for IN], from the endpoint descriptors
    char name[48];
} dev_t;

// A bulk endpoint: its ED stays on the bulk list for good, so the data toggle rides along in it.
typedef struct { int used, hc, dev, ep, in, tail, mps; ed_t *ed; td_t *td; } pipe_t;

typedef struct {
    int used, dev, ep, mps, kind;
    int touch;
    ed_t *ed;
    td_t *td[2]; int cur;
    uint8_t *buf;
    uint8_t last[8];
    int krid;
    struct {
        int ok, rid, abs, seen;
        int bo, bn;
        int xo, xs, yo, ys, wo, ws;
        int xmin, xmax, ymin, ymax;
    } m;
    int repeat_key, repeat_ch, repeat_mods; uint64_t repeat_at;
} intr_t;

typedef struct { int off, size, sgn, min, max; } hfield_t;
#define TOUCH_SLOTS 10
typedef struct {
    int used, ids;
    int rid, len;
    int nslot;
    struct { hfield_t tip, range, cid, x, y; } slot[TOUCH_SLOTS];
    hfield_t count;
    int mrid, mlen;
    hfield_t mbtn, mx, my;
    uint8_t buf[256]; int have, want;
    int expect, got;
    int down, cid;
    uint64_t last;
} touch_t;
static touch_t touches[2];

static hc_t hcs[MAX_HC];
static int nhc;
static dev_t devs[MAX_DEV];
static intr_t ints[MAX_INT];
static pipe_t pipes[MAX_PIPE];
static int next_addr = 1;
static int n_kbd, n_mouse, n_touch;
static int mouse_x = 200, mouse_y = 200;
static uint8_t dbg_desc[256]; static int dbg_desc_n;
static uint8_t dbg_tdesc[512]; static int dbg_tdesc_n;
static uint8_t dbg_kdesc[256]; static int dbg_kdesc_n;
static struct { uint8_t kind, n, b[16]; } dbg_rep[32];
static int dbg_rep_i;

static void dbg_report(int kind, const uint8_t *r, int n) {
    int nz = 0;
    for (int i = 0; i < n; i++) nz |= r[i];
    if (!nz) return;
    int k = dbg_rep_i++ & 31;
    dbg_rep[k].kind = (uint8_t)kind; dbg_rep[k].n = (uint8_t)(n > 16 ? 16 : n);
    memcpy(dbg_rep[k].b, r, dbg_rep[k].n);
}

int usbh_keyboards(void) { return n_kbd; }
int usbh_mice(void) { return n_mouse; }
int usbh_touchscreens(void) { return n_touch; }

static inline uint32_t hr(hc_t *h, int r) { return r32(h->base + (uintptr_t)r); }
static inline void hw(hc_t *h, int r, uint32_t v) { w32(h->base + (uintptr_t)r, v); }

static void aim_ed(ed_t *ed, int addr, int ep, int low, int mps) {
    ed->ctrl = (uint32_t)addr | ((uint32_t)ep << 7) | (low ? (1u << 13) : 0) | ((uint32_t)mps << 16);
}

// What the last failed control transfer looked like: 0xF in a TD means the host never got to it
static struct { int n, timeout; uint8_t cc[4]; uint32_t ctl, stat, port, fm; } cfail;

static int control(hc_t *h, int addr, int low, int mps, const uint8_t setup[8], void *data, int len) {
    int in = setup[0] & 0x80;
    td_t *t = h->ctrl_td;
    uint8_t *sb = h->ctrl_buf, *db = h->ctrl_buf + 64;
    if (len > 1024) len = 1024;
    memcpy(sb, setup, 8);
    if (!in && len) memcpy(db, data, (size_t)len);
    int n = 0;
    t[n].ctrl = TD_SETUP | TD_DATA0 | TD_NOINT | (0xFu << 28);
    t[n].cbp = dma_addr(sb); t[n].be = dma_addr(sb) + 7; t[n].next = dma_addr(&t[n + 1]); n++;
    if (len) {
        t[n].ctrl = (in ? TD_IN : TD_OUT) | TD_DATA1 | TD_NOINT | TD_ROUND | (0xFu << 28);
        t[n].cbp = dma_addr(db); t[n].be = dma_addr(db) + (uint32_t)len - 1; t[n].next = dma_addr(&t[n + 1]); n++;
    }
    t[n].ctrl = (in && len ? TD_OUT : TD_IN) | TD_DATA1 | TD_NOINT | (0xFu << 28);
    t[n].cbp = 0; t[n].be = 0; t[n].next = dma_addr(&t[n + 1]); n++;
    t[n].ctrl = 0; t[n].cbp = t[n].be = t[n].next = 0;

    ed_t *ed = h->ctrl_ed;
    aim_ed(ed, addr, 0, low, mps);
    ed->tailp = dma_addr(&t[n]);
    ed->headp = dma_addr(&t[0]);
    dsb();
    hw(h, HC_CMDSTAT, 1u << 1);

    uint64_t until = now_ms() + 500;
    while (now_ms() < until) {
        if ((ed->headp & ~0xFu) == ed->tailp) break;
        if (ed->headp & 1) break;
        __asm__ volatile("yield");
    }
    int ok = (ed->headp & ~0xFu) == ed->tailp && !(ed->headp & 1);
    for (int i = 0; i < n; i++) if (TD_CC(&t[i]) != 0) ok = 0;
    if (!ok) {
        cfail.n = n; cfail.timeout = !(ed->headp & 1) && (ed->headp & ~0xFu) != ed->tailp;
        for (int i = 0; i < n && i < 4; i++) cfail.cc[i] = (uint8_t)TD_CC(&t[i]);
        cfail.ctl = hr(h, HC_CONTROL); cfail.stat = hr(h, HC_INTSTAT); cfail.fm = hr(h, HC_FMNUMBER);
        cfail.port = hr(h, HC_RHPORT(0));
    }
    int got = len;
    if (len && t[1].cbp) got = (int)(t[1].cbp - dma_addr(db));
    ed->headp = ed->tailp = 0;
    aim_ed(ed, 0, 0, 0, 8);
    ed->ctrl |= 1u << 14;
    if (!ok) return -1;
    if (in && got > 0) memcpy(data, db, (size_t)got);
    return got;
}

static int req(dev_t *d, uint8_t type, uint8_t rq, uint16_t val, uint16_t idx, void *data, int len) {
    uint8_t s[8] = { type, rq, (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)idx, (uint8_t)(idx >> 8),
                     (uint8_t)len, (uint8_t)(len >> 8) };
    return control(&hcs[d->hc], d->addr, d->low, d->mps0, s, data, len);
}

static void intr_arm(intr_t *it) {
    td_t *td = it->td[it->cur], *dummy = it->td[it->cur ^ 1];
    dummy->ctrl = 0; dummy->next = 0; dummy->cbp = dummy->be = 0;
    td->ctrl = TD_IN | TD_CARRY | TD_NOINT | TD_ROUND | (0xFu << 28);
    td->cbp = dma_addr(it->buf);
    td->be = dma_addr(it->buf) + (uint32_t)it->mps - 1;
    td->next = dma_addr(dummy);
    dsb();
    it->ed->tailp = dma_addr(dummy);
}

static int intr_add(dev_t *d, int ep, int mps, int kind) {
    for (int i = 0; i < MAX_INT; i++) {
        intr_t *it = &ints[i];
        if (it->used) continue;
        memset(it, 0, sizeof *it);
        it->used = 1; it->dev = (int)(d - devs); it->ep = ep; it->mps = mps > 64 ? 64 : mps; it->kind = kind;
        it->ed = dma_alloc(sizeof(ed_t), 16);
        it->td[0] = dma_alloc(sizeof(td_t), 32);
        it->td[1] = dma_alloc(sizeof(td_t), 32);
        it->buf = dma_alloc(64, 64);
        aim_ed(it->ed, d->addr, ep, d->low, it->mps);
        it->ed->headp = dma_addr(it->td[0]);
        it->cur = 0;
        intr_arm(it);
        hc_t *h = &hcs[d->hc];
        it->ed->next = h->int_head->next;
        dsb();
        h->int_head->next = dma_addr(it->ed);
        return i;
    }
    return -1;
}

static void intr_remove_dev(int dslot) {
    for (int i = 0; i < MAX_INT; i++) {
        intr_t *it = &ints[i];
        if (!it->used || it->dev != dslot) continue;
        hc_t *h = &hcs[devs[dslot].hc];
        it->ed->ctrl |= 1u << 14;
        for (ed_t *p = h->int_head; p; p = p->next ? (ed_t *)(uintptr_t)p->next : 0)
            if (p->next == dma_addr(it->ed)) { p->next = it->ed->next; break; }
        if (it->kind == 1) n_kbd--;
        else if (it->kind == 2) n_mouse--;
        else if (it->kind == 3) {
            touch_t *t = &touches[it->touch];
            if (t->down) input_touch(0, 0, 0, SRC_USB);
            t->used = 0;
            n_touch--;
        }
        it->used = 0;
    }
}

static int hid_mods(uint8_t m) {
    int r = 0;
    if (m & 0x22) r |= MOD_SHIFT;
    if (m & 0x11) r |= MOD_CTRL;
    if (m & 0x44) r |= MOD_ALT;
    if (m & 0x88) r |= MOD_SUPER;
    return r;
}

static void kbd_report(intr_t *it, const uint8_t *r, int n) {
    dbg_report(1, r, n);
    if (it->krid) {
        if (n < 1 || r[0] != it->krid) return;
        r++; n--;
    }
    if (n < 3) return;
    int mods = hid_mods(r[0]);
    if (r[2] == 1) return;
    input_raw_keys(it->last[0], it->last + 2, 6, r[0], r + 2, n - 2 < 6 ? n - 2 : 6);
    int pressed_any = 0;
    for (int i = 2; i < 8 && i < n; i++) {
        uint8_t k = r[i];
        if (k < 4) continue;
        int was = 0;
        for (int j = 2; j < 8; j++) if (it->last[j] == k) was = 1;
        if (was) { pressed_any = 1; continue; }
        int ch, key = input_from_hid(k, mods & MOD_SHIFT, &ch);
        input_key(key, ch, mods, SRC_USB);
        it->repeat_key = key; it->repeat_ch = ch; it->repeat_mods = mods;
        it->repeat_at = now_ms() + 450;
        pressed_any = 1;
    }
    if ((it->last[0] & 0x88) && !(r[0] & 0x88) && !pressed_any) input_key(KEY_SUPER, 0, 0, SRC_USB);
    if (!pressed_any) it->repeat_key = 0;
    memcpy(it->last, r, n < 8 ? (size_t)n : 8);
}

static int hid_bits(const uint8_t *r, int n, int off, int size, int sign) {
    if (size <= 0 || size > 24 || off < 0 || (off + size + 7) / 8 > n) return 0;
    uint32_t v = 0;
    for (int i = 0; i < size; i++) if (r[(off + i) >> 3] >> ((off + i) & 7) & 1) v |= 1u << i;
    if (sign && (v >> (size - 1) & 1)) v |= ~0u << size;
    return (int)v;
}

static int hid_parse_mouse(const uint8_t *d, int len, intr_t *it) {
    int page = 0, lmin = 0, lmax = 0, size = 0, count = 0, rid = 0, bitpos = 0;
    int us[16], nus = 0, umin = 0, umax = 0, have = 0, found = 0;
    memset(&it->m, 0, sizeof it->m);
    for (int i = 0; i < len; ) {
        uint8_t b = d[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = b >> 4;
        int v = 0, sv = 0;
        for (int k = 0; k < sz && i + 1 + k < len; k++) v |= d[i + 1 + k] << (8 * k);
        sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : v;
        i += 1 + sz;
        if (type == 1) {
            if (tag == 0) page = v;
            else if (tag == 1) lmin = sv;
            else if (tag == 2) lmax = (sz == 1 && lmin >= 0) ? v : sv;
            else if (tag == 7) size = v;
            else if (tag == 8) { if (found && v != rid) break; rid = v; bitpos = 0; }
            else if (tag == 9) count = v;
        } else if (type == 2) {
            if (tag == 0 && nus < 16) us[nus++] = v;
            else if (tag == 1) { umin = v; have = 1; }
            else if (tag == 2) umax = v;
        } else if (type == 0) {
            if (tag == 8) {
                int cst = v & 1, rel = v & 4;
                if (!cst) {
                    if (page == 9 && !it->m.bn) { it->m.bo = bitpos; it->m.bn = count > 8 ? 8 : count; }
                    else if (page == 1)
                        for (int f = 0; f < count; f++) {
                            int u = have ? umin + f : f < nus ? us[f] : nus ? us[nus - 1] : 0;
                            int off = bitpos + f * size;
                            if (u == 0x30 && !it->m.xs) { it->m.xo = off; it->m.xs = size; it->m.abs = !rel; it->m.xmin = lmin; it->m.xmax = lmax; found = 1; it->m.rid = rid; }
                            else if (u == 0x31 && !it->m.ys) { it->m.yo = off; it->m.ys = size; it->m.ymin = lmin; it->m.ymax = lmax; }
                            else if (u == 0x38 && !it->m.ws) { it->m.wo = off; it->m.ws = size; }
                        }
                }
                bitpos += count * size;
            }
            nus = 0; have = 0; umin = umax = 0;
        }
    }
    it->m.ok = it->m.xs && it->m.ys && it->m.xs <= 16 && it->m.ys <= 16;
    return it->m.ok;
}

static int hid_parse_kbd(const uint8_t *d, int len, intr_t *it) {
    int page = 0, size = 0, count = 0, rid = 0, bitpos = 0, mods_rid = -1, keys = 0;
    for (int i = 0; i < len; ) {
        uint8_t b = d[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = b >> 4, v = 0;
        for (int k = 0; k < sz && i + 1 + k < len; k++) v |= d[i + 1 + k] << (8 * k);
        i += 1 + sz;
        if (type == 1) {
            if (tag == 0) page = v;
            else if (tag == 7) size = v;
            else if (tag == 8) { rid = v; bitpos = 0; }
            else if (tag == 9) count = v;
        } else if (type == 0 && tag == 8) {
            int cst = v & 1, var = v & 2;
            if (!cst && page == 7 && var && size == 1 && count == 8 && bitpos == 0 && mods_rid < 0) mods_rid = rid;
            else if (!cst && page == 7 && !var && size == 8 && bitpos == 16 && rid == mods_rid) keys = 1;
            bitpos += count * size;
        }
    }
    it->krid = mods_rid > 0 ? mods_rid : 0;
    return mods_rid >= 0 && keys;
}

static void mouse_report(intr_t *it, const uint8_t *r, int n) {
    int dx, dy, wheel = 0, btn;
    dbg_report(2, r, n);
    int parsed = it && it->m.ok;
    if (parsed && it->m.rid) {
        int end = it->m.xo + it->m.xs;
        if (it->m.yo + it->m.ys > end) end = it->m.yo + it->m.ys;
        if (it->m.ws && it->m.wo + it->m.ws > end) end = it->m.wo + it->m.ws;
        if (n < 1 + (end + 7) / 8 || r[0] != it->m.rid) parsed = n >= 3 && n <= 4 && !it->m.seen ? 0 : -1;
        else { r++; n--; it->m.seen = 1; }
        if (parsed < 0) return;
    }
    if (parsed) {
        btn = it->m.bn ? hid_bits(r, n, it->m.bo, it->m.bn, 0) : (n ? r[0] & 7 : 0);
        dx = hid_bits(r, n, it->m.xo, it->m.xs, it->m.xmin < 0);
        dy = hid_bits(r, n, it->m.yo, it->m.ys, it->m.ymin < 0);
        if (it->m.ws) wheel = hid_bits(r, n, it->m.wo, it->m.ws, 1);
        if (it->m.abs) {
            int w = it->m.xmax - it->m.xmin, h = it->m.ymax - it->m.ymin;
            if (w <= 0 || h <= 0) return;
            mouse_x = (dx - it->m.xmin) * scr_w / w;
            mouse_y = (dy - it->m.ymin) * scr_h / h;
            dx = dy = 0;
        }
        btn &= 7;
    } else {
        if (n < 3) return;
        dx = (int8_t)r[1]; dy = (int8_t)r[2]; wheel = n > 3 ? (int8_t)r[3] : 0; btn = r[0] & 7;
    }
    input_raw_mouse(dx, dy, wheel, btn);
    mouse_x += dx; mouse_y += dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x >= scr_w) mouse_x = scr_w - 1;
    if (mouse_y >= scr_h) mouse_y = scr_h - 1;
    input_pointer(mouse_x, mouse_y, btn, wheel > 0 ? 1 : wheel < 0 ? -1 : 0, SRC_USB);
}

void hid_pointer_move(int dx, int dy, int btn, int wheel) {
    input_raw_mouse(dx, dy, wheel, btn & 7);
    mouse_x += dx; mouse_y += dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x >= scr_w) mouse_x = scr_w - 1;
    if (mouse_y >= scr_h) mouse_y = scr_h - 1;
    input_pointer(mouse_x, mouse_y, btn & 7, wheel > 0 ? 1 : wheel < 0 ? -1 : 0, SRC_USB);
}

#define U_X        0x010030u
#define U_Y        0x010031u
#define U_BTN1     0x090001u
#define U_TIP      0x0D0042u
#define U_RANGE    0x0D0032u
#define U_CID      0x0D0051u
#define U_COUNT    0x0D0054u

static int hid_parse_touch(const uint8_t *d, int len, touch_t *t) {
    static uint16_t bits[256];
    struct { int page, lmin, lmax, size, count, rid; } g = { 0 }, stack[4];
    int sp = 0, depth = 0, slot = -1;
    uint32_t us[16], umin = 0, umax = 0, coll[8];
    int nus = 0, ranged = 0;
    memset(bits, 0, sizeof bits);
    memset(t, 0, sizeof *t);
    t->rid = t->mrid = -1;
    for (int i = 0; i < len; ) {
        uint8_t b = d[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? d[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = b >> 4;
        uint32_t v = 0;
        for (int k = 0; k < sz && i + 1 + k < len; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        int sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int)v;
        i += 1 + sz;
        if (type == 1) {
            switch (tag) {
            case 0: g.page = (int)v; break;
            case 1: g.lmin = sv; break;
            case 2: g.lmax = (g.lmin >= 0 && sv < g.lmin) ? (int)v : sv; break;
            case 7: g.size = (int)v; break;
            case 8: g.rid = (int)(v & 0xFF); t->ids = 1; break;
            case 9: g.count = (int)v; break;
            case 10: if (sp < 4) stack[sp++] = g; break;
            case 11: if (sp > 0) g = stack[--sp]; break;
            }
        } else if (type == 2) {
            uint32_t u = sz == 4 ? v : (uint32_t)g.page << 16 | v;
            if (tag == 0 && nus < 16) us[nus++] = u;
            else if (tag == 1) { umin = u; ranged = 1; }
            else if (tag == 2) umax = u;
        } else if (type == 0) {
            if (tag == 0xA) {
                uint32_t u = nus ? us[0] : ranged ? umin : 0;
                if (depth < 8) coll[depth] = u;
                depth++;
                if ((u == 0x0D0022 || u == 0x0D0020) && depth > 1 && slot < 0 && t->nslot < TOUCH_SLOTS)
                    slot = t->nslot++;
            } else if (tag == 0xC) {
                if (depth > 0) depth--;
                if (depth < 8 && (coll[depth] == 0x0D0022 || coll[depth] == 0x0D0020)) slot = -1;
            } else if (tag == 8) {
                uint32_t app = depth ? coll[0] : 0;
                int dig = app == 0x0D0004 || app == 0x0D0001 || app == 0x0D0002;
                int ptr = app == 0x010002 || app == 0x010001;
                int data = !(v & 1), var = v & 2, absol = !(v & 4);
                for (int f = 0; data && var && f < g.count && g.size > 0 && g.size <= 24; f++) {
                    uint32_t u = ranged ? (umin + (uint32_t)f <= umax ? umin + (uint32_t)f : umax)
                                        : f < nus ? us[f] : nus ? us[nus - 1] : 0;
                    hfield_t fl = { bits[g.rid] + f * g.size, g.size, g.lmin < 0, g.lmin, g.lmax };
                    if (dig && (u == U_TIP || u == U_RANGE || u == U_CID || u == U_COUNT ||
                                ((u == U_X || u == U_Y) && absol))) {
                        if (t->rid < 0) t->rid = g.rid;
                        if (g.rid != t->rid) continue;
                        if (u == U_COUNT) { if (!t->count.size) t->count = fl; continue; }
                        int s = slot;
                        if (s < 0) { if (t->nslot > 1) continue; s = 0; if (!t->nslot) t->nslot = 1; }
                        hfield_t *dst = u == U_TIP ? &t->slot[s].tip : u == U_RANGE ? &t->slot[s].range :
                                        u == U_CID ? &t->slot[s].cid : u == U_X ? &t->slot[s].x : &t->slot[s].y;
                        if (!dst->size) *dst = fl;
                    } else if (ptr && (u == U_BTN1 || ((u == U_X || u == U_Y) && absol))) {
                        if (t->mrid < 0) t->mrid = g.rid;
                        if (g.rid != t->mrid) continue;
                        hfield_t *dst = u == U_BTN1 ? &t->mbtn : u == U_X ? &t->mx : &t->my;
                        if (!dst->size) *dst = fl;
                    }
                }
                bits[g.rid] = (uint16_t)(bits[g.rid] + g.size * g.count);
            }
            nus = 0; ranged = 0; umin = umax = 0;
        }
    }
    int k = 0;
    for (int s = 0; s < t->nslot; s++) {
        if (!t->slot[s].x.size || !t->slot[s].y.size || (!t->slot[s].tip.size && !t->slot[s].range.size)) continue;
        if (t->slot[s].x.max <= t->slot[s].x.min || t->slot[s].y.max <= t->slot[s].y.min) continue;
        t->slot[k++] = t->slot[s];
    }
    t->nslot = k;
    if (!k) t->rid = -1;
    if (t->mrid >= 0 && !(t->mbtn.size && t->mx.size && t->my.size && t->mx.max > t->mx.min && t->my.max > t->my.min))
        t->mrid = -1;
    if (t->rid >= 0) t->len = (bits[t->rid] + 7) / 8 + t->ids;
    if (t->mrid >= 0) t->mlen = (bits[t->mrid] + 7) / 8 + t->ids;
    if (!t->ids && t->rid >= 0) t->mrid = -1;
    return t->rid >= 0;
}

static int hval(const uint8_t *r, int n, const hfield_t *f) { return hid_bits(r, n, f->off, f->size, f->sgn); }

static int touch_scale(int v, const hfield_t *f, int span) {
    long w = (long)f->max - f->min;
    long p = w > 0 ? ((long)v - f->min) * (span - 1) / w : 0;
    return p < 0 ? 0 : p >= span ? span - 1 : (int)p;
}

static void touch_report(intr_t *it, const uint8_t *r, int n) {
    touch_t *t = &touches[it->touch];
    if (t->have) {
        int k = t->want - t->have;
        if (k > n) k = n;
        memcpy(t->buf + t->have, r, (size_t)k);
        t->have += k;
        if (t->have < t->want) { if (n < it->mps) t->have = 0; return; }
        r = t->buf; n = t->have; t->have = 0;
    } else if (n == it->mps && n >= 1) {
        int want = !t->ids ? t->len : r[0] == t->rid ? t->len : r[0] == t->mrid ? t->mlen : 0;
        if (want > n && want <= (int)sizeof t->buf) {
            memcpy(t->buf, r, (size_t)n); t->have = n; t->want = want;
            return;
        }
    }
    dbg_report(3, r, n);
    if (n < 1) return;
    const uint8_t *p = r + t->ids;
    int pn = n - t->ids;
    int is_touch = t->rid >= 0 && (!t->ids || r[0] == t->rid);
    int is_mouse = !is_touch && t->mrid >= 0 && r[0] == t->mrid;
    t->last = now_ms();
    if (is_mouse) {
        int down = hval(p, pn, &t->mbtn) & 1;
        if (!down && !t->down) return;
        t->down = down;
        input_touch(touch_scale(hval(p, pn, &t->mx), &t->mx, scr_w), touch_scale(hval(p, pn, &t->my), &t->my, scr_h),
                    down, SRC_USB);
        return;
    }
    if (!is_touch) return;
    int nvalid = t->nslot;
    if (t->count.size) {
        int c = hval(p, pn, &t->count);
        if (c > 0) { t->expect = c; t->got = 0; }
        else if (t->got >= t->expect) t->got = 0;
        int left = t->expect - t->got;
        if (left < nvalid) nvalid = left < 0 ? 0 : left;
        t->got += nvalid;
    }
    for (int i = 0; i < nvalid; i++) {
        const hfield_t *tip_f = t->slot[i].tip.size ? &t->slot[i].tip : &t->slot[i].range;
        int tip = hval(p, pn, tip_f) & 1;
        int inr = t->slot[i].range.size ? hval(p, pn, &t->slot[i].range) & 1 : 1;
        int cid = t->slot[i].cid.size ? hval(p, pn, &t->slot[i].cid) : i;
        if (!tip && !inr && !t->count.size) continue;
        if (t->down ? cid != t->cid : !tip) continue;
        t->down = tip; t->cid = cid;
        input_touch(touch_scale(hval(p, pn, &t->slot[i].x), &t->slot[i].x, scr_w),
                    touch_scale(hval(p, pn, &t->slot[i].y), &t->slot[i].y, scr_h), tip, SRC_USB);
        break;
    }
}

static void touch_tick(intr_t *it) {
    touch_t *t = &touches[it->touch];
    if (!t->down) return;
    if (now_ms() - t->last > 1500) { t->down = 0; input_touch(0, 0, 0, SRC_USB); return; }
    input_touch_tick();
}

static int touch_new(const uint8_t *d, int len) {
    for (int i = 0; i < (int)(sizeof touches / sizeof touches[0]); i++) {
        if (touches[i].used) continue;
        if (!hid_parse_touch(d, len, &touches[i])) return -1;
        touches[i].used = 1;
        return i;
    }
    return -1;
}

const char *usbh_touch_name(void) {
    for (int i = 0; i < MAX_INT; i++)
        if (ints[i].used && ints[i].kind == 3) return devs[ints[i].dev].name;
    return 0;
}

static void intr_poll(void) {
    for (int i = 0; i < MAX_INT; i++) {
        intr_t *it = &ints[i];
        if (!it->used) continue;
        td_t *td = it->td[it->cur];
        int cc = (int)TD_CC(td);
        if (cc != 0xF) {
            int n = it->mps;
            if (td->cbp) n = (int)(td->cbp - dma_addr(it->buf));
            if (cc == 0 || cc == 9) {
                if (it->kind == 1) kbd_report(it, it->buf, n);
                else if (it->kind == 2) mouse_report(it, it->buf, n);
                else if (it->kind == 3) touch_report(it, it->buf, n);
            }
            if (it->ed->headp & 1) it->ed->headp &= ~1u;
            it->cur ^= 1;
            intr_arm(it);
        }
        if (it->kind == 3) touch_tick(it);
        if (it->kind == 1 && it->repeat_key && now_ms() >= it->repeat_at) {
            input_key(it->repeat_key, it->repeat_ch, it->repeat_mods, SRC_USB);
            it->repeat_at = now_ms() + 33;
        }
    }
}

static void dev_free(int slot);

// For usbaudio.c: control requests, the frame counter, and an isochronous OUT ED at the end of the periodic list.
int usbh_ctrl(int slot, uint8_t type, uint8_t rq, uint16_t val, uint16_t idx, void *data, int len) {
    if (slot < 0 || slot >= MAX_DEV || !devs[slot].used) return -1;
    return req(&devs[slot], type, rq, val, idx, data, len);
}

int usbh_frame(int slot) { return (int)(hr(&hcs[devs[slot].hc], HC_FMNUMBER) & 0xFFFF); }

void usbh_iso_link(int slot, void *p, int ep, int mps, int on) {
    dev_t *d = &devs[slot];
    hc_t *h = &hcs[d->hc];
    ed_t *ed = p, *q = h->int_head;
    if (on) {
        ed->ctrl = (uint32_t)d->addr | ((uint32_t)ep << 7) | (1u << 11) | (d->low ? 1u << 13 : 0) | (1u << 15)
                 | ((uint32_t)mps << 16);
        ed->next = 0;
        while (q->next && q->next != dma_addr(ed)) q = (ed_t *)(uintptr_t)q->next;
        dsb();
        q->next = dma_addr(ed);
        hw(h, HC_CONTROL, hr(h, HC_CONTROL) | (1u << 3));
        return;
    }
    ed->ctrl |= 1u << 14;
    delay_ms(2);
    for (; q->next; q = (ed_t *)(uintptr_t)q->next)
        if (q->next == dma_addr(ed)) { q->next = ed->next; break; }
    delay_ms(2);
}

// Bulk, for usbstor.c. One TD covers two 4 KB pages at most, so a 64 KB bounce is eight of them.
// Each pipe keeps a dummy TD at its tail: new work fills the dummy and only tailp moves, so headp
// stays the HC's alone (QEMU writes it back even for idle EDs, and would undo ours).
#define BULK_TD   8192
#define BULK_MAX  (8 * BULK_TD)
#define PIPE_TDS  16
static uint8_t *bbuf;
static int bulk_busy;
static struct { uint32_t xfers, stalls, errs, timeouts, last_cc; } bst;

static pipe_t *pipe_get(int slot, int ep, int in) {
    dev_t *d = &devs[slot];
    pipe_t *p = 0;
    for (int i = 0; i < MAX_PIPE; i++)
        if (pipes[i].used && pipes[i].dev == slot && pipes[i].ep == ep && pipes[i].in == in) return &pipes[i];
    // an idle ED already on this controller's list, or else a fresh one, which joins it for good
    for (int i = 0; i < MAX_PIPE && !p; i++) if (!pipes[i].used && pipes[i].ed && pipes[i].hc == d->hc) p = &pipes[i];
    for (int i = 0; i < MAX_PIPE && !p; i++) if (!pipes[i].ed) p = &pipes[i];
    if (!p) return 0;
    if (!p->ed) {
        hc_t *h = &hcs[d->hc];
        p->ed = dma_alloc(sizeof(ed_t), 16);
        p->td = dma_alloc(PIPE_TDS * sizeof(td_t), 32);
        p->ed->ctrl = ED_SKIP;
        p->hc = d->hc;
        p->ed->next = h->bulk_head->next;
        dsb();
        h->bulk_head->next = dma_addr(p->ed);
    }
    int mps = d->epmps[(ep & 15) | (in ? 16 : 0)];
    if (!mps) mps = 64;
    p->used = 1; p->dev = slot; p->ep = ep; p->in = in; p->tail = 0; p->mps = mps;
    memset((void *)p->td, 0, PIPE_TDS * sizeof(td_t));
    p->ed->tailp = p->ed->headp = dma_addr(&p->td[0]);   // still skipped, so nobody's looking
    uint32_t ctrl = (uint32_t)d->addr | ((uint32_t)ep << 7) | (d->low ? 1u << 13 : 0) | ((uint32_t)mps << 16);
    p->ed->ctrl = ctrl | ED_SKIP;
    dsb();
    p->ed->ctrl = ctrl;
    return p;
}

static void pipes_drop(int slot) {
    for (int i = 0; i < MAX_PIPE; i++) {
        pipe_t *p = &pipes[i];
        if (!p->used || p->dev != slot) continue;
        p->ed->ctrl |= ED_SKIP;
        p->used = 0;
    }
}

// Only for an ED that's halted or skipped: the HC won't touch it then.
static void pipe_rewind(pipe_t *p, uint32_t carry) {
    p->ed->headp = p->ed->tailp | carry;
}

// Runs one chain of up to eight TDs out of bbuf. Returns bytes moved, -2 for a STALL, -1 for the rest.
static int bulk_run(pipe_t *p, int in, int n) {
    hc_t *h = &hcs[p->hc];
    ed_t *ed = p->ed;
    int nt = n ? (n + BULK_TD - 1) / BULK_TD : 1, t0 = p->tail, nd = (t0 + nt) % PIPE_TDS;
    td_t *dummy = &p->td[nd];
    dummy->ctrl = 0; dummy->cbp = dummy->be = dummy->next = 0;
    for (int i = 0; i < nt; i++) {
        td_t *t = &p->td[(t0 + i) % PIPE_TDS];
        int sz = n - i * BULK_TD < BULK_TD ? n - i * BULK_TD : BULK_TD;
        // only the last IN TD may come up short; a short one earlier halts the ED and we tidy up below
        t->cbp = sz ? dma_addr(bbuf + i * BULK_TD) : 0;
        t->be = sz ? t->cbp + (uint32_t)sz - 1 : 0;
        t->next = dma_addr(&p->td[(t0 + i + 1) % PIPE_TDS]);
        t->ctrl = (in ? TD_IN : TD_OUT) | TD_CARRY | TD_NOINT | (in && i == nt - 1 ? TD_ROUND : 0) | (0xFu << 28);
    }
    dsb();
    ed->tailp = dma_addr(dummy);
    p->tail = nd;
    dsb();
    hw(h, HC_CMDSTAT, 1u << 2);
    bst.xfers++;

    // slow flash can sit on a write for a good while, so the patience grows with the size
    uint64_t until = now_ms() + 3000 + (uint64_t)n / 16;
    while ((ed->headp & ~0xFu) != ed->tailp && !(ed->headp & 1)) {
        if (now_ms() > until) break;
        sound_pump();
        __asm__ volatile("yield");
    }
    int halted = ed->headp & 1, idle = (ed->headp & ~0xFu) == ed->tailp;
    if (!halted && !idle) {
        ed->ctrl |= ED_SKIP;
        delay_ms(2);   // a frame or two, so the HC lets go of the TD
        pipe_rewind(p, 0);
        ed->ctrl &= ~ED_SKIP;
        bst.timeouts++;
        return -1;
    }
    int got = 0, cc = 0;
    for (int i = 0; i < nt; i++) {
        td_t *t = &p->td[(t0 + i) % PIPE_TDS];
        int c = (int)TD_CC(t);
        if (c >= 0xE) break;
        uint32_t start = dma_addr(bbuf + i * BULK_TD);
        int sz = n - i * BULK_TD < BULK_TD ? n - i * BULK_TD : BULK_TD;
        got += t->cbp ? (int)(t->cbp - start) : sz;
        if (c == 9 || (c == 0 && t->cbp)) break;   // a short packet: the device is done
        if (c) { cc = c; break; }
    }
    if (halted) pipe_rewind(p, cc == 4 ? 0 : ed->headp & 2);   // a STALL means the device starts over at DATA0
    if (cc == 4) {
        bst.stalls++;
        usbh_ctrl(p->dev, 0x02, 1, 0, (uint16_t)(p->ep | (in ? 0x80 : 0)), 0, 0);   // CLEAR_FEATURE(ENDPOINT_HALT)
        return USBH_STALL;
    }
    if (cc) { bst.errs++; bst.last_cc = (uint32_t)cc; return -1; }
    return got;
}

int usbh_bulk(int slot, int ep, int dir, void *buf, int len) {
    if (slot < 0 || slot >= MAX_DEV || !devs[slot].used || len < 0 || bulk_busy) return -1;
    if (!bbuf) bbuf = dma_alloc(BULK_MAX, 4096);
    pipe_t *p = pipe_get(slot, ep & 15, dir != 0);
    if (!p) return -1;
    // QEMU's OHCI calls it a runaway loop (and dies) past 33 packets in one ED visit, and it sends OUT
    // a packet at a time, so there OUT goes 32 packets per helping. Real silicon takes the full 64 KB.
    int most = !dir && g_plat == PLAT_QEMU ? 32 * p->mps : BULK_MAX;
    bulk_busy = 1;
    int done = 0, r = 0;
    do {
        int n = len - done > most ? most : len - done;
        if (!dir && n) memcpy(bbuf, (uint8_t *)buf + done, (size_t)n);
        r = bulk_run(p, dir != 0, n);
        if (r < 0) break;
        if (dir && r) memcpy((uint8_t *)buf + done, bbuf, (size_t)r);
        done += r;
        if (r < n) break;
    } while (done < len);
    bulk_busy = 0;
    return r < 0 ? r : done;
}

// After a reset or a STALL the device's toggle is back at DATA0; ours follows.
int usbh_clear_halt(int slot, int ep, int dir) {
    if (slot < 0 || slot >= MAX_DEV || !devs[slot].used) return -1;
    for (int i = 0; i < MAX_PIPE; i++) {
        pipe_t *p = &pipes[i];
        if (!p->used || p->dev != slot || p->ep != (ep & 15) || p->in != (dir != 0)) continue;
        p->ed->ctrl |= ED_SKIP;
        dsb();
        pipe_rewind(p, 0);
        dsb();
        p->ed->ctrl &= ~ED_SKIP;
    }
    return usbh_ctrl(slot, 0x02, 1, 0, (uint16_t)((ep & 15) | (dir ? 0x80 : 0)), 0, 0);
}

static int enumerate(int hc, int low, int parent, int port) {
    int slot = -1;
    for (int i = 0; i < MAX_DEV; i++) if (!devs[i].used) { slot = i; break; }
    if (slot < 0 || next_addr > 127) return -1;
    dev_t *d = &devs[slot];
    memset(d, 0, sizeof *d);
    d->used = 1; d->hc = hc; d->addr = 0; d->low = low; d->mps0 = 8;
    d->parent = parent; d->port = port;
    for (int i = 0; i < 8; i++) d->hub_child[i] = -1;

    static uint8_t desc[1024];
    if (req(d, 0x80, 6, 0x0100, 0, desc, 8) < 8) { delay_ms(20); if (req(d, 0x80, 6, 0x0100, 0, desc, 8) < 8) goto fail; }
    d->mps0 = desc[7] ? desc[7] : 8;
    int addr = next_addr++;
    if (req(d, 0x00, 5, (uint16_t)addr, 0, 0, 0) < 0) goto fail;
    d->addr = addr;
    delay_ms(5);
    if (req(d, 0x80, 6, 0x0100, 0, desc, 18) < 18) goto fail;
    d->vid = (uint16_t)(desc[8] | desc[9] << 8); d->pid = (uint16_t)(desc[10] | desc[11] << 8);
    d->cls = desc[4];
    int iprod = desc[15];
    if (req(d, 0x80, 6, 0x0200, 0, desc, 9) < 9) goto fail;
    int total = desc[2] | desc[3] << 8;
    if (total > (int)sizeof desc) total = (int)sizeof desc;
    if (req(d, 0x80, 6, 0x0200, 0, desc, total) < total) goto fail;
    int cfgval = desc[5];

    devid_usb_name(d->vid, d->pid, d->name, sizeof d->name);  // usb.ids, until the device names itself
    if (iprod) {
        uint8_t s[96];
        int n = req(d, 0x80, 6, (uint16_t)(0x0300 | iprod), 0x0409, s, sizeof s);
        if (n > 2) {
            int k = 0;
            for (int i = 2; i + 1 < n && i + 1 < s[0] && k < (int)sizeof d->name - 1; i += 2)
                d->name[k++] = (s[i] >= 32 && s[i] < 127 && !s[i + 1]) ? (char)s[i] : '?';
            d->name[k] = 0;
        }
    }
    if (req(d, 0x00, 9, (uint16_t)cfgval, 0, 0, 0) < 0) goto fail;

    int cur_if = -1, cur_cls = 0, cur_proto = 0, hid_kind = 0, drives = 0, hid_len = 0;
    for (int o = 0; o + 2 <= total && desc[o] >= 2; o += desc[o]) {
        uint8_t *x = desc + o;
        if (x[1] == 5 && x[0] >= 7) d->epmps[(x[2] & 15) | (x[2] & 0x80 ? 16 : 0)] = (uint16_t)(x[4] | (x[5] & 7) << 8);
        if (x[1] == 4) {
            cur_if = x[2]; cur_cls = x[5]; cur_proto = x[7];
            hid_kind = 0; hid_len = 0;
            if (cur_cls == 3 && (cur_proto == 1 || cur_proto == 2)) {
                hid_kind = cur_proto;
            } else if (cur_cls == 3 && cur_proto == 0) {
                hid_kind = 3;
            }
            if (cur_cls == 9) d->is_hub = 1;
        } else if (x[1] == 0x21 && x[0] >= 9) {
            hid_len = x[7] | x[8] << 8;
        } else if (x[1] == 5 && hid_kind == 3 && (x[2] & 0x80) && (x[3] & 3) == 3) {
            static uint8_t td[1024];
            int mps = x[4] | (x[5] & 7) << 8;
            int got = hid_len > 0 ? req(d, 0x81, 6, 0x2200, (uint16_t)cur_if, td, hid_len > 1024 ? 1024 : hid_len) : -1;
            int ti = got > 0 ? touch_new(td, got) : -1;
            int ii = ti >= 0 ? intr_add(d, x[2] & 0x0F, mps, 3) : -1;
            if (ti >= 0 && ii < 0) touches[ti].used = 0;
            if (ii >= 0) {
                touch_t *t = &touches[ti];
                ints[ii].touch = ti;
                dbg_tdesc_n = got > (int)sizeof dbg_tdesc ? (int)sizeof dbg_tdesc : got;
                memcpy(dbg_tdesc, td, (size_t)dbg_tdesc_n);
                req(d, 0x21, 0x0A, 0, (uint16_t)cur_if, 0, 0);
                n_touch++; drives = 1; d->has_touch = 1;
                kprintf("[usb] %s: touchscreen on %s%s port %d: %d finger%s, x %d..%d, y %d..%d, report %d (%d bytes)%s%s\n",
                        d->name, hcs[hc].name, parent >= 0 ? " hub" : "", port + 1, t->nslot, t->nslot == 1 ? "" : "s",
                        t->slot[0].x.min, t->slot[0].x.max, t->slot[0].y.min, t->slot[0].y.max, t->rid, t->len,
                        t->count.size ? ", contact count" : "", t->mrid >= 0 ? ", mouse mode too" : "");
                shell_toast("Touchscreen connected", d->name);
            } else if (got > 0) {
                kprintf("[usb] %s: interface %d is HID but not a touchscreen (%d-byte descriptor)\n", d->name, cur_if, got);
            }
            hid_kind = 0;
        } else if (x[1] == 5 && hid_kind && (x[2] & 0x80) && (x[3] & 3) == 3) {
            int mps = x[4] | (x[5] & 7) << 8;
            int ii = intr_add(d, x[2] & 0x0F, mps, hid_kind);
            if (ii >= 0) {
                static uint8_t rd[512];
                int got = hid_len > 0 ? req(d, 0x81, 6, 0x2200, (uint16_t)cur_if, rd, hid_len > 512 ? 512 : hid_len) : -1;
                int ok = got > 0 && (hid_kind == 2 ? hid_parse_mouse(rd, got, &ints[ii]) : hid_parse_kbd(rd, got, &ints[ii]));
                if (got > 0 && hid_kind == 2) { dbg_desc_n = got > 256 ? 256 : got; memcpy(dbg_desc, rd, (size_t)dbg_desc_n); }
                if (got > 0 && hid_kind == 1) { dbg_kdesc_n = got > 256 ? 256 : got; memcpy(dbg_kdesc, rd, (size_t)dbg_kdesc_n); }
                if (!ok) req(d, 0x21, 0x0B, 0, (uint16_t)cur_if, 0, 0);
                req(d, 0x21, 0x0A, 0, (uint16_t)cur_if, 0, 0);
                if (ok && hid_kind == 2)
                    kprintf("[usb] mouse report: x %d@%d y %d@%d id %d%s\n", ints[ii].m.xs, ints[ii].m.xo,
                            ints[ii].m.ys, ints[ii].m.yo, ints[ii].m.rid, ints[ii].m.abs ? " absolute" : "");
                if (ok && hid_kind == 1) kprintf("[usb] keyboard report: id %d\n", ints[ii].krid);
                if (!ok) kprintf("[usb] %s layout not readable: boot protocol\n", hid_kind == 1 ? "keyboard" : "mouse");
            }
            if (ii >= 0) {
                if (hid_kind == 1) n_kbd++; else n_mouse++;
                drives = 1;
                kprintf("[usb] %s: %s on %s%s port %d\n", d->name, hid_kind == 1 ? "keyboard" : "mouse",
                        hcs[hc].name, parent >= 0 ? " hub" : "", port + 1);
                shell_toast(hid_kind == 1 ? "Keyboard connected" : "Mouse connected", d->name);
            }
            hid_kind = 0;
        }
    }
    if (uac_probe(slot, d->name, desc, total)) drives = 1;
    if (usbstor_probe(slot, d->name, desc, total)) drives = 1;
    for (int i = 0; d->has_touch && i < MAX_INT; i++)
        if (ints[i].used && ints[i].dev == slot && ints[i].kind == 2) { ints[i].kind = 4; n_mouse--; }
    if (d->is_hub) {
        uint8_t hd[16];
        if (req(d, 0xA0, 6, 0x2900, 0, hd, 9) >= 3) {
            d->hub_ports = hd[2] > 8 ? 8 : hd[2];
            for (int p = 1; p <= d->hub_ports; p++) req(d, 0x23, 3, 8, (uint16_t)p, 0, 0);
            delay_ms(hd[5] * 2 + 20);
            kprintf("[usb] %s: hub with %d ports on %s port %d\n", d->name, d->hub_ports, hcs[hc].name, port + 1);
        }
        d->hub_next_poll = now_ms();
    } else if (!drives) {
        int cls = d->cls ? d->cls : cur_cls;
        const char *cn = devid_usb_class((uint8_t)cls, 0xFF, 0xFF);
        kprintf("[usb] %s: class %02x (%s), not something Mini drives\n", d->name, cls, cn ? cn : "vendor specific");
    }
    return slot;
fail:
    kprintf("[usb] a device on %s port %d did not enumerate (%s speed; last try %s, TD codes %x %x %x; "
            "control %08x intstat %08x frame %08x port %08x)\n", hcs[hc].name, port + 1, low ? "low" : "full",
            cfail.timeout ? "timed out" : "failed", cfail.cc[0], cfail.cc[1], cfail.n > 2 ? cfail.cc[2] : 0,
            cfail.ctl, cfail.stat, cfail.fm, cfail.port);
    if (g_plat == PLAT_A733) a733_phy_say(hcs[hc].base);
    d->used = 0;
    return -1;
}

static void dev_free(int slot) {
    if (slot < 0 || !devs[slot].used) return;
    dev_t *d = &devs[slot];
    for (int i = 0; i < 8; i++) if (d->hub_child[i] >= 0) dev_free(d->hub_child[i]);
    uac_gone(slot);
    usbstor_gone(slot);
    pipes_drop(slot);
    intr_remove_dev(slot);
    kprintf("[usb] %s unplugged\n", d->name);
    d->used = 0;
}

static void hub_poll(int slot) {
    dev_t *h = &devs[slot];
    if (now_ms() < h->hub_next_poll) return;
    h->hub_next_poll = now_ms() + 250;
    for (int p = 1; p <= h->hub_ports; p++) {
        uint8_t st[4];
        if (req(h, 0xA3, 0, 0, (uint16_t)p, st, 4) < 4) continue;
        uint16_t status = (uint16_t)(st[0] | st[1] << 8), change = (uint16_t)(st[2] | st[3] << 8);
        if (!(change & 1)) continue;
        req(h, 0x23, 1, 16, (uint16_t)p, 0, 0);
        if (h->hub_child[p - 1] >= 0) { dev_free(h->hub_child[p - 1]); h->hub_child[p - 1] = -1; }
        if (!(status & 1)) continue;
        delay_ms(100);
        req(h, 0x23, 3, 4, (uint16_t)p, 0, 0);
        for (int t = 0; t < 50; t++) {
            delay_ms(10);
            if (req(h, 0xA3, 0, 0, (uint16_t)p, st, 4) == 4 && (st[2] & 0x10)) break;
        }
        req(h, 0x23, 1, 20, (uint16_t)p, 0, 0);
        status = (uint16_t)(st[0] | st[1] << 8);
        delay_ms(20);
        h->hub_child[p - 1] = enumerate(h->hc, (status >> 9) & 1, slot, p - 1);
    }
}

static void root_poll(int hci) {
    hc_t *h = &hcs[hci];
    for (int p = 0; p < h->nports; p++) {
        uint32_t ps = hr(h, HC_RHPORT(p));
        int fresh = (ps & PS_CCS) && h->port_dev[p] < 0 && !h->port_tried[p];
        if (!(ps & PS_CSC) && !fresh) continue;
        h->port_tried[p] = 1;
        hw(h, HC_RHPORT(p), PS_CSC);
        if (ps & PS_CSC)
            kprintf("[usb] %s port %d: %s\n", h->name, p + 1, ps & PS_CCS ? "something plugged in" : "pulled out");
        if (h->port_dev[p] >= 0) { dev_free(h->port_dev[p]); h->port_dev[p] = -1; }
        if (!(ps & PS_CCS)) { h->port_tried[p] = 0; continue; }
        delay_ms(100);
        hw(h, HC_RHPORT(p), PS_PRS);
        for (int t = 0; t < 50 && !(hr(h, HC_RHPORT(p)) & PS_PRSC); t++) delay_ms(2);
        hw(h, HC_RHPORT(p), PS_PRSC);
        delay_ms(20);
        ps = hr(h, HC_RHPORT(p));
        if (!(ps & PS_PES)) { kprintf("[usb] %s port %d would not enable\n", h->name, p + 1); continue; }
        h->port_dev[p] = enumerate(hci, (ps & PS_LSDA) != 0, -1, p);
    }
}

static int hc_start(uintptr_t base, const char *name) {
    if (nhc >= MAX_HC) return -1;
    hc_t *h = &hcs[nhc];
    memset(h, 0, sizeof *h);
    h->base = base; h->name = name;
    for (int i = 0; i < 16; i++) h->port_dev[i] = -1;
    if ((hr(h, 0x00) & 0xFF) != 0x10) { kprintf("[usb] %s: no OHCI here (rev %x)\n", name, hr(h, 0)); return -1; }

    h->hcca = dma_alloc(256, 256);
    h->ctrl_ed = dma_alloc(sizeof(ed_t), 16);
    h->int_head = dma_alloc(sizeof(ed_t), 16);
    h->bulk_head = dma_alloc(sizeof(ed_t), 16);
    h->ctrl_td = dma_alloc(8 * sizeof(td_t), 32);
    h->ctrl_buf = dma_alloc(64 + 1024, 64);
    h->ctrl_ed->ctrl = 1u << 14;
    h->int_head->ctrl = 1u << 14;
    h->bulk_head->ctrl = ED_SKIP;
    for (int i = 0; i < 32; i++) h->hcca[i] = dma_addr(h->int_head);

    hw(h, HC_CMDSTAT, 1);
    for (int i = 0; i < 1000 && (hr(h, HC_CMDSTAT) & 1); i++) delay_us(10);
    hw(h, HC_FMINTERVAL, 0xA7782EDFu);
    hw(h, HC_PERSTART, 0x2A2F);
    hw(h, HC_LSTHRESH, 0x628);
    hw(h, HC_HCCA, dma_addr(h->hcca));
    hw(h, HC_CTRLHEAD, dma_addr(h->ctrl_ed));
    hw(h, HC_BULKHEAD, dma_addr(h->bulk_head));
    hw(h, HC_INTDIS, 0xFFFFFFFFu);
    hw(h, HC_CONTROL, (2u << 6) | (1u << 5) | (1u << 4) | (1u << 2) | 3u);
    hw(h, HC_RHSTATUS, 1u << 16);
    h->nports = (int)(hr(h, HC_RHDESCA) & 0xFF);
    if (h->nports > 15) h->nports = 15;
    for (int p = 0; p < h->nports; p++) hw(h, HC_RHPORT(p), PS_PPS);
    delay_ms(((hr(h, HC_RHDESCA) >> 24) & 0xFF) * 2 + 20);
    kprintf("[usb] %s: OHCI, %d port%s\n", name, h->nports, h->nports == 1 ? "" : "s");
    nhc++;
    return 0;
}

#define CCU 0x03001000u
static const uintptr_t ohci_base[4] = { 0x05101400u, 0x05200400u, 0x05310400u, 0x05311400u };
static const uintptr_t ehci_base[4] = { 0x05101000u, 0x05200000u, 0x05310000u, 0x05311000u };
static const uintptr_t pmu_base[4]  = { 0x05101800u, 0x05200800u, 0x05310800u, 0x05311800u };
void h6_gpio_out(int bank, int pin, int val);

static void h618_port_up(int n) {
    set32(CCU + 0xA70 + 4u * (uint32_t)n, (1u << 29) | (1u << 30) | (1u << 31));
    set32(CCU + 0xA8C, (1u << n) | (1u << (4 + n)));
    set32(CCU + 0xA8C, (1u << (16 + n)) | (1u << (20 + n)));
    if (n != 2) {
        set32(CCU + 0xA78, (1u << 29) | (1u << 30));
        set32(CCU + 0xA8C, 1u << 6);
        clr32(pmu_base[2] + 0x10, 1u << 3);
    }
    delay_us(100);
    clr32(pmu_base[n] + 0x10, 1u << 3);
    set32(pmu_base[n], (1u << 10) | (1u << 9) | (1u << 8) | 1u);
    uintptr_t op = ehci_base[n] + (r32(ehci_base[n]) & 0xFF);
    w32(op + 0x00, 1u << 1);
    for (int i = 0; i < 1000 && (r32(op) & 2); i++) delay_us(10);
    w32(op + 0x40, 0);
}

// The A733's two USB 2.0 hosts. The blue USB 3.0 port is a DWC3, which Mini can't drive yet.
#define A7_CCU    0x02002000u
#define A7_USBPHY 0x04100400u
static const uintptr_t a7_ohci[2] = { 0x04101400u, 0x04200400u };
static const uintptr_t a7_ehci[2] = { 0x04101000u, 0x04200000u };
static const uintptr_t a7_pmu[2]  = { 0x04101800u, 0x04200800u };

static uint32_t a7_gates0[3], a7_clk0[2], a7_tune0[2];

// The hosts reach RAM through the "MSI lite 2" bridge, and two of the gates on the way
// only listen to a write that carries their key (Allwinner's ccu-sun60iw2.c)
static void a733_usb_bus(void) {
    a7_gates0[0] = r32(A7_CCU + 0x5C0); a7_gates0[1] = r32(A7_CCU + 0x5E0); a7_gates0[2] = r32(A7_CCU + 0x5A4);
    a733_gate_on(0x5C0, 0x010000FFu, 1u << 9);    // usb-sys-ahb
    a733_gate_on(0x5E0, 0x41055800u, 1u << 31);   // msilite2-mbus
    set32(A7_CCU + 0x5A4, (1u << 16) | (1u << 17));
    set32(A7_CCU + 0x5A4, 1u);
    w32(A7_CCU + 0x1340, (r32(A7_CCU + 0x1340) & ~(7u << 24)) | (1u << 31));   // the PHYs' 24 MHz
}

static void a733_port_up(int n) {
    uintptr_t clk = A7_CCU + 0x1300 + 8u * (uint32_t)n, bus = A7_CCU + 0x1304 + 8u * (uint32_t)n;
    a7_clk0[n] = r32(clk);
    // Allwinner's order, which its own driver says decides whether a port enumerates on these
    // chips: the PHY stays in reset until the controller is clocked and the PHY powered up
    clr32(clk, 1u << 30);
    delay_us(10);
    set32(bus, (1u << 16) | (1u << 20));
    set32(bus, (1u << 0) | (1u << 4));
    // bit 29 gates the PHY's clock on the H616 and A523; Allwinner's A733 list leaves it out
    w32(clk, (r32(clk) & ~(3u << 24)) | (1u << 29) | (1u << 31));
    delay_us(10);
    // only the first PHY has its control here, as mainline's A523 driver has it
    if (n == 0) {
        w32(A7_USBPHY + 0x10, (r32(A7_USBPHY + 0x10) | (1u << 5)) & ~(1u << 3));
        clr32(A7_USBPHY + 0x20, 1u);
    }
    clr32(a7_pmu[n] + 0x10, 1u << 3);
    set32(clk, 1u << 30);
    delay_us(100);
    // Orange Pi's DT gives both ports phy_range 0x188, which its driver turns into this
    // transmit tuning (voltage 8, rise 0, pre-emphasis 1, resistance 2)
    a7_tune0[n] = r32(a7_pmu[n] + 0x18);
    w32(a7_pmu[n] + 0x18, (a7_tune0[n] & ~0xF3Fu) | 0x806u);
    // the A733's own set: OHCI bulk-out bypass, INCR16 (not INCR8), INCR4, INCRX align, UTMI
    set32(a7_pmu[n], (1u << 15) | (1u << 11) | (1u << 9) | (1u << 8) | 1u);
    uintptr_t op = a7_ehci[n] + (r32(a7_ehci[n]) & 0xFF);
    w32(op + 0x00, 1u << 1);
    for (int i = 0; i < 1000 && (r32(op) & 2); i++) delay_us(10);
    w32(op + 0x40, 0);
}

static void a733_phy_say(uintptr_t ohci) {
    static const char *const ls[] = { "SE0 (nothing there)", "K (low speed?)", "J (full speed)", "both high (?)" };
    for (int k = 0; k < 2; k++) if (ohci == a7_ohci[k]) {
        uintptr_t op = a7_ehci[k] + (r32(a7_ehci[k]) & 0xFF);
        uint32_t ps = r32(op + 0x44);
        kprintf("[usb] usb%d's PHY: ctl %08x tune %08x, clock %08x; EHCI sees portsc %08x, lines %s\n", k,
                r32(a7_pmu[k] + 0x10), r32(a7_pmu[k] + 0x18), r32(A7_CCU + 0x1300 + 8u * (uint32_t)k), ps,
                ls[(ps >> 10) & 3]);
    }
}

// Where an OHCI is in time, in ticks of its 12 MHz: frames done, plus how far into this one
static uint64_t ohci_at(uintptr_t b, uint64_t *us) {
    uint32_t ra, fn, rb;
    do { ra = r32(b + 0x38) & 0x3FFF; fn = r32(b + HC_FMNUMBER) & 0xFFFF; rb = r32(b + 0x38) & 0x3FFF; } while (rb > ra);
    *us = now_us();
    return (uint64_t)fn * 12000u + 11999u - ra;
}
static uint32_t ohci_khz(uintptr_t b) {
    uint64_t u0, u1;
    uint64_t a = ohci_at(b, &u0);
    while (now_us() - u0 < 20000) { }
    uint64_t z = ohci_at(b, &u1);
    uint64_t ticks = z >= a ? z - a : z + 65536ull * 12000u - a;   // the frame number wraps at 65536
    return (uint32_t)(ticks * 1000u / (u1 - u0));
}
// The A733's crystal can be 19.2, 24 or 26 MHz. Its full-speed bits come from this 12 MHz,
// and a device only follows a host within a quarter of a percent: an 8% fast clock looks
// like a device that never answers. So each source gets timed, and the truest one stays.
static void a733_pick_12m(int n) {
    uintptr_t clk = A7_CCU + 0x1300 + 8u * (uint32_t)n;
    static const uint32_t muxes[2] = { 0, 1 };
    uint32_t khz[2], best = 1, err = ~0u;
    for (int i = 0; i < 2; i++) {
        clr32(clk, 1u << 31);
        w32(clk, (r32(clk) & ~(3u << 24)) | (muxes[i] << 24));
        set32(clk, 1u << 31);
        delay_us(500);
        khz[i] = ohci_khz(a7_ohci[n]);
        uint32_t e = khz[i] > 12000 ? khz[i] - 12000 : 12000 - khz[i];
        if (e < err) { err = e; best = muxes[i]; }
    }
    clr32(clk, 1u << 31);
    w32(clk, (r32(clk) & ~(3u << 24)) | (best << 24));
    set32(clk, 1u << 31);
    kprintf("[usb] usb%d's 12 MHz: source 0 runs at %u kHz, source 1 at %u kHz (it was on %u): keeping %u%s\n",
            n, khz[0], khz[1], (a7_clk0[n] >> 24) & 3u, best, err > 30 ? ", and even that's off" : "");
}

uintptr_t qemu_pci_find(uint8_t cls, uint8_t sub, uint8_t progif, int *irq);

int usbh_init(void) {
    if (g_plat == PLAT_H618) {
        h6_gpio_out(2, 16, 1);
        static const char *names[] = { "usb0", "USB-A port", "header USB2", "header USB3" };
        for (int n = 1; n <= 3; n++) { h618_port_up(n); hc_start(ohci_base[n], names[n]); }
    } else if (g_plat == PLAT_A733) {
        board_gpio_out(1, 7, 0);
        a733_usb_bus();
        static const char *names[] = { "usb0", "usb1" };
        for (int n = 0; n < 2; n++) { a733_port_up(n); if (!hc_start(a7_ohci[n], names[n])) a733_pick_12m(n); }
        kprintf("[usb] A733 gates: ahb %08x -> %08x, mbus %08x -> %08x, msi-lite2 %08x -> %08x, ref %08x; "
                "usb0 %08x %08x pmu %08x, usb1 %08x %08x pmu %08x\n",
                a7_gates0[0], r32(A7_CCU + 0x5C0), a7_gates0[1], r32(A7_CCU + 0x5E0), a7_gates0[2], r32(A7_CCU + 0x5A4),
                r32(A7_CCU + 0x1340), r32(A7_CCU + 0x1300), r32(A7_CCU + 0x1304), r32(a7_pmu[0]),
                r32(A7_CCU + 0x1308), r32(A7_CCU + 0x130C), r32(a7_pmu[1]));
        kprintf("[usb] as U-Boot left them: clk %08x %08x, phy tune %08x %08x (now %08x %08x)\n",
                a7_clk0[0], a7_clk0[1], a7_tune0[0], a7_tune0[1], r32(a7_pmu[0] + 0x18), r32(a7_pmu[1] + 0x18));
    } else if (g_plat == PLAT_QEMU) {
        uintptr_t b = qemu_pci_find(0x0C, 0x03, 0x10, 0);
        if (b) hc_start(b, "QEMU OHCI");
    }
    return nhc;
}

void usbh_poll(void) {
    static uint64_t next_root;
    if (!nhc) return;
    for (int i = 0; i < nhc; i++) hw(&hcs[i], HC_INTSTAT, 1u << 1);
    intr_poll();
    if (now_ms() >= next_root) {
        next_root = now_ms() + 100;
        for (int i = 0; i < nhc; i++) root_poll(i);
        for (int i = 0; i < MAX_DEV; i++) if (devs[i].used && devs[i].is_hub) hub_poll(i);
    }
    usbstor_poll();
}

int usbh_debug(char *out, int cap) {
    int n = 0;
    for (int i = 0; i < nhc; i++) {
        hc_t *h = &hcs[i];
        n += snprintf(out + n, (size_t)(cap - n), "%s @%lx: rev %x ctrl %x cmd %x int %x rhA %x rhB %x rhS %x fm %x\n",
                      h->name, (unsigned long)h->base, hr(h, 0), hr(h, HC_CONTROL), hr(h, HC_CMDSTAT), hr(h, HC_INTSTAT),
                      hr(h, HC_RHDESCA), hr(h, 0x4C), hr(h, HC_RHSTATUS), hr(h, 0x3C));
        for (int p = 0; p < h->nports; p++)
            n += snprintf(out + n, (size_t)(cap - n), "   port %d: %08x (dev %d)\n", p + 1, hr(h, HC_RHPORT(p)), h->port_dev[p]);
    }
    n += snprintf(out + n, (size_t)(cap - n), "hid desc (%d):", dbg_desc_n);
    for (int i = 0; i < dbg_desc_n; i++) n += snprintf(out + n, (size_t)(cap - n), " %02x", dbg_desc[i]);
    n += snprintf(out + n, (size_t)(cap - n), "\nkbd desc (%d):", dbg_kdesc_n);
    for (int i = 0; i < dbg_kdesc_n; i++) n += snprintf(out + n, (size_t)(cap - n), " %02x", dbg_kdesc[i]);
    if (dbg_tdesc_n) {
        n += snprintf(out + n, (size_t)(cap - n), "\ntouch desc (%d):", dbg_tdesc_n);
        for (int i = 0; i < dbg_tdesc_n && n < cap - 8; i++) n += snprintf(out + n, (size_t)(cap - n), " %02x", dbg_tdesc[i]);
    }
    n += snprintf(out + n, (size_t)(cap - n), "\nbulk: %u transfers, %u stalls, %u errors (last cc %u), %u timeouts\n",
                  bst.xfers, bst.stalls, bst.errs, bst.last_cc, bst.timeouts);
    n += usbstor_debug(out + n, cap - n);
    for (int j = 0; j < 32 && n < cap - 80; j++) {
        int k = (dbg_rep_i + j) & 31;
        if (!dbg_rep[k].n) continue;
        n += snprintf(out + n, (size_t)(cap - n), "%s (%d):", dbg_rep[k].kind == 1 ? "kbd" : dbg_rep[k].kind == 2 ? "mouse" : "touch", dbg_rep[k].n);
        for (int i = 0; i < dbg_rep[k].n; i++) n += snprintf(out + n, (size_t)(cap - n), " %02x", dbg_rep[k].b[i]);
        n += snprintf(out + n, (size_t)(cap - n), "\n");
    }
    if (g_plat == PLAT_H618) {
        for (int k = 1; k <= 3; k++) {
            uintptr_t e = ehci_base[k], op = e + (r32(e) & 0xFF);
            n += snprintf(out + n, (size_t)(cap - n), "ehci%d: cap %08x cmd %08x sts %08x cfg %08x portsc %08x pmu %08x pmu+10 %08x usbclk %08x\n",
                          k, r32(e), r32(op), r32(op + 4), r32(op + 0x40), r32(op + 0x44),
                          r32(pmu_base[k]), r32(pmu_base[k] + 0x10), r32(CCU + 0xA70 + 4u * (uint32_t)k));
        }
        n += snprintf(out + n, (size_t)(cap - n), "ccu usb_bgr %08x  pio PC cfg2 %08x dat %08x\n",
                      r32(CCU + 0xA8C), r32(0x0300B000u + 2 * 0x24 + 8), r32(0x0300B000u + 2 * 0x24 + 0x10));
    } else if (g_plat == PLAT_A733) {
        for (int k = 0; k < 2; k++) {
            uintptr_t e = a7_ehci[k], op = e + (r32(e) & 0xFF);
            n += snprintf(out + n, (size_t)(cap - n), "ehci%d: cap %08x cmd %08x sts %08x cfg %08x portsc %08x pmu %08x pmu+10 %08x "
                          "clk %08x bus %08x phyctl %08x\n", k, r32(e), r32(op), r32(op + 4), r32(op + 0x40), r32(op + 0x44),
                          r32(a7_pmu[k]), r32(a7_pmu[k] + 0x10), r32(A7_CCU + 0x1300 + 8u * (uint32_t)k),
                          r32(A7_CCU + 0x1304 + 8u * (uint32_t)k), r32(A7_USBPHY + 0x10 + 8u * (uint32_t)k));
        }
    }
    return n;
}

int usbh_device_list(char *out, int cap) {
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < MAX_DEV; i++) {
        dev_t *d = &devs[i];
        if (!d->used) continue;
        const char *what = d->is_hub ? "hub" : i == uac_slot() ? "speaker" : i == usbstor_slot() ? "storage" : "device";
        for (int k = 0; k < MAX_INT; k++)
            if (ints[k].used && ints[k].dev == i && ints[k].kind != 4)
                what = ints[k].kind == 1 ? "keyboard" : ints[k].kind == 2 ? "mouse" : "touchscreen";
        n += snprintf(out + n, (size_t)(cap - n), "%s%-26s %04x:%04x  %s, %s\n",
                      d->parent >= 0 ? "  " : "", d->name, d->vid, d->pid, what,
                      d->low ? "low speed" : "full speed");
        if (n >= cap - 1) break;
    }
    return n;
}
