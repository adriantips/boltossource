#pragma once
#include <stdint.h>

#define BLK_SECTOR 512u

typedef struct blkdev {
    char     name[16];
    char     model[48];
    uint64_t sectors;
    uint32_t sector_size;
    int      is_ssd;
    int      is_boot;
    void    *drv;
    int (*read )(struct blkdev *, uint64_t lba, uint32_t count, void *);
    int (*write)(struct blkdev *, uint64_t lba, uint32_t count, const void *);
    int (*flush)(struct blkdev *);
    int (*resume)(struct blkdev *);
} blkdev_t;

int       blk_register(const blkdev_t *dev);
int       blk_count(void);
blkdev_t *blk_get(int i);

blkdev_t *blk_fs_disk(void);
int       blk_is_blank_scratch(blkdev_t *d);

const char *blk_media(const blkdev_t *d);

int  blk_read (blkdev_t *d, uint64_t lba, uint32_t count, void *buf);
int  blk_write(blkdev_t *d, uint64_t lba, uint32_t count, const void *buf);
int  blk_flush(blkdev_t *d);

int  blk_resume_all(void);

#define BLK_MBR_SIG_OFF   510
#define BLK_MBR_PART_OFF  446
#define BLK_PART_BOLTFS   0xBF

typedef struct blk_part {
    int      present;
    uint8_t  boot;
    uint8_t  type;
    uint64_t lba_start;
    uint64_t sectors;
} blk_part;

int blk_read_mbr(blkdev_t *d, blk_part out[4]);
int blk_boltfs_partition(blkdev_t *d, blk_part *out);
int blk_write_mbr_single(blkdev_t *d, uint8_t type, uint64_t start);
