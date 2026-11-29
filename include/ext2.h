#pragma once
#include <stdint.h>
#include "blk.h"

#define EXT2_NAME_MAX 255

typedef struct {
    char     name[256];
    uint32_t inode;
    uint32_t size;
    int      is_dir;
} ext2_dirent;

int  ext2_mount(blkdev_t *dev);
int  ext2_mounted(void);
const char *ext2_volume_name(void);

int  ext2_list(const char *path, ext2_dirent *out, int max);
int  ext2_read(const char *path, void *buf, uint32_t cap);
uint64_t ext2_total_bytes(void);
uint64_t ext2_free_bytes(void);
