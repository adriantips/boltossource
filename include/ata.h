#pragma once
#include <stdint.h>

/* ATA/IDE PIO (drivers/ata.c) over the legacy ports. HDDs and SSDs speak the same
 * commands; IDENTIFY word 217 tells them apart. */

#define ATA_SECTOR 512u

typedef struct ata_dev {
    int       present;
    uint16_t  io_base;     /* command block base (0x1F0 / 0x170)            */
    uint16_t  ctrl_base;   /* control block base (0x3F6 / 0x376)           */
    uint8_t   slave;       /* 0 = master, 1 = slave                         */
    int       lba48;       /* 48-bit addressing supported                   */
    int       is_ssd;      /* 1 = SSD (rotation rate 1), 0 = HDD/unknown    */
    uint64_t  sectors;     /* total addressable 512-byte sectors            */
    char      model[41];   /* IDENTIFY model string, trimmed + NUL-term     */
} ata_dev;

/* Probe all four legacy ATA slots and fill the device table. Idempotent. */
void      ata_init(void);

/* Present-disk accessors (index 0..ata_count()-1, probe order). */
int       ata_count(void);
ata_dev  *ata_get(int i);

/* The disk the filesystem should persist to: the first present ATA disk that
 * is NOT the boot disk (primary master). NULL if none -> FS stays RAM-only. */
ata_dev  *ata_fs_disk(void);

/* Sector I/O. lba/count in 512-byte sectors. Return 0 on success, -1 on error
 * (absent disk, out-of-range LBA, or controller error/timeout). */
int       ata_flush(ata_dev *d);            /* FLUSH CACHE: cache -> media */
int       ata_read (ata_dev *d, uint64_t lba, uint32_t count, void *buf);
int       ata_write(ata_dev *d, uint64_t lba, uint32_t count, const void *buf);

const char *ata_media(const ata_dev *d);   /* "SSD" / "HDD" */

/* MBR partition table at LBA 0: 446 bytes of code, four 16-byte entries, then 0x55AA. */
#define MBR_SIG_OFF    510         /* offset of the 0x55 0xAA boot signature   */
#define MBR_PART_OFF   446         /* offset of the first partition entry      */
#define ATA_PART_BOLTFS 0xBF       /* private partition type byte for BoltFS   */

typedef struct ata_part {
    int      present;      /* 1 = non-empty entry (type != 0, length != 0)     */
    uint8_t  boot;         /* 0x80 = active/bootable                           */
    uint8_t  type;         /* partition type byte                              */
    uint64_t lba_start;    /* first LBA of the partition                       */
    uint64_t sectors;      /* partition length in 512-byte sectors            */
} ata_part;

/* Parse d's MBR into out[4]. Returns the count of non-empty primary partitions
 * (0..4), or -1 on a read error or a missing 0x55AA signature. */
int ata_read_mbr(ata_dev *d, ata_part out[4]);

/* Write a fresh MBR holding a single partition of `type` spanning the disk from
 * LBA `start` to the end (other three entries cleared). Returns 0 on success. */
int ata_write_mbr_single(ata_dev *d, uint8_t type, uint64_t start);
