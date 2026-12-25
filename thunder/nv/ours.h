#pragma once
// NVIDIA's types first, then ours. Both sides like the names MIN and MAX.
#include "cpuopsys.h"
#include "nvtypes.h"
#include "nvstatus.h"
#include "nvmisc.h"
#include "nv.h"
#include "os-interface.h"
#include "nv-gpu-info.h"
#undef MIN
#undef MAX
#undef NORETURN
#include "k.h"
#include "hw.h"
#include "vmm.h"

struct nap { struct nap *next; struct task *t; int wr; volatile int up; };
struct gate { lk_t l; int n, w; struct nap *q; };        // a semaphore, a mutex or a reader/writer lock, first come first served
void gate_set(struct gate *g, int n); int gate_down(struct gate *g, int hard); void gate_up(struct gate *g);
void *km(u64 n), *kmz(u64 n); void kmf(void *p); int may_nap(void); void nap_us(u64 us);

struct job { struct job *next; void (*fn)(void *); void *a; };
struct os_work_queue { lk_t l; struct job *h, *t; struct gate g; };
void q_start(struct os_work_queue *q, const char *name), q_push(struct os_work_queue *q, struct job *j);

// Memory the card and programs share. Everyone who maps it holds a ref.
struct nvmem { volatile int ref; u32 np; u8 contig, cache, user; int order; struct page **up; u64 pa[]; };
struct nvmap { int ok, dev, cache, wr; struct nvmem *m; u64 idx, pa, len; };
struct nvev { struct nvev *next; nv_event_t e; };
// One per open of /dev/nvidia*.
struct nvf { nv_file_private_t p; int minor; struct file *f; struct waitq wq; lk_t l; struct nvev *h, *t; int plain; struct nvmap map; struct nvf *ring; int rung; void *kms; };
struct card { nv_state_t nv; struct pci_dev pd; int up, vec; struct gate irq; struct os_work_queue q; struct timer rc; struct job rcj; volatile int rcon, rcbusy; };
extern struct card g_card; extern int g_have; extern nv_state_t g_ctl;
struct nvf *nvf_of(struct file *f); void bell(struct nvf *n);
extern const struct fops nv_fops; int kms_start(void);
