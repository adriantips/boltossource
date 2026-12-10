// Namespaces: each process sees its own mount table over the one file tree.
// Paths are resolved a component at a time, and every prefix is checked
// against the table, so a bind can land anywhere, even inside another mount.
#include <stdint.h>
#include "ns.h"
#include "fs.h"
#include "proc.h"
#include "sched.h"
#include "kheap.h"
#include "string.h"
#include <stdio.h>

static ns_t *g_root, *g_session, *g_live;
static const char *g_err = "";

const char *ns_error(void) { return g_err; }

static ns_t *ns_alloc(void) {
    ns_t *ns = (ns_t *)kmalloc(sizeof(ns_t));
    if (!ns) return 0;
    memset(ns, 0, sizeof *ns);
    ns->refs = 1;
    ns->next_live = g_live;
    g_live = ns;
    return ns;
}

void ns_init(void) {
    if (g_root) return;
    g_root = ns_alloc();
    g_session = g_root;
    ns_get(g_root);
}

ns_t *ns_root(void)    { return g_root; }
ns_t *ns_session(void) { return g_session ? g_session : g_root; }

void ns_set_session(ns_t *ns) { g_session = ns; }

ns_t *ns_current(void) {
    struct proc *p = sched_current_proc();
    if (p && p->ns) return p->ns;
    return ns_session();
}

void ns_get(ns_t *ns) { if (ns) ns->refs++; }

ns_tree *ns_tree_new(fs_node *root, const char *src) {
    ns_tree *t = (ns_tree *)kmalloc(sizeof(ns_tree));
    if (!t) return 0;
    memset(t, 0, sizeof *t);
    t->refs = 1;
    t->root = root;
    strlcpy(t->src, src ? src : "?", sizeof t->src);
    return t;
}

void ns_tree_put(ns_tree *t) {
    if (!t || --t->refs > 0) return;
    if (t->release) t->release(t);
    kfree(t);
}

static void drop_members(ns_mount *m, int from) {
    ns_tree *t[NS_UNION]; int k = 0;
    for (int i = from; i < m->n; i++) if (m->m[i].tree) t[k++] = m->m[i].tree;
    m->n = from;
    for (int i = 0; i < k; i++) ns_tree_put(t[i]);   // last, it can free nodes
}

void ns_put(ns_t *ns) {
    if (!ns || --ns->refs > 0) return;
    for (int i = 0; i < ns->nmounts; i++) drop_members(&ns->mnt[i], 0);
    for (ns_t **pp = &g_live; *pp; pp = &(*pp)->next_live)
        if (*pp == ns) { *pp = ns->next_live; break; }
    if (g_session == ns) g_session = g_root;
    kfree(ns);
}

ns_t *ns_copy(ns_t *from) {
    ns_t *ns = ns_alloc();
    if (!ns || !from) return ns;
    ns->nomnt = from->nomnt;
    ns->nmounts = from->nmounts;
    memcpy(ns->mnt, from->mnt, sizeof ns->mnt);
    for (int i = 0; i < ns->nmounts; i++)
        for (int j = 0; j < ns->mnt[i].n; j++)
            if (ns->mnt[i].m[j].tree) ns->mnt[i].m[j].tree->refs++;
    return ns;
}

ns_t *ns_clean(void) { return ns_alloc(); }

int ns_rfork(int flags) {
    struct proc *p = sched_current_proc();
    ns_t *cur = ns_current(), *nw = 0;
    if (flags & RFCNAMEG)     nw = ns_clean();
    else if (flags & RFNAMEG) nw = ns_copy(cur);
    if ((flags & (RFNAMEG | RFCNAMEG)) && !nw) { g_err = "out of memory"; return -1; }
    if (!nw && (flags & RFNOMNT)) {
        // RFNOMNT on its own still mustn't leak into anyone sharing this one
        nw = ns_copy(cur);
        if (!nw) { g_err = "out of memory"; return -1; }
    }
    if (!nw) return 0;
    nw->nomnt = cur->nomnt;                 // a sandbox can't rfork its way out
    if (flags & RFNOMNT) nw->nomnt = 1;
    if (p) { ns_t *old = p->ns; p->ns = nw; ns_put(old); }
    else   { ns_t *old = g_session; g_session = nw; ns_put(old); }
    return 0;
}

