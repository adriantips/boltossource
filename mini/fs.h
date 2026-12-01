#pragma once
#include <stdint.h>

#define FS_NAME 128
#define FS_PATH 256

typedef struct {
    char     name[FS_NAME];
    uint32_t size;
    uint8_t  dir;
    uint16_t date, time;
} fs_ent_t;

// Anything with 512-byte sectors the FAT code can sit on: the card, or a USB stick.
typedef struct {
    const char *who;   // "The USB stick", for messages
    int (*read)(uint64_t lba, void *buf, uint32_t n);
    int (*write)(uint64_t lba, const void *buf, uint32_t n);
} blkdev_t;

int  fs_mount(void);
int  fs_attach(const blkdev_t *dev, char *label, int cap);   // a stick's FAT32, at /USB
void fs_detach(void);
int  fs_ready(void);
const char *fs_why(void);
int  fs_list(const char *dir, fs_ent_t *out, int max);
int  fs_stat(const char *path, fs_ent_t *out);
int  fs_read(const char *path, char **out, uint32_t *len);
int  fs_write(const char *path, const void *data, uint32_t len);
int  fs_install_kernel(const void *data, uint32_t len);
int  fs_mkdir(const char *path);
int  fs_remove(const char *path);
int  fs_rename(const char *from, const char *to);
int  fs_space(uint64_t *free, uint64_t *total);
int  fs_join(const char *cwd, const char *rel, char *out, int cap);
const char *fs_basename(const char *path);
void fs_date_str(uint16_t date, uint16_t time, char *out, int cap);
int  fs_debug(char *out, int cap);

void fs_keep_restore(void);
void fs_keep_changed(void);
void fs_poll(void);
