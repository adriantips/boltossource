#pragma once
#include <stdint.h>
#include "blk.h"

#define FAT_ATTR_DIR    0x10
#define FAT_ATTR_VOLID  0x08

typedef struct {
    char     name[256];
    uint32_t size;
    uint8_t  attr;
    uint32_t cluster;
} fat_dirent;

int  fat32_mount(blkdev_t *dev);
int  fat32_mounted(void);
void fat32_unmount(void);
int  fat32_format(blkdev_t *dev, const char *label);

int  fat32_mount_at (blkdev_t *dev, uint64_t base, uint64_t span);
int  fat32_format_at(blkdev_t *dev, uint64_t base, uint64_t span, const char *label);

int  fat32_list(const char *path, fat_dirent *out, int max);

int  fat32_read(const char *path, void *buf, uint32_t max);

int64_t fat32_size(const char *path);

int  fat32_write(const char *path, const void *data, uint32_t len);

int  fat32_mkdir(const char *path);

int  fat32_flush(void);

int  fat32_write_contiguous(const char *path, const void *data, uint32_t len, uint64_t *dev_lba);
int  fat32_locate(const char *path, uint32_t *first, uint32_t *len, uint64_t *dev_lba);
int  fat32_contiguous(const char *path);
int  fat32_take(const char *path, const char *from);
int  fat32_remove(const char *path, int free_clusters);
int  fat32_where(blkdev_t **dev, uint64_t *base, uint64_t *span);

const char *fat32_label(void);
uint64_t    fat32_free_bytes(void);
uint64_t    fat32_total_bytes(void);
