#pragma once
#include <stdint.h>

#define PKG_ROOT     "/var/lib/pkg"
#define PKG_DB       PKG_ROOT "/db"
#define PKG_INDEX    PKG_ROOT "/index"
#define PKG_REPO     PKG_ROOT "/repo"
#define PKG_CONF     "/etc/pkg.conf"
#define PKG_MAX      (512 * 1024)
#define PKG_MAX_DEPTH 8

typedef struct { const char *path, *body; } pkgfile_t;
typedef struct {
    const char *name, *version, *kind, *summary, *requires, *run;
    const pkgfile_t *files;
    int nfiles;
} pkgdef_t;

const pkgdef_t *pkg_builtin(int *count);

#define PKG_LIST_MAX 64

typedef struct {
    char name[40], version[16], kind[12], summary[96], requires[128];
    int  installed;
} pkg_entry;

int  pkg_catalogue(pkg_entry *out, int max);
int  pkg_installed_list(pkg_entry *out, int max);
int  pkg_is_installed(const char *name);

int  pkg_action_install(const char *name);
int  pkg_action_remove(const char *name);
int  pkg_action_update(void);
const char *pkg_repo_in_use(void);