// --- paths -------------------------------------------------------------

const char *fs_cwd_path(void);

int fs_cleanpath(const char *path, char *out, uint32_t cap) {
    char tmp[FS_PATH_MAX * 2];
    if (!path || cap < 2) return -1;
    if (path[0] == '/') {
        if (strlen(path) >= sizeof tmp) return -1;
        strcpy(tmp, path);
    } else {
        if (snprintf(tmp, sizeof tmp, "%s/%s", fs_cwd_path(), path) >= (int)sizeof tmp) return -1;
    }
    uint32_t o = 0, mark[FS_MAX_DEPTH + 1];
    int depth = 0;
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *seg = p;
        while (*p && *p != '/') p++;
        uint32_t len = (uint32_t)(p - seg);
        if (len == 1 && seg[0] == '.') continue;
        if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            if (depth) o = mark[--depth];
            continue;
        }
        if (depth >= FS_MAX_DEPTH || o + 1 + len + 1 > cap) return -1;
        mark[depth++] = o;
        out[o++] = '/';
        memcpy(out + o, seg, len);
        o += len;
    }
    if (!o) out[o++] = '/';
    out[o] = 0;
    return 0;
}

static ns_mount *find(ns_t *ns, const char *path) {
    for (int i = 0; i < ns->nmounts; i++)
        if (!strcmp(ns->mnt[i].path, path)) return &ns->mnt[i];
    return 0;
}

// What a walk sees at path: the union members in order, or just "under".
static int expand(ns_t *ns, const char *path, fs_node *under, fs_node **set, int *flg) {
    ns_mount *m = ns ? find(ns, path) : 0;
    if (!m) { set[0] = under; flg[0] = MCREATE; return under ? 1 : 0; }
    int n = 0;
    for (int i = 0; i < m->n; i++) {
        fs_node *r = m->m[i].root ? m->m[i].root : under;
        if (!r) continue;
        set[n] = r;
        flg[n] = m->m[i].root ? m->m[i].flags : MCREATE;
        n++;
    }
    return n;
}

static int walk(const char *abs, fs_node **set, int *flg) {
    ns_t *ns = ns_current();
    int n = expand(ns, "/", fs_root(), set, flg);
    char pre[FS_PATH_MAX];
    uint32_t pl = 0;
    const char *p = abs;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *seg = p;
        while (*p && *p != '/') p++;
        uint32_t len = (uint32_t)(p - seg);
        char name[FS_NAME_MAX];
        if (len >= sizeof name) return 0;
        memcpy(name, seg, len); name[len] = 0;

        fs_node *hit = 0;
        for (int i = 0; i < n && !hit; i++)
            if (set[i] && set[i]->is_dir) hit = fs_child(set[i], name);
        if (!hit) return 0;
        if (pl + 1 + len >= sizeof pre) return 0;
        pre[pl++] = '/';
        memcpy(pre + pl, name, len);
        pl += len;
        pre[pl] = 0;
        n = expand(ns, pre, hit, set, flg);
    }
    return n;
}

fs_node *ns_resolve(const char *abs, int for_create) {
    fs_node *set[NS_UNION]; int flg[NS_UNION];
    int n = walk(abs, set, flg);
    if (!n) return 0;
    if (!for_create) return set[0];
    for (int i = 0; i < n; i++)
        if (set[i]->is_dir && (flg[i] & MCREATE)) return set[i];
    g_err = "no directory here takes new files (bind -c allows it)";
    return 0;
}

int ns_members(const char *path, fs_node **out, int max) {
    char abs[FS_PATH_MAX];
    if (fs_cleanpath(path, abs, sizeof abs)) return 0;
    fs_node *set[NS_UNION]; int flg[NS_UNION];
    int n = walk(abs, set, flg);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = set[i];
    return n;
}

// --- bind and mount ----------------------------------------------------

