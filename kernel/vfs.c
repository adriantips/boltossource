#include <stdint.h>
#include <stddef.h>
#include "buildid.h"
#include "vfs.h"
#include "fs.h"
#include "ns.h"
#include "kheap.h"
#include <stdio.h>
#include "string.h"
#include "serial.h"
#include "pmm.h"
#include "kheap.h"

static const file_ops ramfs_ops;
static const file_ops dev_ops;
static const file_ops proc_ops;

void vfs_init(void) {   }

static file *file_new(const file_ops *ops, void *priv, int flags) {
    file *f = (file *)kmalloc(sizeof(file));
    if (!f) return 0;
    f->ops = ops; f->priv = priv; f->pos = 0; f->flags = flags;
    return f;
}

static int64_t ramfs_read(file *f, void *buf, uint64_t len) {
    fs_node *n = (fs_node *)f->priv;
    if (!n || n->is_dir) return -1;
    if (f->pos >= n->size) return 0;
    uint64_t avail = n->size - f->pos;
    if (len > avail) len = avail;
    memcpy(buf, n->data + f->pos, len);
    f->pos += len;
    return (int64_t)len;
}
static int64_t ramfs_write(file *f, const void *buf, uint64_t len) {
    fs_node *n = (fs_node *)f->priv;
    if (!n || n->is_dir) return -1;
    if (f->pos >= n->size) {
        if (f->pos > n->size) {                  // a hole: fill with zeros
            static const uint8_t z[64];
            while (n->size < f->pos) {
                uint32_t k = f->pos - n->size > sizeof z ? sizeof z : (uint32_t)(f->pos - n->size);
                if (fs_append(n, z, k) != 0) return -1;
            }
        }
        if (fs_append(n, buf, (uint32_t)len) != 0) return -1;
    } else {
        uint64_t end = f->pos + len;
        uint32_t nsz = end > n->size ? (uint32_t)end : n->size;
        uint8_t *tmp = (uint8_t *)kmalloc(nsz ? nsz : 1);
        if (!tmp) return -1;
        memcpy(tmp, n->data, n->size);
        memcpy(tmp + f->pos, buf, len);
        int rc = fs_write(n, tmp, nsz);
        kfree(tmp);
        if (rc != 0) return -1;
    }
    f->pos += len;
    return (int64_t)len;
}
static int64_t ramfs_lseek(file *f, int64_t off, int whence) {
    fs_node *n = (fs_node *)f->priv;
    int64_t base = whence == SEEK_CUR ? (int64_t)f->pos
                 : whence == SEEK_END ? (int64_t)n->size : 0;
    int64_t np = base + off;
    if (np < 0) return -1;
    f->pos = (uint64_t)np;
    return np;
}
static void ramfs_close(file *f) { (void)f; }
static const file_ops ramfs_ops = { ramfs_read, ramfs_write, ramfs_lseek, ramfs_close };

enum { DEV_NULL = 1, DEV_ZERO, DEV_CONSOLE };

static int64_t dev_read(file *f, void *buf, uint64_t len) {
    switch ((int)(uintptr_t)f->priv) {
    case DEV_ZERO:    memset(buf, 0, len); return (int64_t)len;
    case DEV_NULL:    return 0;
    case DEV_CONSOLE: return 0;
    }
    return -1;
}
static int64_t dev_write(file *f, const void *buf, uint64_t len) {
    switch ((int)(uintptr_t)f->priv) {
    case DEV_CONSOLE: {
        const char *p = (const char *)buf;
        for (uint64_t i = 0; i < len; i++) serial_putc(p[i]);
        return (int64_t)len;
    }
    case DEV_NULL:
    case DEV_ZERO:    return (int64_t)len;
    }
    return -1;
}
static int64_t dev_lseek(file *f, int64_t off, int whence) { (void)f;(void)off;(void)whence; return 0; }
static void    dev_close(file *f) { (void)f; }
static const file_ops dev_ops = { dev_read, dev_write, dev_lseek, dev_close };

