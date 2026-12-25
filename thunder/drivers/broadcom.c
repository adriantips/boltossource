// Broadcom's NetXtreme and NetLink: BCM5705 to BCM57795. Dell, HP, Lenovo and Apple put these in for fifteen years.
// Broadcom prints a programmer's guide for them, and this goes through its list of steps from top to bottom.
#include "nic.h"
#include "nicids.h"
enum { HOSTCTL = 0x68, DMACTL = 0x6C, PCISTATE = 0x70, WINBASE = 0x7C, WINDATA = 0x84, INTBOX = 0x204, RXBOX = 0x26C, RETBOX = 0x284, TXBOX = 0x304, MACMODE = 0x400, MACSTAT = 0x404, MACADDR = 0x410, BACKOFF = 0x438, RXMTU = 0x43C, MICOM = 0x44C, MIMODE = 0x454, TXMODE = 0x45C, TXLEN = 0x464, RXMODE = 0x468, HASH = 0x470, RULES = 0x480, RULECFG = 0x500,
       SDI = 0xC00, SDC = 0x1000, SBDS = 0x1400, SBDI = 0x1800, SBDC = 0x1C00, RLP = 0x2000, RDBDI = 0x2400, STDRING = 0x2450, RDC = 0x2800, RBDI = 0x2C00, RBDC = 0x3000, COAL = 0x3C00, ARB = 0x4000, BUFMAN = 0x4400, RDMA = 0x4800, WDMA = 0x4C00, NVARB = 0x7020, GRCMODE = 0x6800, GRCCFG = 0x6804 };
#define SRAM_SEND 0x100
#define SRAM_RET  0x200
#define SRAM_BOOT 0xB50
#define SRAM_MAC  0xC14
#define HELLO     0x4B657654u                           // its firmware flips every bit of this when it's ready
#define RINGS     512u
#define SWAPS     (B(2) | B(4) | B(5))                  // it thinks big end first, we don't
struct own { struct dma_buf ret, sb; u32 asic, mode, flip; };
static struct own *O(struct nic *n) { return n->x; }
static u32 where(struct nic *n, int sent) { return ((volatile u32 *)O(n)->sb.virt)[4] >> (16 * (sent ^ O(n)->flip)) & 0xFFFF; }      // how far it got
static u32  sr(struct nic *n, u32 a) { wl(n, WINBASE, a); u32 v = rl(n, WINDATA); wl(n, WINBASE, 0); return v; }
static void sw(struct nic *n, u32 a, u32 v) { wl(n, WINBASE, a); wl(n, WINDATA, v); (void)rl(n, WINDATA); wl(n, WINBASE, 0); }
static int  mi(struct nic *n, u32 v) { wl(n, MICOM, v | (u32)n->phy << 21 | B(29)); if (!until(n, MICOM, B(29), 0, 10)) return -1; delay_us(5); v = rl(n, MICOM); return v & B(28) ? 0xFFFF : (int)(v & 0xFFFF); }
static int  mdr(struct nic *n, int reg) { return mi(n, 2u << 26 | (u32)reg << 16); }
static void mdw(struct nic *n, int reg, int v) { mi(n, 1u << 26 | (u32)reg << 16 | (u32)(v & 0xFFFF)); }
static int newer(struct nic *n) { u32 a = O(n)->asic; return a == 0x5717 || a == 0x5719 || a == 0x5720 || a == 0x5762 || a == 0x57765 || a == 0x57766; }
static void host(struct nic *n) { pci_write32(&n->pd, HOSTCTL, 2 | B(3) | B(4) | B(5) | B(7) ); }