static int add_member(ns_t *ns, const char *path, ns_member mem, int order) {
    ns_mount *m = find(ns, path);
    if (!m) {
        if (ns->nmounts >= NS_MOUNTS) { g_err = "mount table full"; return -1; }
        m = &ns->mnt[ns->nmounts++];
        memset(m, 0, sizeof *m);
        strlcpy(m->path, path, sizeof m->path);
        if (order != MREPL) { m->m[0].root = 0; m->m[0].flags = MCREATE; m->n = 1; }
    }
    if (order == MREPL) drop_members(m, 0);
    if (m->n >= NS_UNION) { g_err = "union is full"; return -1; }
    if (mem.tree) mem.tree->refs++;
    if (order == MBEFORE) {
        for (int i = m->n; i > 0; i--) m->m[i] = m->m[i - 1];
        m->m[0] = mem;
    } else {
        m->m[m->n] = mem;
    }
    m->n++;
    return 0;
}

static int target(const char *old_path, char *abs, fs_node **node) {
    if (fs_cleanpath(old_path, abs, FS_PATH_MAX)) { g_err = "bad path"; return -1; }
    *node = ns_resolve(abs, 0);
    if (!*node) { g_err = "mount point does not exist"; return -1; }
    return 0;
}

int ns_bind(const char *new_path, const char *old_path, int flags) {
    ns_t *ns = ns_current();
    char a[FS_PATH_MAX], b[FS_PATH_MAX];
    fs_node *dst, *src;
    if (new_path[0] == '#') {
        if (ns->nomnt) { g_err = "this namespace is closed to devices (RFNOMNT)"; return -1; }
        ns_tree *t = dev_attach(new_path);
        if (!t) { g_err = "no such device"; return -1; }
        return ns_mount_tree(t, old_path, flags);
    }
    if (fs_cleanpath(new_path, a, sizeof a)) { g_err = "bad path"; return -1; }
    src = ns_resolve(a, 0);
    if (!src) { g_err = "file does not exist"; return -1; }
    if (target(old_path, b, &dst)) return -1;
    if (src->is_dir != dst->is_dir) { g_err = "can't bind a file over a directory or back"; return -1; }
    if (!strcmp(a, b) && (flags & MORDER) == MREPL) return 0;

    // a bind of something that is itself a mount keeps the mount's tree alive
    ns_tree *owner = 0;
    for (int i = 0; i < ns->nmounts && !owner; i++)
        for (int j = 0; j < ns->mnt[i].n; j++) {
            ns_tree *t = ns->mnt[i].m[j].tree;
            if (!t) continue;
            for (fs_node *p = src; p; p = p->parent)
                if (p == t->root) { owner = t; break; }
            if (owner) break;
        }
    ns_member mem = { src, owner, flags & MCREATE };
    return add_member(ns, b, mem, flags & MORDER);
}

int ns_mount_tree(ns_tree *t, const char *old_path, int flags) {
    ns_t *ns = ns_current();
    char b[FS_PATH_MAX];
    fs_node *dst;
    if (ns->nomnt) { g_err = "this namespace allows no more mounts (RFNOMNT)"; return -1; }
    if (!t || !t->root) { g_err = "nothing to mount"; return -1; }
    if (target(old_path, b, &dst)) return -1;
    if (!dst->is_dir) { g_err = "mount point is not a directory"; return -1; }
    ns_member mem = { t->root, t, flags & MCREATE };
    return add_member(ns, b, mem, flags & MORDER);
}

int ns_unmount(const char *new_path, const char *old_path) {
    ns_t *ns = ns_current();
    char b[FS_PATH_MAX];
    if (fs_cleanpath(old_path, b, sizeof b)) { g_err = "bad path"; return -1; }
    ns_mount *m = find(ns, b);
    if (!m) { g_err = "nothing is mounted there"; return -1; }
    if (new_path) {
        char a[FS_PATH_MAX];
        fs_node *src = 0;
        if (new_path[0] != '#') {
            if (fs_cleanpath(new_path, a, sizeof a)) { g_err = "bad path"; return -1; }
            src = ns_resolve(a, 0);
        }
        int at = -1;
        for (int i = 0; i < m->n && at < 0; i++) {
            ns_member *x = &m->m[i];
            if (src && x->root == src) at = i;
            else if (new_path[0] == '#' && x->tree && !strcmp(x->tree->src, new_path)) at = i;
        }
        if (at < 0) { g_err = "that isn't bound there"; return -1; }
        ns_tree_put(m->m[at].tree);
        for (int i = at; i < m->n - 1; i++) m->m[i] = m->m[i + 1];
        m->n--;
        int real = 0;
        for (int i = 0; i < m->n; i++) if (m->m[i].root) real = 1;
        if (real) return 0;
    }
    drop_members(m, 0);
    *m = ns->mnt[--ns->nmounts];
    return 0;
}

