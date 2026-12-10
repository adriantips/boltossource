#pragma once
// Per-process namespaces, after Plan 9: bind(), mount(), unmount(), rfork().
#include <stdint.h>
#include "fs.h"

#define MREPL   0x0000
#define MBEFORE 0x0001
#define MAFTER  0x0002
#define MCREATE 0x0004
#define MORDER  0x0003

#define RFNAMEG  (1 << 0)      // copy the namespace
#define RFCNAMEG (1 << 10)     // start from a clean one
#define RFNOMNT  (1 << 14)     // no more mounts from here on

#define NS_MOUNTS 48
#define NS_UNION  6

struct ns_tree;

typedef struct ns_member {
    fs_node        *root;      // 0 means "whatever was here before the bind"
    struct ns_tree *tree;      // owner of root when it isn't in the main tree
    int             flags;     // MCREATE
} ns_member;

typedef struct ns_mount {
    char      path[FS_PATH_MAX];
    int       n;
    ns_member m[NS_UNION];
} ns_mount;

typedef struct ns {
    int         refs;
    int         nomnt;
    int         nmounts;
    ns_mount    mnt[NS_MOUNTS];
    struct ns  *next_live;
} ns_t;

// A detached tree a mount brings in (a device or a 9P connection).
typedef struct ns_tree {
    int       refs;
    fs_node  *root;
    char      src[64];
    void    (*release)(struct ns_tree *t);
    void     *priv;
} ns_tree;

void   ns_init(void);
void   ns_boot(void);
ns_t  *ns_current(void);
ns_t  *ns_session(void);
void   ns_set_session(ns_t *ns);
ns_t  *ns_root(void);

ns_t  *ns_copy(ns_t *from);
ns_t  *ns_clean(void);
void   ns_get(ns_t *ns);
void   ns_put(ns_t *ns);
int    ns_rfork(int flags);

int    ns_bind(const char *new_path, const char *old_path, int flags);
int    ns_mount_tree(ns_tree *t, const char *old_path, int flags);
int    ns_unmount(const char *new_path, const char *old_path);
const char *ns_error(void);

int    fs_cleanpath(const char *path, char *out, uint32_t cap);
fs_node *ns_resolve(const char *abs, int for_create);
int    ns_members(const char *path, fs_node **out, int max);
int    ns_readdir(const char *path, void (*fn)(fs_node *c, void *arg), void *arg);
void   ns_forget_node(fs_node *n);
int    ns_describe(ns_t *ns, int i, char *out, uint32_t cap);

ns_tree *ns_tree_new(fs_node *root, const char *src);
void     ns_tree_put(ns_tree *t);

// kernel devices, Plan 9 style: '#I' network, '#f' framebuffer, '#s' srv
ns_tree *dev_attach(const char *name);
ns_tree *devnet_tree(void);
ns_tree *devfb_tree(void);
ns_tree *devsrv_tree(void);
