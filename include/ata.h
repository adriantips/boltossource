#pragma once
#include <stdint.h>

#define ATA_SECTOR 512u

typedef struct ata_dev {
    int       present;
    uint16_t  io_base;
    uint16_t  ctrl_base;
    uint8_t   slave;
    int       lba48;
    int       is_ssd;
    uint64_t  sectors;
    char      model[41];
} ata_dev;

void      ata_init(void);

int       ata_count(void);
ata_dev  *ata_get(int i);

ata_dev  *ata_fs_disk(void);

int       ata_flush(ata_dev *d);
int       ata_read (ata_dev *d, uint64_t lba, uint32_t count, void *buf);
int       ata_write(ata_dev *d, uint64_t lba, uint32_t count, const void *buf);

const char *ata_media(const ata_dev *d);

#define MBR_SIG_OFF    510
#define MBR_PART_OFF   446
#define ATA_PART_BOLTFS 0xBF

typedef struct ata_part {
    int      present;
    uint8_t  boot;
    uint8_t  type;
    uint64_t lba_start;
    uint64_t sectors;
} ata_part;

int ata_read_mbr(ata_dev *d, ata_part out[4]);

int ata_write_mbr_single(ata_dev *d, uint8_t type, uint64_t start);