static void b_stop(struct nic *n) {
    host(n); wl(n, INTBOX, 1); wl(n, RXMODE, rl(n, RXMODE) & ~2u); wl(n, ARB, rl(n, ARB) | 2); wl(n, NVARB, 2); for (int i = 0; i < 100 && !(rl(n, NVARB) & B(9)); i++) nap(1);      // not while the firmware reads its settings
    u16 cmd = pci_read16(&n->pd, 4); u32 cls = pci_read32(&n->pd, 12); sw(n, SRAM_BOOT, HELLO); int pcie = O(n)->asic != 3;
    wl(n, GRCCFG, 65 << 1 | B(26) | (pcie ? B(29) : 0) | 1); nap(120);                    // the whole chip starts over
    pci_write32(&n->pd, 12, cls); host(n); pci_write16(&n->pd, 4, (u16)(cmd & ~4)); wl(n, ARB, 2); wl(n, GRCMODE, SWAPS); wl(n, INTBOX, 1);
}
static int b_start(struct nic *n) {
    struct own *o = O(n); if (!o->ret.virt && (dma_alloc(RINGS * 32, &o->ret) || dma_alloc(256, &o->sb))) return -1;
    int i = 0; while (i++ < 1500 && sr(n, SRAM_BOOT) != ~HELLO) nap(1);                      // some have no firmware and never answer. That's fine
    memset(o->ret.virt, 0, RINGS * 32); memset(o->sb.virt, 0, 256); memset(n->td.virt, 0, RINGS * 16); int nw = newer(n);
    for (u32 k = 0; k < RINGS; k++) { u32 *d = (u32 *)n->rd.virt + k * 8; u64 a = rxa(n, k % n->nrx); memset(d, 0, 32); d[0] = (u32)(a >> 32); d[1] = (u32)a; d[2] = k << 16 | 1536; d[3] = 4; d[7] = k % n->nrx; }
    fence(); host(n); if (!nw) pci_write32(&n->pd, DMACTL, o->asic == 3 ? 0x763F0000 : 0x76180000); else pci_write32(&n->pd, DMACTL, (pci_read32(&n->pd, DMACTL) & ~1u) | 0x76000000);
    wl(n, GRCMODE, SWAPS | B(16) | B(17) | B(20)); wl(n, GRCCFG, (rl(n, GRCCFG) & ~0xFEu) | 65 << 1);
    wl(n, BUFMAN + 0x10, 0); wl(n, BUFMAN + 0x14, nw ? 0x2A : o->asic == 12 ? 4 : 0x10); wl(n, BUFMAN + 0x18, nw ? 0xA0 : o->asic == 12 ? 0x10 : 0x60); wl(n, BUFMAN, 6); if (!until(n, BUFMAN, 2, 2, 20)) return -1;
    wl(n, STDRING, (u32)(n->rd.phys >> 32)); wl(n, STDRING + 4, (u32)n->rd.phys); wl(n, STDRING + 8, RINGS << 16 | (nw ? 1536 << 2 : 0)); if (!nw) wl(n, STDRING + 12, 0x6000);
    wl(n, RBDI + 0x18, 25); if (nw) wl(n, 0x2D00, 32);
    for (u32 k = 1; k < 4; k++) sw(n, SRAM_RET + k * 16 + 8, 2);                              // only the first of its return lists
    sw(n, SRAM_SEND, (u32)(n->td.phys >> 32)); sw(n, SRAM_SEND + 4, (u32)n->td.phys); sw(n, SRAM_SEND + 8, RINGS << 16); if (!nw) sw(n, SRAM_SEND + 12, 0x4000);
    sw(n, SRAM_RET, (u32)(o->ret.phys >> 32)); sw(n, SRAM_RET + 4, (u32)o->ret.phys); sw(n, SRAM_RET + 8, RINGS << 16); sw(n, SRAM_RET + 12, 0);
    wl(n, RXBOX, 0); wl(n, RETBOX, 0); wl(n, TXBOX, 0);
    const u8 *m = n->nif.mac; u32 sum = 0; for (u32 k = 0; k < 6; k++) sum += m[k];
    for (u32 k = 0; k < 4; k++) { wl(n, MACADDR + k * 8, (u32)m[0] << 8 | m[1]); wl(n, MACADDR + 4 + k * 8, (u32)m[2] << 24 | (u32)m[3] << 16 | (u32)m[4] << 8 | m[5]); }
    wl(n, BACKOFF, sum & 0x3FF); wl(n, RXMTU, 1522); wl(n, TXLEN, 0x2620); wl(n, RLP + 0x10, 0x181); wl(n, RLP + 0x18, 0xFFFFFF); wl(n, RLP + 0x14, 1); wl(n, SDI + 12, 0xFFFFFF); wl(n, SDI + 8, 3);
    wl(n, COAL, 0); until(n, COAL, 2, 0, 20); wl(n, COAL + 8, 20); wl(n, COAL + 12, 72); wl(n, COAL + 16, 5); wl(n, COAL + 20, 53); wl(n, COAL + 0x20, 5); wl(n, COAL + 0x24, 5); wl(n, COAL + 0x38, (u32)(o->sb.phys >> 32)); wl(n, COAL + 0x3C, (u32)o->sb.phys); wl(n, COAL, 2);
    wl(n, RBDC, 6); wl(n, RLP, 2); o->mode = B(21) | B(22) | B(23) | 2 << 2; wl(n, MACMODE, o->mode | B(12) | B(15)); delay_us(40);
    wl(n, WDMA, 0x3FE); delay_us(40); wl(n, RDMA, 0x3FE); delay_us(40);
    wl(n, RDC, 6); wl(n, SDC, 2); wl(n, SBDC, 6); wl(n, RBDI, 6); wl(n, RDBDI, 2 | B(4)); wl(n, SDI, 2); wl(n, SBDI, 6); wl(n, SBDS, 6);
    wl(n, TXMODE, 2 | (o->asic >= 10 ? B(8) : 0)); delay_us(100); for (u32 k = 0; k < 4; k++) wl(n, HASH + k * 4, ~0u); for (u32 k = 0; k < 8; k++) { wl(n, RULES + k * 8, 0); wl(n, RULES + 4 + k * 8, 0); } wl(n, RULECFG, 8);
    wl(n, RXMODE, 2); delay_us(10); wl(n, MIMODE, 0xC0000); delay_us(80); mii_find(n); mii_go(n);
    wl(n, RXBOX, n->nrx - 1); host(n); pci_write32(&n->pd, HOSTCTL, pci_read32(&n->pd, HOSTCTL) & ~2u); wl(n, INTBOX, 0); return 0;
}
static void b_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; u64 a = txa(n, i); d[0] = (u32)(a >> 32); d[1] = (u32)a; d[3] = 0; d[2] = len << 16 | 4; fence(); wl(n, TXBOX, (i + 1) % RINGS); }
static int b_sent(struct nic *n, u32 i) { u32 c = where(n, 1); return c < RINGS && (c - i) % RINGS - 1 < (n->wp - n->dp) % RINGS; }
static void b_poll(struct nic *n) {
    volatile u32 *r = O(n)->ret.virt; u32 k = 0, top = where(n, 0); fence();
    if (top != n->rp % RINGS && !(r[n->rp % RINGS * 8 + 2] & 0xFFFF)) { O(n)->flip ^= 1; top = where(n, 0); }      // nothing there? Then that was the other count
    for (; k < n->nrx && n->rp % RINGS != top; k++, n->rp++) { volatile u32 *d = r + n->rp % RINGS * 8; u32 b = d[7] % n->nrx, len = d[2] & 0xFFFF; nic_in(n, rxb(n, b), d[3] & 0x400 ? 0 : (int)len - 4); d[2] = 0; }
    if (k) { wl(n, RETBOX, n->rp % RINGS); wl(n, RXBOX, (n->rp + n->nrx - 1) % RINGS); }
}
static int b_irq(struct nic *n) {
    volatile u32 *s = O(n)->sb.virt; if (!s || (!(s[0] & 1) && (n->vec == 0 && rl(n, PCISTATE) & 2))) return 0;
    wl(n, INTBOX, 1); u32 w = s[0]; s[0] = 0; fence(); wl(n, INTBOX, 0); return NIC_WORK | (w & 2 ? NIC_LINK : 0);
}
static void b_link(struct nic *n) {
    struct own *o = O(n); mii_look(n); if (!n->mbps) return; wl(n, MACSTAT, B(12) | B(22) | B(4) | B(3));
    u32 m = B(21) | B(22) | B(23) | (n->mbps == 1000 ? 2u : 1u) << 2 | (n->full ? 0 : 2); if (m != o->mode) { o->mode = m; wl(n, MACMODE, m); delay_us(40); }
    wl(n, TXLEN, n->mbps == 1000 && !n->full ? 0x26FF : 0x2620);
}
static int b_tell(struct nic *n, char *b, int cap) { volatile u32 *s = O(n)->sb.virt; return snprintf(b, (u64)cap, "asic %x boot %08x mac %08x/%08x rx %x tx %x rdma %x wdma %x state %08x box %x/%x status %x %x %x %x %x, phy %d: %x %x %x %x", O(n)->asic, sr(n, SRAM_BOOT), rl(n, MACMODE), rl(n, MACSTAT), rl(n, RXMODE), rl(n, TXMODE), rl(n, RDMA + 4), rl(n, WDMA + 4), rl(n, PCISTATE), rl(n, TXBOX), rl(n, RXBOX), s ? s[0] : 0, s ? s[1] : 0, s ? s[2] : 0, s ? s[3] : 0, s ? s[4] : 0, n->phy, mdr(n, 0), mdr(n, 1), mdr(n, 2), mdr(n, 3)); }
static const struct nicops ops = { "broadcom", b_start, b_stop, b_send, b_sent, b_poll, b_irq, b_link, b_tell };
static const struct { u16 id; const char *s; } names[] = {
#define X(v, d, s) { d, s },
    NIC_TG3(X)
#undef X
};
static int probe(struct device *d) {
    const char *s = "Broadcom NetXtreme"; for (u32 i = 0; i < ARRLEN(names); i++) if (names[i].id == d->pci.device) s = names[i].s;
    struct nic *n = nic_new(d, &ops, s, sizeof(struct own)); if (!n) return -1; if (nic_map(n, 0)) return nic_no(n, "no window to it");
    n->mdr = mdr; n->mdw = mdw; u16 id = d->pci.device; n->gig = !strstr(s, "5901") && !strstr(s, "5906") && id != 0x167E && id != 0x167F && id != 0x16FE && id != 0x16A0 && id != 0x16B2 && id != 0x16B6;
    u32 a = pci_read32(&n->pd, HOSTCTL) >> 28; if (a == 15) { int f = id == 0x1655 || id == 0x1656 || id == 0x1657 || id == 0x165F || id == 0x1665 || id == 0x1687 || id == 0x1641 || id == 0x1642 || id == 0x1643 || id == 0x1683 || id == 0x16F3; a = pci_read32(&n->pd, f ? 0xF4 : (id & 0xFFF0) == 0x16B0 || id == 0x1682 || id == 0x1686 || id == 0x16A3 ? 0xFC : 0xBC) >> 12; }
    O(n)->asic = a; if (a == 7 || a <= 2) return nic_no(n, "older than the ones this knows");
    host(n); u32 h = rl(n, MACADDR), l = rl(n, MACADDR + 4); if ((sr(n, SRAM_MAC) >> 16) == 0x484B) { h = sr(n, SRAM_MAC); l = sr(n, SRAM_MAC + 4); }
    u8 *m = n->nif.mac; m[0] = (u8)(h >> 8); m[1] = (u8)h; for (int i = 0; i < 4; i++) m[2 + i] = (u8)(l >> (24 - 8 * i));
    return nic_go(n, 256, 64, RINGS, 16);               // 512 places, half of them in use
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_TG3(X)
#undef X
};
static const struct driver broadcom = { "broadcom", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(broadcom);
