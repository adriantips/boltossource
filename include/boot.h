#pragma once
#include <stdint.h>

struct bootinfo {
    uint64_t fb_addr;
    uint32_t fb_width, fb_height, fb_pitch, fb_bpp;
    uint32_t e820_count;
    uint32_t e820_addr;
    uint32_t boot_flags;
    uint32_t boot_drive;
} __attribute__((packed));

#define BOOT_SAFE      0x00000001u
#define BOOT_RECOVERY  0x00000002u
#define BOOT_FSCK      0x00000004u
#define BOOT_UEFI      0x00000008u

#define BOOT_HDR_LBA     33u
#define BOOT_KERNEL_LBA  34u
#define BOOT_HDR_MAGIC   "BOLTBHDR"

struct boot_header {
    char     magic[8];
    uint32_t version;
    uint32_t kernel_lba;
    uint32_t kernel_sectors;
    uint32_t kernel_bytes;
    uint32_t flags;
    uint32_t kernel_sum;
    uint32_t checksum;
} __attribute__((packed));

#define BOOT_HDR_VERSION 2u

uint32_t    boot_flags(void);
int         boot_is_safe(void);
int         boot_is_recovery(void);
const char *boot_mode_name(void);
