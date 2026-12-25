// The three everybody cloned in the nineties: Realtek's 8139, AMD's PCnet and the NE2000. Emulators still love them.
#include "nic.h"
#include "nicids.h"

// ---- RTL8139: one long buffer in, four places to send from
enum { TSD = 0x10, TSAD = 0x20, RBSTART = 0x30, CR = 0x37, CAPR = 0x38, IMR = 0x3C, ISR = 0x3E, TCR = 0x40, RCR = 0x44, LOCK = 0x50, CFG1 = 0x52, MSR = 0x58, BMCR = 0x62 };
#define RING 32768u
static void rt_stop(struct nic *n) { ww(n, IMR, 0); wb(n, CR, 0x10); for (int i = 0; i < 1000 && rb(n, CR) & 0x10; i++) delay_us(10); ww(n, ISR, 0xFFFF); }
static int rt_start(struct nic *n) {
    if (rl(n, TCR) == ~0u) return -1;
    wb(n, LOCK, 0xC0); wb(n, CFG1, 0); wb(n, LOCK, 0); wl(n, RBSTART, (u32)n->rb.phys); wl(n, 8, ~0u); wl(n, 12, ~0u); wb(n, CR, 0xC); wl(n, RCR, 0xE | B(7) | 7 << 8 | 2 << 11 | 7 << 13); wl(n, TCR, 3 << 24 | 6 << 8); ww(n, CAPR, 0xFFF0); ww(n, IMR, 0x75); return 0;
}
static void rt_send(struct nic *n, u32 i, u32 len) { wl(n, TSAD + i * 4, (u32)txa(n, i)); wl(n, TSD + i * 4, len | 8u << 16); }
static int rt_sent(struct nic *n, u32 i) { u32 s = rl(n, TSD + i * 4); if (s & B(30)) wl(n, TCR, rl(n, TCR) | 1); return s & (B(15) | B(14) | B(30)) ? 1 : 0; }
static void rt_poll(struct nic *n) {
    const u8 *b = n->rb.virt;
    for (int k = 0; k < 256 && !(rb(n, CR) & 1); k++) {
        u32 o = n->rp % RING, h = *(const volatile u32 *)(b + o), len = h >> 16; if (len == 0xFFF0) break;         // still being written
        if (!(h & 1) || len < 64 || len > 1522) { n->nif.rx_dropped++; wb(n, CR, 4); wb(n, CR, 0xC); wl(n, RCR, 0xE | B(7) | 7 << 8 | 2 << 11 | 7 << 13); ww(n, CAPR, 0xFFF0); n->rp = 0; break; }      // lost its place
        nic_in(n, b + o + 4, (int)len - 4); n->rp = ((o + len + 7) & ~3u) % RING; ww(n, CAPR, n->rp - 16);
    }
}
static int rt_irq(struct nic *n) { u32 s = rw(n, ISR); if (!s || s == 0xFFFF) return 0; ww(n, ISR, s); return NIC_WORK | (s & 0x20 ? NIC_LINK : 0); }
static void rt_link(struct nic *n) { u32 s = rb(n, MSR); n->mbps = s & 4 ? 0 : s & 8 ? 10 : 100; n->full = rw(n, BMCR) >> 8 & 1; }
static int rt_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "cmd %02x tcr %08x rcr %08x media %02x at %u", rb(n, CR), rl(n, TCR), rl(n, RCR), rb(n, MSR), n->rp); }
static const struct nicops rt = { "rtl8139", rt_start, rt_stop, rt_send, rt_sent, rt_poll, rt_irq, rt_link, rt_tell };
static int rt_probe(struct device *d) {
    if (d->pci.vendor == 0x10EC && d->pci.device == 0x8139 && d->pci.revision == 0x20) kprintf("[rtl8139] a C+ one, treating it like its older sister\n");
    struct nic *n = nic_new(d, &rt, "Realtek RTL8139", 0); if (!n) return -1; if (nic_port(n, 0) && nic_map(n, 1)) return nic_no(n, "no window to it");
    for (u32 i = 0; i < 6; i++) n->nif.mac[i] = rb(n, i);
    return nic_go(n, RING / SLOT + 2, 4, 4, 4);
}

