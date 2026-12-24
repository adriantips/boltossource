// boltkernel's disk table, except a stick that comes back gets its old seat instead of a new one.
#define blk_register blk_register_new
#include "kernel/blk.c"
#undef blk_register
unsigned g_blkfresh;       // which seats bd_scan hasn't looked at yet
int blk_register(const blkdev_t *d) { int r = -1; for (int i = 0; i < g_n; i++) if (!g_dev[i].sectors && !strcmp(g_dev[i].name, d->name)) { g_dev[i] = *d; r = i; } if (r < 0) r = blk_register_new(d); if (r >= 0) g_blkfresh |= 1u << r; return r; }
void blk_gone(const char *name) { for (int i = 0; i < g_n; i++) if (!strcmp(g_dev[i].name, name)) g_dev[i].sectors = 0; }
