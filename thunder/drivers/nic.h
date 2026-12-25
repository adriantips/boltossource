// What all network cards have in common, so a driver only has to know its own chip.
#pragma once
#include "k.h"
#include "hw.h"
#include "io.h"
#include "dma.h"
#include "mmio.h"
#include "netif.h"
#include "driver.h"
#include "timeout.h"
#define B(n) (1u << (n))
#define SLOT 2048u                                      // room for one frame, coming or going
enum { NIC_WORK = 1, NIC_LINK = 2 };

struct nic;
struct nicops {
    const char *name;
    int  (*start)(struct nic *n);                       // from cold to receiving. Has a thread of its own, so it may nap
    void (*stop)(struct nic *n);                        // no writing to our memory after this
    void (*send)(struct nic *n, u32 i, u32 len);        // the frame is in txb(n, i) already
    int  (*sent)(struct nic *n, u32 i);                 // is the card done with that one?
    void (*poll)(struct nic *n);                        // see what came in
    int  (*irq)(struct nic *n);                         // NIC_ bits, 0 if it wasn't you. Has to make it stop asking
    void (*link)(struct nic *n);                        // fills in mbps (0: no cable) and full
    int  (*tell)(struct nic *n, char *b, int cap);      // for the report
};
struct nic {
    struct netif nif; const struct nicops *op; struct pci_dev pd; const char *chip; int kind;
    volatile void *r; u16 io;                           // its registers, one way or the other
    u64 top; struct dma_buf rd, td, rb, tb; u32 nrx, ntx, rp, wp, dp;      // rings and buffers, below top if it says so. rp, wp and dp only ever go up
    int up, dead, vec, line, mbps, full, deaf, falls, phy, gig; u32 irqs, seen; u64 looked, moved; void *x;
    int (*mdr)(struct nic *n, int reg); void (*mdw)(struct nic *n, int reg, int v);
    struct nic *next;
};
extern struct nic *g_nics;

static inline u32  rl(struct nic *n, u32 a) { return n->r ? mmio_read32(n->r, a) : inl((u16)(n->io + a)); }
static inline u16  rw(struct nic *n, u32 a) { return n->r ? mmio_read16(n->r, a) : inw((u16)(n->io + a)); }
static inline u8   rb(struct nic *n, u32 a) { return n->r ? mmio_read8(n->r, a) : inb((u16)(n->io + a)); }
static inline void wl(struct nic *n, u32 a, u32 v) { if (n->r) mmio_write32(n->r, a, v); else outl((u16)(n->io + a), v); }
static inline void ww(struct nic *n, u32 a, u32 v) { if (n->r) mmio_write16(n->r, a, (u16)v); else outw((u16)(n->io + a), (u16)v); }
static inline void wb(struct nic *n, u32 a, u32 v) { if (n->r) mmio_write8(n->r, a, (u8)v); else outb((u16)(n->io + a), (u8)v); }
static inline u8  *rxb(struct nic *n, u32 i) { return (u8 *)n->rb.virt + i * SLOT; }
static inline u8  *txb(struct nic *n, u32 i) { return (u8 *)n->tb.virt + i * SLOT; }
static inline u64  rxa(struct nic *n, u32 i) { return n->rb.phys + i * SLOT; }
static inline u64  txa(struct nic *n, u32 i) { return n->tb.phys + i * SLOT; }
static inline void fence(void) { __asm__ volatile("" ::: "memory"); }

struct nic *nic_new(struct device *d, const struct nicops *op, const char *chip, u64 extra);      // awake, but quiet
int  nic_map(struct nic *n, int bar), nic_port(struct nic *n, int bar);                 // 0: fine
int  nic_no(struct nic *n, const char *why);                                            // give up on it
int  nic_go(struct nic *n, u32 nrx, u32 rxd, u32 ntx, u32 txd);                         // descriptors of rxd and txd bytes, then everything else
void nic_in(struct nic *n, const u8 *p, int len);                                       // a frame came, without its checksum. Less than 14 means a bad one
void nap(int ms); int until(struct nic *n, u32 a, u32 mask, u32 want, int ms);          // 1: it happened
int  mii_find(struct nic *n), mii_go(struct nic *n); void mii_look(struct nic *n);      // the part that talks to the cable, all of them speak this
void nic_add(struct nic *n), nic_del(struct nic *n);                                    // for the ones that come and go
int  nic_ok(const u8 *mac); void nic_made_up(u8 *mac);
void net_kick(void);
