#pragma once
#include <stdint.h>

/* Packages. A .pkg is a text header, a blank line, then the files:
 *
 *     BOLTPKG 1
 *     package cproject
 *     version 1.0
 *     kind    source          # script | program | source
 *     summary a starter multi-file C project
 *     requires boltlib mathx
 *     run     /apps/thing.py  # optional: what `pkg run` executes
 *
 *     file 41 /home/Documents/newproj/build.txt
 *     <41 raw bytes>
 *
 * A repository is a folder of those plus an index (same stanzas, with each file's hash),
 * over HTTP or on disk. Installed state lives in /var/lib/pkg/db/<name>. */

#define PKG_ROOT     "/var/lib/pkg"
#define PKG_DB       PKG_ROOT "/db"
#define PKG_INDEX    PKG_ROOT "/index"
#define PKG_REPO     PKG_ROOT "/repo"      /* the repository shipped with the OS */
#define PKG_CONF     "/etc/pkg.conf"       /* the repository in use              */
#define PKG_MAX      (512 * 1024)          /* the largest package accepted       */
#define PKG_MAX_DEPTH 8                    /* dependency recursion limit         */

/* The packages built into the kernel, written out as a real repository the
 * first time one is needed. They go through the same packer, index and install
 * path as anything else: a built-in catalogue that took a shortcut would not
 * be exercising the code that matters. */
typedef struct { const char *path, *body; } pkgfile_t;
typedef struct {
    const char *name, *version, *kind, *summary, *requires, *run;
    const pkgfile_t *files;
    int nfiles;
} pkgdef_t;

const pkgdef_t *pkg_builtin(int *count);

/* ---------------------------------------------------------------------------
 *  Catalogue queries and actions, for the Software app.
 *
 *  `pkg` is a shell command, and everything it can do should be doable by
 *  somebody who has never opened a terminal: installing software is the one
 *  administrative task a person cannot avoid. Rather than have a GUI reimplement
 *  the index parser and the install path (two readers of one format is how they
 *  drift), the app calls these, which are the same code the command runs.
 * ------------------------------------------------------------------------- */
#define PKG_LIST_MAX 64

typedef struct {
    char name[40], version[16], kind[12], summary[96], requires[128];
    int  installed;
} pkg_entry;

/* The repository's index, newest read of it. Returns how many were written
 * (<= max), or -1 if there is no index to read. */
int  pkg_catalogue(pkg_entry *out, int max);
/* What is installed on this machine, from /var/lib/pkg/db. */
int  pkg_installed_list(pkg_entry *out, int max);
int  pkg_is_installed(const char *name);

/* Install (with dependencies) or remove. 0 on success. Both are synchronous
 * and can take seconds over a network, so a GUI caller should paint a "working"
 * frame before calling. */
int  pkg_action_install(const char *name);
int  pkg_action_remove(const char *name);
int  pkg_action_update(void);            /* re-read the repository's index */
const char *pkg_repo_in_use(void);