// ---- PCnet: rings like everybody else, behind two ports
static u32 cr(struct nic *n, u32 a) { outl((u16)(n->io + 0x14), a); return inl((u16)(n->io + 0x10)); }
static void cw(struct nic *n, u32 a, u32 v) { outl((u16)(n->io + 0x14), a); outl((u16)(n->io + 0x10), v); }
static u32 bc(struct nic *n, u32 a) { outl((u16)(n->io + 0x14), a); return inl((u16)(n->io + 0x1C)); }
static void bw(struct nic *n, u32 a, u32 v) { outl((u16)(n->io + 0x14), a); outl((u16)(n->io + 0x1C), v); }
static void pc_stop(struct nic *n) { cw(n, 0, 4); delay_us(20); }
static void pc_arm(struct nic *n, u32 i) { u32 *d = (u32 *)n->rd.virt + i * 4; d[0] = (u32)rxa(n, i); d[2] = 0; fence(); d[1] = B(31) | 0xF000 | ((-1536) & 0xFFF); }
static int pc_start(struct nic *n) {
    u32 *b = (u32 *)((u8 *)n->td.virt + n->ntx * 16); for (u32 i = 0; i < n->nrx; i++) pc_arm(n, i); memset(n->td.virt, 0, n->ntx * 16);
    bw(n, 20, 2); bw(n, 2, bc(n, 2) | 2);               // 32 bits, and find the cable yourself
    b[0] = (u32)__builtin_ctz(n->ntx) << 28 | (u32)__builtin_ctz(n->nrx) << 20; memcpy(b + 1, n->nif.mac, 6); ((u16 *)b)[5] = 0; b[3] = b[4] = ~0u; b[5] = (u32)n->rd.phys; b[6] = (u32)n->td.phys; fence();
    u32 a = (u32)n->td.phys + n->ntx * 16; cw(n, 1, a & 0xFFFF); cw(n, 2, a >> 16); cw(n, 3, 0); cw(n, 4, 0x0915); cw(n, 0, 1);
    for (int i = 0; i < 1000 && !(cr(n, 0) & 0x100); i++) delay_us(20);
    if (!(cr(n, 0) & 0x100)) return -1;
    cw(n, 0, 0x142); return 0;
}
static void pc_send(struct nic *n, u32 i, u32 len) { u32 *d = (u32 *)n->td.virt + i * 4; d[0] = (u32)txa(n, i); d[2] = 0; fence(); d[1] = B(31) | 3u << 24 | 0xF000 | (-len & 0xFFF); fence(); cw(n, 0, 0x48); }
static int pc_sent(struct nic *n, u32 i) { return !(((volatile u32 *)n->td.virt)[i * 4 + 1] & B(31)); }
static void pc_poll(struct nic *n) { for (u32 k = 0; k < n->nrx; k++, n->rp++) { u32 i = n->rp % n->nrx; volatile u32 *d = (volatile u32 *)n->rd.virt + i * 4; u32 s = d[1]; if (s & B(31)) break; fence(); nic_in(n, rxb(n, i), s & B(30) || (s >> 24 & 3) != 3 ? 0 : (int)(d[2] & 0xFFF) - 4); pc_arm(n, i); } }
static int pc_irq(struct nic *n) { u32 s = cr(n, 0); if (!(s & 0x80) || s == ~0u) return 0; cw(n, 0, (s & 0xFF00 & ~0x8000u) | 0x40); return NIC_WORK; }
static void pc_link(struct nic *n) { u32 id = (cr(n, 88) >> 12 | cr(n, 89) << 4) & 0xFFFF; n->full = id >= 0x2623; n->mbps = !(bc(n, 4) >> 15 & 1) ? 0 : n->full ? 100 : 10; }
static int pc_tell(struct nic *n, char *b, int cap) { return snprintf(b, (u64)cap, "csr0 %04x csr4 %04x bcr4 %04x bcr18 %04x", cr(n, 0), cr(n, 4), bc(n, 4), bc(n, 18)); }
static const struct nicops pc = { "pcnet", pc_start, pc_stop, pc_send, pc_sent, pc_poll, pc_irq, pc_link, pc_tell };
static int pc_probe(struct device *d) {
    struct nic *n = nic_new(d, &pc, "AMD PCnet", 0); if (!n) return -1; if (nic_port(n, 0)) return nic_no(n, "no window to it");
    inl((u16)(n->io + 0x18)); inw((u16)(n->io + 0x14)); delay_us(100); outl((u16)(n->io + 0x10), 0); delay_us(10);         // start over, and talk 32 bits at a time from here
    for (u32 i = 0; i < 2; i++) { u32 v = inl((u16)(n->io + i * 4)); memcpy(n->nif.mac + i * 4, &v, i ? 2 : 4); }
    return nic_go(n, 128, 16, 128, 17);                 // the odd byte each is room for the start block after the ring
}

