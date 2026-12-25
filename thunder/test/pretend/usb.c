// Pretend USB network adapters, for an emulator that only knows one. They're strict: anything a real one would trip over gets a line on stderr.
// -device usb-pretend,chip=ncm,netdev=net    chip: ncm eem rndis ax772 ax179 smsc dm
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/usb/usb.h"
#include "hw/usb/desc.h"
#include "hw/core/qdev-properties.h"
#include "net/net.h"
#include "qemu/module.h"
#include "qom/object.h"
#define TYPE_PRETEND "usb-pretend"
OBJECT_DECLARE_SIMPLE_TYPE(Pretend, PRETEND)
enum { NCM, EEM, RNDIS, AX772, AX179, SMSC, DM, KINDS };
static const struct { const char *name; uint16_t v, p; uint8_t cls, sub, proto; } K[KINDS] = { { "ncm", 0x1d6b, 0x0103, 2, 0x0d, 0 }, { "eem", 0x1d6b, 0x0102, 2, 0x0c, 7 }, { "rndis", 0x18d1, 0x4ee3, 0xe0, 1, 3 }, { "ax772", 0x0b95, 0x772b, 255, 255, 0 }, { "ax179", 0x0b95, 0x1790, 255, 255, 0 }, { "smsc", 0x0424, 0xec00, 255, 0, 255 }, { "dm", 0x0a46, 0x9601, 255, 0, 0 } };
struct Pretend { USBDevice dev; NICState *nic; NICConf conf; char *chip; int kind, alt, up, told, sw, qn, moan; uint8_t in[65536], out[65536], ans[512]; uint32_t inlen, inptr, outlen, anslen, seq; struct { uint16_t len; uint8_t b[1600]; } q[8]; uint16_t phy[32]; uint32_t r[512]; USBEndpoint *ei, *eb; };
#define BAD(...) do { if (s->moan++ < 20) { fprintf(stderr, "pretend %s: ", s->chip); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
static uint32_t g4(const uint8_t *p) { return ldl_le_p(p); }
static uint32_t g2(const uint8_t *p) { return lduw_le_p(p); }
static int link_up(Pretend *s) { return !qemu_get_queue(s->nic)->link_down; }
static uint32_t phy_rd(Pretend *s, int r) { if (r == 1) return s->r[511] = 0x7809 | (link_up(s) && s->phy[0] & 0x1000 ? 0x24 : 0) | (s->kind == AX179 ? 0x100 : 0); if (r == 5) return 0x45E1; if (r == 10) return s->kind == AX179 ? 0x3800 : 0; if (r == 2) return 0x3B; if (r == 3) return 0x1841; return s->phy[r & 31]; }
static void phy_wr(Pretend *s, int r, uint32_t v) { if (r == 0) v &= ~0x8200; s->phy[r & 31] = v; }

