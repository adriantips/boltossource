#pragma once
#include <stdint.h>
#include <stddef.h>

#define O_RDONLY 0x000
#define O_WRONLY 0x001
#define O_RDWR   0x002
#define O_CREAT  0x040
#define O_TRUNC  0x200
#define O_APPEND 0x400

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

struct file;

typedef struct file_ops {
    int64_t (*read )(struct file *f, void *buf, uint64_t len);
    int64_t (*write)(struct file *f, const void *buf, uint64_t len);
    int64_t (*lseek)(struct file *f, int64_t off, int whence);
    void    (*close)(struct file *f);
} file_ops;

typedef struct file {
    const file_ops *ops;
    void           *priv;
    uint64_t        pos;
    int             flags;
} file;

typedef struct { uint64_t size; int is_dir; } vstat;

void    vfs_init(void);
file   *vfs_open (const char *path, int flags);
int64_t vfs_read (file *f, void *buf, uint64_t len);
int64_t vfs_write(file *f, const void *buf, uint64_t len);
int64_t vfs_lseek(file *f, int64_t off, int whence);
void    vfs_close(file *f);
int     vfs_fstat(file *f, vstat *st);