// ---- NE2000: no memory access at all, every byte goes through a port
enum { PAGE_TX = 0x40, PAGE_RX = 0x46, PAGE_END = 0x80 };
static void ne_at(struct nic *n, u32 a, u32 len, u32 c) { wb(n, 0xA, len); wb(n, 0xB, len >> 8); wb(n, 8, a); wb(n, 9, a >> 8); wb(n, 0, c); }
static void ne_done(struct nic *n) { for (int i = 0; i < 2000 && !(rb(n, 7) & 0x40); i++) delay_us(1); wb(n, 7, 0x40); }
static void ne_get(struct nic *n, u32 a, u8 *b, u32 len) { len = (len + 1) & ~1u; ne_at(n, a, len, 0xA); for (u32 i = 0; i < len; i += 2) { u16 w = inw((u16)(n->io + 0x10)); memcpy(b + i, &w, 2); } ne_done(n); }
static void ne_stop(struct nic *n) { wb(n, 0, 0x21); wb(n, 0xF, 0); delay_us(2000); wb(n, 7, 0xFF); }
static int ne_start(struct nic *n) {
    if (rb(n, 0) == 0xFF) return -1;
    wb(n, 0, 0x21); wb(n, 0xE, 0x49); wb(n, 0xA, 0); wb(n, 0xB, 0); wb(n, 0xC, 0x20); wb(n, 0xD, 2); wb(n, 1, PAGE_RX); wb(n, 2, PAGE_END); wb(n, 3, PAGE_RX); wb(n, 7, 0xFF);
    wb(n, 0, 0x61); for (u32 i = 0; i < 6; i++) wb(n, 1 + i, n->nif.mac[i]); for (u32 i = 0; i < 8; i++) wb(n, 8 + i, 0xFF); wb(n, 7, PAGE_RX + 1);
    wb(n, 0, 0x22); wb(n, 0xD, 0); wb(n, 0xC, 0xC); wb(n, 0xF, 0x1B); return 0;
}
static void ne_send(struct nic *n, u32 i, u32 len) {
    const u16 *b = (const u16 *)txb(n, i); wb(n, 7, 0x40); ne_at(n, PAGE_TX << 8, (len + 1) & ~1u, 0x12); for (u32 k = 0; k < (len + 1) / 2; k++) outw((u16)(n->io + 0x10), b[k]); ne_done(n);
    wb(n, 4, PAGE_TX); wb(n, 5, len); wb(n, 6, len >> 8); wb(n, 0, 0x26);
}
static int ne_sent(struct nic *n, u32 i) { (void)i; return !(rb(n, 0) & 4); }
static void ne_poll(struct nic *n) {
    for (int k = 0; k < 64; k++) {
        wb(n, 0, 0x62); u32 cur_ = rb(n, 7); wb(n, 0, 0x22); u32 p = rb(n, 3) + 1u; if (p >= PAGE_END) p = PAGE_RX; if (p == cur_) break;
        u8 h[4]; ne_get(n, p << 8, h, 4); u32 len = (u32)h[2] | (u32)h[3] << 8;
        if (h[1] < PAGE_RX || h[1] >= PAGE_END || len < 18 || len > 1526) { n->nif.rx_dropped++; wb(n, 3, cur_ == PAGE_RX ? PAGE_END - 1 : cur_ - 1); break; }       // lost the thread, skip to the end
        u8 *b = rxb(n, 0); u32 a = (p << 8) + 4, l = len - 4, room = (PAGE_END << 8) - a; if (l > room) { ne_get(n, a, b, room); ne_get(n, PAGE_RX << 8, b + room, l - room); } else ne_get(n, a, b, l);
        nic_in(n, b, h[0] & 1 ? (int)l : 0); wb(n, 3, h[1] == PAGE_RX ? PAGE_END - 1 : h[1] - 1);
    }
}
static int ne_irq(struct nic *n) { u32 s = rb(n, 7) & 0xBF; if (!s || s == 0xBF) return 0; wb(n, 7, s); return NIC_WORK; }
static void ne_link(struct nic *n) { n->mbps = 10; n->full = 0; }        // it has no idea
static const struct nicops ne = { "ne2k", ne_start, ne_stop, ne_send, ne_sent, ne_poll, ne_irq, ne_link, 0 };
static int ne_probe(struct device *d) {
    struct nic *n = nic_new(d, &ne, "NE2000", 0); if (!n) return -1; if (nic_port(n, 0)) return nic_no(n, "no window to it");
    wb(n, 0x1F, rb(n, 0x1F)); delay_us(2000); wb(n, 7, 0xFF); wb(n, 0, 0x21); wb(n, 0xE, 0x49); u8 b[32]; ne_get(n, 0, b, 32); for (u32 i = 0; i < 6; i++) n->nif.mac[i] = b[i * 2];
    return nic_go(n, 1, 4, 1, 4);
}
#define X(v, d, s) { v, d, 0, 0, 0 },
static const struct dev_id rt_ids[] = { NIC_R8139(X) }, pc_ids[] = { NIC_PCNET(X) }, ne_ids[] = { NIC_NE2K(X) };
static const struct driver d_rt = { "rtl8139", BUS_PCI, rt_ids, ARRLEN(rt_ids), rt_probe }, d_pc = { "pcnet", BUS_PCI, pc_ids, ARRLEN(pc_ids), pc_probe }, d_ne = { "ne2k", BUS_PCI, ne_ids, ARRLEN(ne_ids), ne_probe };
DRIVER_REGISTER(d_rt); DRIVER_REGISTER(d_pc); DRIVER_REGISTER(d_ne);