static bool listening(Pretend *s) {
    switch (s->kind) {
    case NCM: return s->alt == 1; case RNDIS: return s->r[0]; case EEM: return true;
    case AX772: return s->r[0x10] & 0x80 && s->r[0x1B] & 0x100; case AX179: return s->r[0x0B] & 0x80 && s->r[0x22] & 0x100 && s->r[0x26] & 0x20;
    case SMSC: return s->r[0x100 / 4] & 4; default: return s->r[5] & 1; }
}
// Everything that's waiting, wrapped the way this one does it
static void fill(Pretend *s) {
    uint8_t *b = s->in; uint32_t o = 0; int n = s->kind == NCM || s->kind == EEM || s->kind == AX179 || s->kind == RNDIS ? s->qn : 1;
    if (s->kind == NCM) {           // the list goes last here, and the frames sit at odd places
        uint32_t at = 12; uint16_t w[9][2]; memset(b, 0, 12); for (int i = 0; i < n; i++) { at = ROUND_UP(at, 4) + 2; memcpy(b + at, s->q[i].b, s->q[i].len); w[i][0] = at; w[i][1] = s->q[i].len; at += s->q[i].len; }
        uint32_t d = ROUND_UP(at, 4); stl_le_p(b + d, 0x304D434E); stw_le_p(b + d + 4, 8 + (n + 1) * 4); stw_le_p(b + d + 6, 0); for (int i = 0; i < n; i++) { stw_le_p(b + d + 8 + i * 4, w[i][0]); stw_le_p(b + d + 10 + i * 4, w[i][1]); } stl_le_p(b + d + 8 + n * 4, 0);
        o = d + 12 + n * 4; stl_le_p(b, 0x484D434E); stw_le_p(b + 4, 12); stw_le_p(b + 6, s->seq++); stw_le_p(b + 8, o); stw_le_p(b + 10, d);
    } else if (s->kind == AX179) {
        uint32_t h; for (int i = 0; i < n; i++) { memset(b + o, 0xEE, 2); memcpy(b + o + 2, s->q[i].b, s->q[i].len); o = ROUND_UP(o + 2 + s->q[i].len, 8); } h = o; for (int i = 0; i < n; i++, o += 4) stl_le_p(b + o, (uint32_t)(s->q[i].len + 2) << 16); stl_le_p(b + o, h << 16 | n); o += 4;
    } else for (int i = 0; i < n; i++) {
        uint32_t l = s->q[i].len; const uint8_t *p = s->q[i].b;
        switch (s->kind) {
        case EEM: if (i == 1) { stw_le_p(b + o, 0x8800 | 5); memcpy(b + o + 2, "hello", 5); o += 7; } stw_le_p(b + o, l + 4); memcpy(b + o + 2, p, l); stl_be_p(b + o + 2 + l, 0xDEADBEEF); o += l + 6; break;
        case RNDIS: memset(b + o, 0, 44); stl_le_p(b + o, 1); stl_le_p(b + o + 4, 44 + ROUND_UP(l, 4)); stl_le_p(b + o + 8, 36); stl_le_p(b + o + 12, l); memcpy(b + o + 44, p, l); o += 44 + ROUND_UP(l, 4); break;
        case AX772: stl_le_p(b, l | ~l << 16); memcpy(b + 4, p, l); o = 4 + l; break;
        case SMSC: stl_le_p(b, (l + 4) << 16); memcpy(b + 4, p, l); stl_le_p(b + 4 + l, 0); o = 8 + l; break;
        case DM: b[0] = 0x40; stw_le_p(b + 1, l + 4); memcpy(b + 3, p, l); stl_le_p(b + 3 + l, 0); o = 7 + l; break;
        }
    }
    s->inlen = o; s->inptr = 0; s->qn -= n; if (s->qn) memmove(&s->q[0], &s->q[n], s->qn * sizeof s->q[0]);
}
static ssize_t p_rx(NetClientState *nc, const uint8_t *b, size_t len) {
    Pretend *s = qemu_get_nic_opaque(nc); if (!s->up || !listening(s) || len > 1514) return len; if (s->qn == 8) return 0;
    memset(s->q[s->qn].b, 0, 60); memcpy(s->q[s->qn].b, b, len); s->q[s->qn++].len = len < 60 ? 60 : len; usb_wakeup(s->eb, 0); return len;
}
static void frame(Pretend *s, const uint8_t *p, uint32_t len) { if (len < 60 || len > 1515) { BAD("a frame of %u bytes", len); return; } qemu_send_packet(qemu_get_queue(s->nic), p, len > 1514 ? 1514 : len); }
static void sent(Pretend *s) {
    uint8_t *b = s->out; uint32_t n = s->outlen, l, d; s->outlen = 0; if (!n) return;
    switch (s->kind) {
    case NCM: d = g2(b + 10); if (n < 28 || g4(b) != 0x484D434E || g2(b + 4) != 12 || g2(b + 8) != n || d % 4 || g4(b + d) != 0x304D434E) { BAD("not a block (%u)", n); return; }
        for (uint32_t q = 8; q + 4 <= g2(b + d + 4); q += 4) { l = g2(b + d + q + 2); uint32_t o = g2(b + d + q); if (!o) return; if (o % 4 != 2 || o + l > n) { BAD("frame at %u, %u long", o, l); return; } frame(s, b + o, l); } BAD("the list doesn't end"); return;
    case EEM: l = g2(b); if (l & 0x8000) { if (l != (0x9000 | 5) || memcmp(b + 2, "hello", 5)) BAD("strange answer %x", l); return; } if ((l & 0x4000) || l + 2 != n || g4(b + n - 4) != 0xEFBEADDE) BAD("eem %x of %u", l, n); else frame(s, b + 2, l - 4); return;
    case RNDIS: if (g4(b) != 1 || g4(b + 4) != n || 8 + g4(b + 8) + g4(b + 12) > n) BAD("rndis %x %u of %u", g4(b), g4(b + 4), n); else frame(s, b + 8 + g4(b + 8), g4(b + 12)); return;
    case AX772: l = g4(b) & 0xFFFF; if ((g4(b) >> 16 ^ l) != 0xFFFF || l + 4 > n) BAD("ax772 %x", g4(b)); else frame(s, b + 4, l); return;
    case AX179: l = g4(b); if (l + 8 > n) BAD("ax179 %u of %u", l, n); else frame(s, b + 8, l); return;
    case SMSC: l = g4(b) & 0x7FF; if ((g4(b) & 0x3000) != 0x3000 || g4(b + 4) != l || l + 8 != n || !(s->r[0x100 / 4] & 8) || !(s->r[0x10 / 4] & 4)) BAD("smsc %x %x", g4(b), g4(b + 4)); else frame(s, b + 8, l); return;
    case DM: l = g2(b); if (l + 2 != n) BAD("dm %u of %u", l, n); else frame(s, b + 2, l); return; }
}
static void p_data(USBDevice *d, USBPacket *p) {
    Pretend *s = PRETEND(d);
    if (p->pid == USB_TOKEN_IN && p->ep->nr == 1) {
        uint8_t n[8] = { 0xA1, 0, 0, 0, 0, 0, 0, 0 }; if (s->kind == RNDIS) { if (!s->anslen) { p->status = USB_RET_NAK; return; } memset(n, 0, 8); n[0] = 1; if (s->told) { p->status = USB_RET_NAK; return; } s->told = 1; usb_packet_copy(p, n, 8); return; }
        if (s->kind > RNDIS || s->told == 1 + link_up(s)) { p->status = USB_RET_NAK; return; } s->told = 1 + link_up(s); n[2] = link_up(s); usb_packet_copy(p, n, MIN(8, p->iov.size)); return;
    }
    if (p->pid == USB_TOKEN_IN) {
        if (s->inptr >= s->inlen) { if (!s->qn) { p->status = USB_RET_NAK; return; } fill(s); }
        uint32_t l = MIN(s->inlen - s->inptr, p->iov.size); if (l < s->inlen - s->inptr) BAD("room for %zu, but I have %u", p->iov.size, s->inlen); usb_packet_copy(p, s->in + s->inptr, l); s->inptr = s->inlen; qemu_flush_queued_packets(qemu_get_queue(s->nic)); return;
    }
    if (p->pid == USB_TOKEN_OUT && p->ep->nr == 2) { uint32_t l = MIN(p->iov.size, sizeof s->out - s->outlen); usb_packet_copy(p, s->out + s->outlen, l); s->outlen += l; if (!l || l % 512) sent(s); return; }
    p->status = USB_RET_STALL;
}
static void rndis(Pretend *s, const uint8_t *b, int len) {
    uint8_t *a = s->ans; uint32_t t = g4(b), l = 16, oid = g4(b + 12); if (g4(b + 4) != len) BAD("message says %u, is %d", g4(b + 4), len); memset(a, 0, 128); if (t == 8) return;
    if (t == 2) { l = 52; stl_le_p(a + 16, 1); stl_le_p(a + 28, 1); stl_le_p(a + 32, 1); stl_le_p(a + 36, 1580); } else if (t == 4) { l = 24; const uint8_t *m = s->conf.macaddr.a; uint8_t v[6]; uint32_t n = 0; if (oid == 0x01010101) memcpy(v, m, n = 6); else if (oid == 0x00010107) stl_le_p(v, 4800000), n = 4; else stl_le_p(a + 12, 0xC00000BB); memcpy(a + 24, v, n); stl_le_p(a + 16, n); stl_le_p(a + 20, 16); l += n; }
    else if (t == 5) { if (oid == 0x0001010E) s->r[0] = g4(b + 8 + g4(b + 20)); }
    stl_le_p(a, t | 0x80000000); stl_le_p(a + 4, l); stl_le_p(a + 8, g4(b + 8)); s->anslen = l; s->told = 0;
}
static int describe(Pretend *s, uint8_t *b) {
    int k = s->kind, two = k == NCM || k == RNDIS, o = 9; const uint8_t cf[] = { 9, 2, 0, 0, two ? 2 : 1, 1, 0, 0xC0, 50 }; memcpy(b, cf, 9);
    #define PUT(...) do { const uint8_t t_[] = { __VA_ARGS__ }; memcpy(b + o, t_, sizeof t_); o += sizeof t_; } while (0)
    PUT(9, 4, 0, 0, two ? 1 : k == EEM ? 2 : 3, K[k].cls, K[k].sub, K[k].proto, 0);
    if (two) PUT(5, 0x24, 0, 0x10, 1, 5, 0x24, 6, 0, 1); if (k == NCM) PUT(13, 0x24, 15, 4, 0, 0, 0, 0, 0xEA, 5, 0, 0, 0, 6, 0x24, 0x1A, 0, 1, 0);
    if (k != EEM) PUT(7, 5, 0x81, 3, 16, 0, 8); if (k == NCM) PUT(9, 4, 1, 0, 0, 10, 0, 1, 0, 9, 4, 1, 1, 2, 10, 0, 1, 0); if (k == RNDIS) PUT(9, 4, 1, 0, 2, 10, 0, 0, 0);
    PUT(7, 5, 0x82, 2, 0, 2, 0, 7, 5, 0x02, 2, 0, 2, 0); stw_le_p(b + 2, o); return o;
}
static void p_ctl(USBDevice *d, USBPacket *p, int req, int v, int i, int len, uint8_t *data) {
    Pretend *s = PRETEND(d); uint8_t b[512]; int n = -1; const uint8_t *mac = s->conf.macaddr.a; memset(b, 0, sizeof b); int k = s->kind;
    switch (req) {
    case DeviceOutRequest | USB_REQ_SET_ADDRESS: d->addr = v; return;
    case DeviceRequest | USB_REQ_GET_STATUS: b[0] = 1; n = 2; break;
    case DeviceOutRequest | USB_REQ_SET_CONFIGURATION: s->up = v == 1; return;
    case InterfaceOutRequest | USB_REQ_SET_INTERFACE: if (i == 1) { s->alt = v; if (v) s->told = 0; } return;
    case EndpointOutRequest | USB_REQ_CLEAR_FEATURE: return;
    case DeviceRequest | USB_REQ_GET_DESCRIPTOR:
        if (v >> 8 == 1) { const uint8_t t[] = { 18, 1, 0, 2, k == NCM || k == EEM ? 2 : 0, 0, 0, 64, K[k].v & 255, K[k].v >> 8, K[k].p & 255, K[k].p >> 8, 0, 1, 0, 0, 0, 1 }; memcpy(b, t, n = 18); }
        else if (v >> 8 == 2) n = describe(s, b);
        else if (v >> 8 == 3 && !(v & 255)) { stl_le_p(b, 0x04090304); n = 4; }
        else if (v >> 8 == 3 && (v & 255) == 4) { char h[13]; snprintf(h, 13, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]); b[0] = 26; b[1] = 3; for (int c = 0; c < 12; c++) b[2 + c * 2] = h[c]; n = 26; }
        break;
    case 0x2143: if (k == NCM || k == EEM) return; break;
    case 0xA180: if (k == NCM) { stw_le_p(b, 28); stw_le_p(b + 2, 1); stl_le_p(b + 4, 32768); stw_le_p(b + 8, 4); stw_le_p(b + 12, 4); stl_le_p(b + 16, 16384); stw_le_p(b + 20, 4); stw_le_p(b + 22, 2); stw_le_p(b + 24, 4); n = 28; } break;
    case 0x2186: if (k == NCM) { if (g4(data) > 32768) BAD("block of %u", g4(data)); return; } break;
    case 0x2100: if (k == RNDIS) { rndis(s, data, len); return; } break;
    case 0xA101: if (k == RNDIS) { if (s->anslen) { memcpy(b, s->ans, n = s->anslen); s->anslen = 0; } else { b[0] = 0; n = 1; } } break;
    }
    if (n < 0 && req >> 8 == 0xC0) { int c = req & 255;
        if (k == AX772) { n = len; if (c == 7) { if (!s->sw) BAD("phy read while the hardware has it"); stw_le_p(b, v == 16 ? phy_rd(s, i) : 0xFFFF); } else if (c == 0x13) memcpy(b, mac, 6); else if (c == 0x19) b[0] = 0xE0, b[1] = 0x10; else stl_le_p(b, s->r[c]); }
        if (k == AX179) { n = len; if (c == 2) stw_le_p(b, v == 3 && s->r[0x26] & 0x20 ? phy_rd(s, i) : 0xFFFF); else if (v == 0x10) memcpy(b, mac, 6); else stl_le_p(b, s->r[v & 255]); if (c == 1 && i != len) BAD("length %d, index %d", len, i); }
        if (k == SMSC && c == 0xA1 && i < 0x200) { n = 4; uint32_t r = s->r[i / 4]; if (i == 0x108) r = g4(mac); if (i == 0x104) r = g2(mac + 4); if (i == 0) r = 0xEC000002; stl_le_p(b, r); }
        if (k == DM && c == 0) { n = len; if (v == 0 && i == 0x10) memcpy(b, mac, MIN(len, 6)); else b[0] = i == 1 ? (link_up(s) ? 0x40 : 0) : i == 0 ? 8 : s->r[i & 255]; }
    }
    if (n < 0 && req >> 8 == 0x40) { int c = req & 255; uint32_t w = len >= 4 ? g4(data) : len == 2 ? g2(data) : len ? data[0] : 0;
        if (k == AX772) { if (c == 6) s->sw = 1; else if (c == 0xA) s->sw = 0; else if (c == 8) { if (!s->sw) BAD("phy write while the hardware has it"); phy_wr(s, i, w); } else s->r[c] = v; return; }
        if (k == AX179) { if (c == 2) phy_wr(s, i, w); else { if (i != len) BAD("length %d, index %d", len, i); s->r[v & 255] = w; } return; }
        if (k == SMSC && c == 0xA0 && i < 0x200) { if (i == 0x14) w &= ~9; if (i == 0x20) w &= ~0x10; if (i == 0x114) { if ((w >> 11 & 31) == 1) { if (w & 2) phy_wr(s, w >> 6 & 31, s->r[0x118 / 4]); else s->r[0x118 / 4] = phy_rd(s, w >> 6 & 31); } else s->r[0x118 / 4] = 0xFFFF; w &= ~1; } s->r[i / 4] = w; return; }
        if (k == DM && c == 3) { s->r[i & 255] = i == 0 ? v & ~1 : v; return; } if (k == DM && c == 1) return;
    }
    if (n < 0) { BAD("no idea what %04x %x %x (%d) means", req, v, i, len); p->status = USB_RET_STALL; return; }
    n = MIN(n, len); memcpy(data, b, n); p->actual_length = n;
}
static void p_reset(USBDevice *d) { Pretend *s = PRETEND(d); s->up = s->alt = s->told = s->qn = s->sw = 0; s->inlen = s->inptr = s->outlen = s->anslen = 0; memset(s->r, 0, sizeof s->r); memset(s->phy, 0, sizeof s->phy); s->phy[0] = 0x3100; }
static void p_linked(NetClientState *nc) { Pretend *s = qemu_get_nic_opaque(nc); if (s->kind == RNDIS) { memset(s->ans, 0, 20); s->ans[0] = 7; s->ans[4] = 20; stl_le_p(s->ans + 8, link_up(s) ? 0x4001000B : 0x4001000C); s->anslen = 20; s->told = 0; } usb_wakeup(s->ei, 0); }
static void p_cleanup(NetClientState *nc) { Pretend *s = qemu_get_nic_opaque(nc); s->nic = NULL; }
static NetClientInfo info = { .type = NET_CLIENT_DRIVER_NIC, .size = sizeof(NICState), .receive = p_rx, .cleanup = p_cleanup, .link_status_changed = p_linked };
static void p_realize(USBDevice *d, Error **e) {
    Pretend *s = PRETEND(d); s->kind = -1; for (int i = 0; i < KINDS; i++) if (s->chip && !strcmp(s->chip, K[i].name)) s->kind = i;
    if (s->kind < 0) { error_setg(e, "chip= has to be one of ncm eem rndis ax772 ax179 smsc dm"); return; }
    d->speed = USB_SPEED_HIGH; d->speedmask = USB_SPEED_MASK_HIGH; usb_ep_init(d);
    for (int q = 0; q < 3; q++) { static const int pid[] = { USB_TOKEN_IN, USB_TOKEN_IN, USB_TOKEN_OUT }, nr[] = { 1, 2, 2 }, ty[] = { 3, 2, 2 }; usb_ep_set_type(d, pid[q], nr[q], ty[q]); usb_ep_set_ifnum(d, pid[q], nr[q], 0); usb_ep_set_max_packet_size(d, pid[q], nr[q], ty[q] == 2 ? 512 : 16); }
    s->ei = usb_ep_get(d, USB_TOKEN_IN, 1); s->eb = usb_ep_get(d, USB_TOKEN_IN, 2); qemu_macaddr_default_if_unset(&s->conf.macaddr); s->nic = qemu_new_nic(&info, &s->conf, object_get_typename(OBJECT(s)), d->qdev.id, &d->qdev.mem_reentrancy_guard, s); p_reset(d);
}
static void p_unrealize(USBDevice *d) { qemu_del_nic(PRETEND(d)->nic); }
static const Property props[] = { DEFINE_NIC_PROPERTIES(Pretend, conf), DEFINE_PROP_STRING("chip", Pretend, chip) };
static void p_class(ObjectClass *c, const void *x) { DeviceClass *dc = DEVICE_CLASS(c); USBDeviceClass *u = USB_DEVICE_CLASS(c); u->realize = p_realize; u->unrealize = p_unrealize; u->product_desc = "Pretend network adapter"; u->handle_reset = p_reset; u->handle_control = p_ctl; u->handle_data = p_data; set_bit(DEVICE_CATEGORY_NETWORK, dc->categories); device_class_set_props(dc, props); }
static const TypeInfo type = { .name = TYPE_PRETEND, .parent = TYPE_USB_DEVICE, .instance_size = sizeof(Pretend), .class_init = p_class };
static void reg(void) { type_register_static(&type); }
type_init(reg)
