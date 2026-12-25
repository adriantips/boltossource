// Atheros and Killer: AR8131 to AR8172 and the E2200, E2400 and E2500. Acer, Asus, Lenovo, MSI and Samsung loved these.
// Two generations with the same rings: a list of empty buffers, a list of what came in, and a list to send.
#include "nic.h"
#include "nicids.h"
enum { L1C, ALX };
enum { PM = 0x12F8, MASTER = 0x1400, MODER = 0x1408, PHYCTL = 0x140C, IDLE = 0x1410, MDIO = 0x1414, MAC = 0x1480, STA = 0x1488, HASH = 0x1490, MTU = 0x149C, LOAD = 0x1534, RXHI = 0x1540, TXHI = 0x1544, RFD = 0x1550, RFDN = 0x1560, RBUF = 0x1564, RRD = 0x1568, RRDN = 0x1578, TPD = 0x1580, TPDN = 0x1584, TXQ = 0x1590, RXQ = 0x15A0, DMA = 0x15C0, RFDP = 0x15E0, TPDP = 0x15F0, TPDC = 0x15F6, ISR = 0x1600, IMR = 0x1604 };
struct own { struct dma_buf rrd; u32 mac; };
static struct own *O(struct nic *n) { return n->x; }
static int mdio(struct nic *n, u32 v) { wl(n, MDIO, v | B(23) | B(22) | 7u << 24); return until(n, MDIO, B(27) | B(23), 0, 10) ? (int)(rl(n, MDIO) & 0xFFFF) : 0xFFFF; }
static int  mdr(struct nic *n, int reg) { return mdio(n, (u32)reg << 16 | B(21)); }
static void mdw(struct nic *n, int reg, int v) { mdio(n, (u32)reg << 16 | (u32)(v & 0xFFFF)); }
static void a_stop(struct nic *n) {
    wl(n, IMR, 0); wl(n, ISR, ~0u); wl(n, RXQ, rl(n, RXQ) & ~B(31)); wl(n, TXQ, rl(n, TXQ) & ~B(5)); nap(1); wl(n, MAC, rl(n, MAC) & ~3u); until(n, IDLE, 15, 0, 20); O(n)->mac = 0;
    wl(n, MASTER, rl(n, MASTER) | B(0) | B(6)); nap(1); until(n, MASTER, B(0), 0, 50); until(n, IDLE, 15, 0, 20); wl(n, IMR, 0);
}
static void arm(struct nic *n, u32 i) { ((u64 *)n->rd.virt)[i] = rxa(n, i); ((volatile u32 *)O(n)->rrd.virt)[i * 4 + 3] = 0; }
static int a_start(struct nic *n) {
    struct own *o = O(n); const u8 *m = n->nif.mac; if (rl(n, MASTER) == ~0u) return -1;
    if (!o->rrd.virt && dma_alloc(n->nrx * 16, &o->rrd)) return -1;
    if (n->kind == ALX) {                               // out of its deep sleep, and a fresh start for the cable side
        u32 p = rl(n, PHYCTL) & ~(B(0) | B(5) | B(7) | B(14)); wl(n, PHYCTL, p); delay_us(20); wl(n, PHYCTL, p | B(0)); nap(2);
    } else { u32 p = rw(n, PHYCTL); if (!(p & 1) || p & B(7)) { ww(n, PHYCTL, (p | 1) & ~B(7)); nap(2); } }
    wl(n, PM, rl(n, PM) & ~(B(3) | B(12)));             // stay awake on the bus
    for (u32 i = 0; i < n->nrx; i++) arm(n, i); memset(n->td.virt, 0, n->ntx * 16);
    wl(n, STA, (u32)m[2] << 24 | (u32)m[3] << 16 | (u32)m[4] << 8 | m[5]); wl(n, STA + 4, (u32)m[0] << 8 | m[1]); wl(n, HASH, ~0u); wl(n, HASH + 4, ~0u);
    wl(n, RXHI, (u32)(n->rd.phys >> 32)); wl(n, TXHI, (u32)(n->td.phys >> 32)); wl(n, RFD, (u32)n->rd.phys); wl(n, RFDN, n->nrx); wl(n, RBUF, 1536); wl(n, RRD, (u32)o->rrd.phys); wl(n, RRDN, n->nrx); wl(n, TPD, (u32)n->td.phys); wl(n, TPDN, n->ntx); wl(n, LOAD, 1);
    wl(n, MODER, 0); wl(n, MASTER, rl(n, MASTER) & ~(B(10) | B(11) | B(14))); wl(n, MTU, 1522); wl(n, DMA, 4 | 2 << 4 | (n->kind == L1C ? 0 : 0) | B(10) | 15 << 11 | 4 << 16);
    wl(n, TXQ, 5 | B(5) | 0x100 << 16); wl(n, RXQ, (rl(n, RXQ) & 0xFF) | 8 << 20 | B(31)); wl(n, RFDP, n->nrx - 1);
    wl(n, ISR, B(31)); wl(n, ISR, 0); wl(n, IMR, B(16) | B(4) | B(9) | B(10)); mii_go(n); return 0;
}
static void a_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; u64 a = txa(n, i); d[0] = len; d[1] = B(31); d[2] = (u32)a; d[3] = (u32)(a >> 32); fence(); wl(n, TPDP, (i + 1) % n->ntx << 16); }
static int a_sent(struct nic *n, u32 i) { u32 c = rw(n, TPDC); return c < n->ntx && c != i; }
static void a_poll(struct nic *n) {
    volatile u32 *r = O(n)->rrd.virt; u32 k = 0;
    for (; k < n->nrx; k++, n->rp++) {                  // buffers come back in the order they went out, one each
        u32 i = n->rp % n->nrx, s = r[i * 4 + 3], b; if (!(s & B(31))) break; fence(); b = r[i * 4] >> 20; if (b >= n->nrx) b = i;
        nic_in(n, rxb(n, b), s & (B(20) | B(21)) || (r[i * 4] >> 16 & 15) != 1 ? 0 : (int)(s & 0x3FFF) - 4); arm(n, i);
    }
    if (k) { fence(); wl(n, RFDP, (n->rp - 1) % n->nrx); }
}
static int a_irq(struct nic *n) { u32 s = rl(n, ISR); if (!(s & ~B(31)) || s == ~0u) return 0; wl(n, ISR, s | B(31)); wl(n, ISR, 0); return NIC_WORK; }
// This one has to be told what the cable side agreed on, and doesn't start before that
static void a_link(struct nic *n) {
    struct own *o = O(n); mii_look(n); u32 v = 0;
    if (n->mbps) v = 3 | (n->full ? B(5) : 0) | B(6) | B(7) | 7 << 10 | (n->mbps == 1000 ? 2u : 1u) << 20 | B(25) | B(26) | (n->kind == ALX ? B(29) | B(30) : 0);
    if (v != o->mac) { o->mac = v; wl(n, MAC, v ? v : rl(n, MAC) & ~3u); }
}
static int a_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "master %08x phyctl %08x idle %x mac %08x rxq %08x txq %08x dma %08x rfd %x tpd %08x/%x isr %08x, phy %x %x %x", rl(n, MASTER), rl(n, PHYCTL), rl(n, IDLE), rl(n, MAC), rl(n, RXQ), rl(n, TXQ), rl(n, DMA), rl(n, RFDP), rl(n, TPDP), rw(n, TPDC), rl(n, ISR), mdr(n, 0), mdr(n, 1), mdr(n, 2)); }
static const struct nicops ops = { "atheros", a_start, a_stop, a_send, a_sent, a_poll, a_irq, a_link, a_tell };
static const struct { u16 id; u8 kind; const char *name; } chips[] = {
#define X(v, d, s) { d, L1C, s },
    NIC_L1C(X)
#undef X
#define X(v, d, s) { d, ALX, s },
    NIC_ALX(X)
#undef X
};
static int probe(struct device *d) {
    u32 k = 0; while (k < ARRLEN(chips) && chips[k].id != d->pci.device) k++;
    if (k == ARRLEN(chips)) return -1;
    struct nic *n = nic_new(d, &ops, chips[k].name, sizeof(struct own)); if (!n) return -1; if (nic_map(n, 0)) return nic_no(n, "no window to it");
    n->kind = chips[k].kind; n->mdr = mdr; n->mdw = mdw; n->gig = !strstr(n->chip, "8132") && !strstr(n->chip, "8152") && !strstr(n->chip, "8162") && !strstr(n->chip, "8172");
    u32 l = rl(n, STA), h = rl(n, STA + 4); u8 *m = n->nif.mac; m[0] = (u8)(h >> 8); m[1] = (u8)h; for (int i = 0; i < 4; i++) m[2 + i] = (u8)(l >> (24 - 8 * i));      // the firmware left it there
    return nic_go(n, 256, 8, 256, 16);
}
static const struct dev_id ids[] = {
#define X(v, d, s) { v, d, 0, 0, 0 },
    NIC_L1C(X) NIC_ALX(X)
#undef X
};
static const struct driver atheros = { "atheros", BUS_PCI, ids, ARRLEN(ids), probe };
DRIVER_REGISTER(atheros);