// A node is going away: nothing may stay bound to it.
void ns_forget_node(fs_node *n) {
    ns_tree *later[8]; int k = 0;
    for (ns_t *ns = g_live; ns; ns = ns->next_live)
        for (int i = 0; i < ns->nmounts; i++) {
            ns_mount *m = &ns->mnt[i];
            for (int j = 0; j < m->n; j++)
                if (m->m[j].root == n) {
                    if (m->m[j].tree && k < 8) later[k++] = m->m[j].tree;
                    for (int x = j; x < m->n - 1; x++) m->m[x] = m->m[x + 1];
                    m->n--; j--;
                }
        }
    for (int i = 0; i < k; i++) ns_tree_put(later[i]);
}

// One line per member, in the shape `ns` prints on Plan 9.
int ns_describe(ns_t *ns, int i, char *out, uint32_t cap) {
    int k = 0;
    for (int a = 0; a < ns->nmounts; a++) {
        ns_mount *m = &ns->mnt[a];
        int under = -1;
        for (int j = 0; j < m->n; j++) if (!m->m[j].root) under = j;
        for (int j = 0; j < m->n; j++) {
            ns_member *x = &m->m[j];
            if (!x->root) continue;
            if (k++ != i) continue;
            const char *flag = under < 0 ? "" : j < under ? "-b" : "-a";
            char fl[8];
            snprintf(fl, sizeof fl, "%s%s", flag, (x->flags & MCREATE) ? (flag[0] ? "c" : "-c") : "");
            if (x->tree && x->tree->src[0] == '#')
                snprintf(out, cap, "bind %s%s'%s' %s", fl, fl[0] ? " " : "", x->tree->src, m->path);
            else if (x->tree && x->root == x->tree->root)
                snprintf(out, cap, "mount %s%s%s %s", fl, fl[0] ? " " : "", x->tree->src, m->path);
            else {
                char from[FS_PATH_MAX];
                fs_abspath(x->root, from, sizeof from);
                snprintf(out, cap, "bind %s%s%s %s", fl, fl[0] ? " " : "", from, m->path);
            }
            return 1;
        }
    }
    return 0;
}

ns_tree *dev_attach(const char *name) {
    if (!strcmp(name, "#I")) return devnet_tree();
    if (!strcmp(name, "#f")) return devfb_tree();
    if (!strcmp(name, "#s")) return devsrv_tree();
    return 0;
}

// The namespace everything starts in, like Plan 9's /lib/namespace.
void ns_boot(void) {
    static const char *dirs[] = { "/net", "/srv", "/n", "/dev" };
    for (unsigned i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
        if (!fs_lookup(dirs[i])) fs_create(dirs[i], 1);
    ns_bind("#I", "/net", MAFTER);
    ns_bind("#s", "/srv", MREPL);
    ns_bind("#f", "/dev", MAFTER);
}

static int has_name(fs_node *d, const char *name) {
    for (fs_node *c = d->child; c; c = c->next) if (!strcmp(c->name, name)) return 1;
    return 0;
}

// One call per name in the directory, unions merged, the first member wins.
int ns_readdir(const char *path, void (*fn)(fs_node *c, void *arg), void *arg) {
    fs_node *mem[NS_UNION];
    int nm = ns_members(path, mem, NS_UNION), k = 0;
    for (int i = 0; i < nm; i++) {
        if (!mem[i]->is_dir) continue;
        if (mem[i]->srv && mem[i]->srv->fill) mem[i]->srv->fill(mem[i]);
        for (fs_node *c = mem[i]->child; c; c = c->next) {
            int dup = 0;
            for (int j = 0; j < i && !dup; j++) dup = mem[j]->is_dir && has_name(mem[j], c->name);
            if (dup) continue;
            fn(c, arg);
            k++;
        }
    }
    return k;
}
