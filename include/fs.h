#pragma once
#include <stdint.h>

#define FS_NAME_MAX   32
#define FS_PATH_MAX   256
#define FS_TRASH_MAX  120
#define FS_MAX_DEPTH  32

#define FS_MODE_MASK   0777
#define FS_MODE_FILE   0644
#define FS_MODE_DIR    0755
#define FS_PERM_READ   4
#define FS_PERM_WRITE  2
#define FS_PERM_EXEC   1

typedef struct fs_node {
    char            name[FS_NAME_MAX];
    int             is_dir;
    struct fs_node *parent;
    struct fs_node *child;
    struct fs_node *next;
    uint8_t        *data;
    uint32_t        size;
    uint32_t        cap;
    uint64_t        mtime;
    uint16_t        mode;
    uint16_t        uid;
    uint16_t        gid;
    char            tpath[FS_TRASH_MAX];
    const struct fs_srv *srv;      // set when a device or 9P serves this node
    void           *aux;
} fs_node;

// Hooks for nodes that aren't plain ramfs. Any of them may be 0.
struct file;
typedef struct fs_srv {
    const char *name;
    int          (*fill)(fs_node *dir);                 // refresh a directory's children
    int          (*load)(fs_node *n);                   // refresh n->data before it's read
    int          (*store)(fs_node *n);                  // n->data was just written
    fs_node     *(*create)(fs_node *dir, const char *name, int is_dir);
    int          (*remove)(fs_node *n);
    struct file *(*open)(fs_node *n, int flags);        // streaming access for vfs
    void         (*forget)(fs_node *n);                 // n is being freed
} fs_srv;

fs_node *fs_new_child(fs_node *parent, const char *name, int is_dir);
void     fs_drop_node(fs_node *n);
const char *fs_cwd_path(void);

int      fs_may(fs_node *n, int want);
int      fs_may_path(const char *path, int want);
int      fs_may_create_in(fs_node *dir);
void     fs_chown_node(fs_node *n, int uid, int gid, int mode);
int      fs_chmod(const char *path, int mode);
int      fs_chown(const char *path, int uid, int gid);
void     fs_mode_string(fs_node *n, char *out);

void     fs_init(void);
fs_node *fs_root(void);
fs_node *fs_cwd(void);
void     fs_set_cwd(fs_node *d);
int      fs_chdir(const char *path);

fs_node *fs_lookup(const char *path);
fs_node *fs_child(fs_node *dir, const char *name);
fs_node *fs_create(const char *path, int is_dir);
fs_node *fs_parent_of(const char *path, char *leaf_out, uint32_t leaf_cap);
int      fs_remove_node(fs_node *n);
int      fs_remove(const char *path);
int      fs_write(fs_node *n, const void *data, uint32_t len);
int      fs_append(fs_node *n, const void *data, uint32_t len);
int      fs_move(fs_node *n, fs_node *newparent, const char *newname);
void     fs_abspath(fs_node *n, char *out, uint32_t cap);

uint64_t fs_total_bytes(void);
int      fs_count_nodes(void);

void     fs_persist_init(void);
int      fs_sync(void);
int      fs_shutdown(void);
int      fs_persist_active(void);
const char *fs_persist_media(void);
const char *fs_persist_model(void);
int      fs_was_unclean(void);
uint64_t fs_generation(void);
void     fs_persist_set_readonly(int ro);
void     fs_persist_detach(void);
int      fs_persist_readonly(void);

#define FS_CHECK_MAX_ISSUES 8
#define FS_CHECK_ISSUE_LEN  72

typedef struct {
    int      sb_ok;
    int      checksum_ok;
    int      structure_ok;
    int      clean;
    int      repaired;
    int      dirs, files;
    uint64_t bytes;
    uint64_t generation;
    uint64_t mounts;
    uint32_t slot;
    uint32_t node_count;
    uint64_t blob_bytes;
    int      nissue;
    char     issue[FS_CHECK_MAX_ISSUES][FS_CHECK_ISSUE_LEN];
} fs_check_report;

int      fs_check(int repair, fs_check_report *rep);

struct blkdev;
struct blkdev *fs_persist_disk(void);
int      fs_export_image(struct blkdev *dev, uint64_t base, uint64_t cap);