static file *dev_open(const char *name, int flags) {
    int id = 0;
    if      (!strcmp(name, "null"))    id = DEV_NULL;
    else if (!strcmp(name, "zero"))    id = DEV_ZERO;
    else if (!strcmp(name, "console")) id = DEV_CONSOLE;
    else if (!strcmp(name, "tty"))     id = DEV_CONSOLE;
    else return 0;
    return file_new(&dev_ops, (void *)(uintptr_t)id, flags);
}

typedef struct { uint8_t *data; uint64_t len; } procbuf;

static char *put_str(char *o, const char *s) { while (*s) *o++ = *s++; return o; }
static char *put_u64(char *o, uint64_t v) {
    char tmp[24]; int i = 0;
    if (v == 0) tmp[i++] = '0';
    while (v) { tmp[i++] = (char)('0' + v % 10); v /= 10; }
    while (i) *o++ = tmp[--i];
    return o;
}

static procbuf *proc_gen(const char *path) {
    char *buf = (char *)kmalloc(512);
    if (!buf) return 0;
    char *o = buf;
    if (!strcmp(path, "/proc/meminfo")) {
        uint64_t total = pmm_total_count() * 4096, freeb = pmm_free_count() * 4096;
        kheap_stats h; kheap_get_stats(&h);
        o = put_str(o, "PhysTotal: "); o = put_u64(o, total >> 10);   o = put_str(o, " kB\n");
        o = put_str(o, "PhysFree:  "); o = put_u64(o, freeb >> 10);   o = put_str(o, " kB\n");
        o = put_str(o, "KHeapUsed: "); o = put_u64(o, h.used >> 10);  o = put_str(o, " kB\n");
        o = put_str(o, "KHeapTotal:"); o = put_u64(o, h.total >> 10); o = put_str(o, " kB\n");
        o = put_str(o, "KHeapAvail:"); o = put_u64(o, h.free_bytes >> 10); o = put_str(o, " kB\n");
        o = put_str(o, "KHeapLargest:"); o = put_u64(o, h.largest_free >> 10); o = put_str(o, " kB\n");
    } else if (!strcmp(path, "/proc/version")) {
        o = put_str(o, "BoltOS " BOLT_VERSION " (x86-64 long mode)\n");
    } else {
        kfree(buf); return 0;
    }
    procbuf *pb = (procbuf *)kmalloc(sizeof(procbuf));
    if (!pb) { kfree(buf); return 0; }
    pb->data = (uint8_t *)buf; pb->len = (uint64_t)(o - buf);
    return pb;
}

static int64_t proc_read(file *f, void *buf, uint64_t len) {
    procbuf *pb = (procbuf *)f->priv;
    if (f->pos >= pb->len) return 0;
    uint64_t avail = pb->len - f->pos;
    if (len > avail) len = avail;
    memcpy(buf, pb->data + f->pos, len);
    f->pos += len;
    return (int64_t)len;
}
static int64_t proc_write(file *f, const void *buf, uint64_t len) { (void)f;(void)buf;(void)len; return -1; }
static int64_t proc_lseek(file *f, int64_t off, int whence) {
    procbuf *pb = (procbuf *)f->priv;
    int64_t base = whence == SEEK_CUR ? (int64_t)f->pos
                 : whence == SEEK_END ? (int64_t)pb->len : 0;
    int64_t np = base + off;
    if (np < 0) return -1;
    f->pos = (uint64_t)np;
    return np;
}
static void proc_close(file *f) {
    procbuf *pb = (procbuf *)f->priv;
    if (pb) { kfree(pb->data); kfree(pb); }
}
static const file_ops proc_ops = { proc_read, proc_write, proc_lseek, proc_close };

