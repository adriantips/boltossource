// A trip to a disk and back, for some pages that lie in a row there. Many can be on the road at once.
#pragma once
#include "block.h"
struct pci_dev;
enum { READ, WRITE, FLUSH };
struct trip {
    struct trip *next, *prev; struct bdev *b, *w; u64 lba, at; u32 secs; int n, slot, err; u8 how, gen, out, done, tries;     // at: when it left. out: the driver has it
    void **va; void (*fin)(struct trip *);                          // fin runs under the big lock and must not sleep. Without one, somebody is waiting
    void (*say)(void *arg, void **va, int n, long err); void *arg; struct waitq q;
};
struct dops {
    int max, patience, alone;                                       // pages in one trip, seconds before we worry, and whether a flush wants the road to itself
    void (*meet)(struct bdev *w);                                   // first time they see each other: how much it can take, and how many at once
    int  (*go)(struct bdev *w, struct trip *t);                     // off it goes. It comes back through trip_back()
    void (*look)(struct bdev *w);                                   // is anyone back? For when nobody rings
    void (*help)(struct bdev *w);                                   // something went wrong out there. May sleep
    int  (*rw)(struct bdev *w, u64 lba, u32 secs, void **va, int n, int wr), (*flush)(struct bdev *w);       // or, for a disk that does one thing at a time: the whole trip, right here
};
void trip_back(struct trip *t, int err), nvme_tell(void), sata_tell(void);
void disk_open(struct bdev *w), disk_rest(struct bdev *w), disk_grab(struct bdev *w), disk_let(struct bdev *w), disk_hurt(struct bdev *w), disk_torn(struct bdev *w);
extern const struct dops nvme_ops, sata_ops, usb_ops, old_ops;
int msi_new(void (*h)(struct registers *)), pci_nth(int cls, int sub, int nth, struct pci_dev *o);
