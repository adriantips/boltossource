// What the lean kernel leaves out, answered politely: no APIC (the PIC does
// fine), no disks (the file tree lives in RAM), no network, one user.
#include <stdint.h>
#include "blk.h"
#include "interrupts.h"
#include "netaddr.h"
#include "socket.h"
#include "http.h"
#include "ns.h"

int  apic_active(void) { return 0; }
void lapic_eoi(void) { }
void ioapic_mask_irq(uint8_t irq, int masked) { (void)irq; (void)masked; }
void ioapic_route_pci_irq(uint8_t irq, uint8_t vector) { (void)irq; (void)vector; }

blkdev_t   *blk_fs_disk(void) { return 0; }
int         blk_read(blkdev_t *d, uint64_t lba, uint32_t n, void *b) { (void)d; (void)lba; (void)n; (void)b; return -1; }
int         blk_write(blkdev_t *d, uint64_t lba, uint32_t n, const void *b) { (void)d; (void)lba; (void)n; (void)b; return -1; }
int         blk_flush(blkdev_t *d) { (void)d; return -1; }
const char *blk_media(const blkdev_t *d) { (void)d; return "none"; }
int         blk_is_blank_scratch(blkdev_t *d) { (void)d; return 0; }
int         blk_boltfs_partition(blkdev_t *d, blk_part *o) { (void)d; (void)o; return -1; }
int         blk_write_mbr_single(blkdev_t *d, uint8_t t, uint64_t s) { (void)d; (void)t; (void)s; return -1; }

void core_write(int pid, const char *exe, struct registers *r) { (void)pid; (void)exe; (void)r; }
uint32_t notify_post(int level, const char *s, const char *t) { (void)level; (void)s; (void)t; return 0; }
uint32_t notify_error(const char *s, const char *t) { (void)s; (void)t; return 0; }
int  users_current_uid(void) { return 0; }
int  users_current_gid(void) { return 0; }
void gfx_mask(int x, int y, const uint8_t *m, int mw, int mh, int ms, uint32_t c, int a) {
    (void)x; (void)y; (void)m; (void)mw; (void)mh; (void)ms; (void)c; (void)a;
}

// no network: the socket syscalls exist and say no
netaddr netaddr_v6(const ip6_addr *a) { netaddr n = {0}; (void)a; return n; }
int  dns_resolve(const char *h, uint32_t *ip, uint32_t t) { (void)h; (void)ip; (void)t; return 0; }
int  dns_resolve6(const char *h, ip6_addr *o, uint32_t t) { (void)h; (void)o; (void)t; return 0; }
struct file *sock_create(int d, int t) { (void)d; (void)t; return 0; }
int  sock_connect(struct file *f, uint32_t ip, uint16_t p, uint32_t t) { (void)f; (void)ip; (void)p; (void)t; return -1; }
int  sock_connect_addr(struct file *f, const netaddr *a, uint16_t p, uint32_t t) { (void)f; (void)a; (void)p; (void)t; return -1; }
int  sock_listen(struct file *f, uint16_t p) { (void)f; (void)p; return -1; }
struct file *sock_accept(struct file *f, uint32_t *ip, uint16_t *p, uint32_t t) { (void)f; (void)ip; (void)p; (void)t; return 0; }
struct file *sock_accept_addr(struct file *f, netaddr *a, uint16_t *p, uint32_t t) { (void)f; (void)a; (void)p; (void)t; return 0; }
ns_tree *devnet_tree(void) { return 0; }
ns_tree *devfb_tree(void)  { return 0; }
ns_tree *devsrv_tree(void) { return 0; }
ns_tree *p9_mount(const char *s, const char *a) { (void)s; (void)a; return 0; }
int  http_get(const char *u, char *o, uint32_t c, int *st, char *loc, uint32_t lc) {
    (void)u; (void)o; (void)c; (void)loc; (void)lc; if (st) *st = 0; return -1;
}