// A directory opened for reading lists its names, one per line, unions merged.
static procbuf *dir_listing(const char *path) {
    fs_node *mem[NS_UNION];
    int nm = ns_members(path, mem, NS_UNION);
    uint32_t cap = 256, len = 0;
    char *b = (char *)kmalloc(cap);
    if (!b) return 0;
    for (int i = 0; i < nm; i++) {
        if (mem[i]->srv && mem[i]->srv->fill) mem[i]->srv->fill(mem[i]);
        for (fs_node *c = mem[i]->child; c; c = c->next) {
            int dup = 0;
            for (int j = 0; j < i && !dup; j++) dup = fs_child(mem[j], c->name) != 0;
            if (dup) continue;
            uint32_t need = (uint32_t)strlen(c->name) + 3;
            if (len + need > cap) {
                char *nb = (char *)kmalloc(cap * 2 + need);
                if (!nb) break;
                memcpy(nb, b, len); kfree(b); b = nb; cap = cap * 2 + need;
            }
            len += (uint32_t)snprintf(b + len, cap - len, "%s%s\n", c->name, c->is_dir ? "/" : "");
        }
    }
    procbuf *pb = (procbuf *)kmalloc(sizeof(procbuf));
    if (!pb) { kfree(b); return 0; }
    pb->data = (uint8_t *)b; pb->len = len;
    return pb;
}

file *vfs_open(const char *path, int flags) {
    if (!path || path[0] != '/') return 0;

    if (!strncmp(path, "/dev/", 5) && (!strcmp(path + 5, "null") || !strcmp(path + 5, "zero") ||
                                       !strcmp(path + 5, "console") || !strcmp(path + 5, "tty")))
        return dev_open(path + 5, flags);

    if (!strncmp(path, "/proc/", 6) || !strcmp(path, "/proc")) {
        procbuf *pb = proc_gen(path);
        if (!pb) return 0;
        return file_new(&proc_ops, pb, flags);
    }

    fs_node *n = fs_lookup(path);
    if (!n && (flags & O_CREAT)) {
        char leaf[FS_NAME_MAX];
        fs_node *parent = fs_parent_of(path, leaf, sizeof leaf);
        if (!fs_may_create_in(parent)) return 0;
        n = fs_create(path, 0);
    }
    if (!n) return 0;
    if (n->srv && n->srv->open && !n->is_dir) return n->srv->open(n, flags);
    if (n->is_dir) {
        if (flags & (O_WRONLY | O_RDWR)) return 0;
        procbuf *pb = dir_listing(path);
        return pb ? file_new(&proc_ops, pb, flags) : 0;
    }

    int want = (flags & (O_WRONLY | O_RDWR | O_APPEND | O_TRUNC)) ? FS_PERM_WRITE
                                                                  : FS_PERM_READ;
    if (!fs_may(n, want)) return 0;
    if ((flags & O_RDWR) && !fs_may(n, FS_PERM_READ)) return 0;

    if (flags & O_TRUNC) fs_write(n, "", 0);
    file *f = file_new(&ramfs_ops, n, flags);
    if (f && (flags & O_APPEND)) f->pos = n->size;
    return f;
}

int64_t vfs_read (file *f, void *buf, uint64_t len) { return f && f->ops->read  ? f->ops->read(f, buf, len)  : -1; }
int64_t vfs_write(file *f, const void *buf, uint64_t len){ return f && f->ops->write ? f->ops->write(f, buf, len) : -1; }
int64_t vfs_lseek(file *f, int64_t off, int whence) { return f && f->ops->lseek ? f->ops->lseek(f, off, whence) : -1; }

void vfs_close(file *f) {
    if (!f) return;
    if (f->ops->close) f->ops->close(f);
    kfree(f);
}

int vfs_fstat(file *f, vstat *st) {
    if (!f || !st) return -1;
    if (f->ops == &ramfs_ops) { fs_node *n = (fs_node *)f->priv; st->size = n->size; st->is_dir = n->is_dir; return 0; }
    if (f->ops == &proc_ops)  { procbuf *pb = (procbuf *)f->priv; st->size = pb->len; st->is_dir = 0; return 0; }
    st->size = 0; st->is_dir = 0; return 0;
}
