// bind, mount, unmount, rfork, ns, srv, exportfs, dial: Plan 9's namespace
// tools, on top of fs/ns.c and net/9p.c.
#include <stdint.h>
#include <stdio.h>
#include "commands.h"
#include "ns.h"
#include "p9.h"
#include "vfs.h"
#include "users.h"
#include "keyboard.h"
#include "kprintf.h"
#include "string.h"
#include "stdlib.h"

// -b, -a, -c, -bc, -ac
static int mflags(int argc, char **argv, int *ai, const char *who) {
    int fl = MREPL;
    while (*ai < argc && argv[*ai][0] == '-' && argv[*ai][1]) {
        for (const char *p = argv[*ai] + 1; *p; p++) {
            if (*p == 'b') fl = (fl & ~MORDER) | MBEFORE;
            else if (*p == 'a') fl = (fl & ~MORDER) | MAFTER;
            else if (*p == 'c') fl |= MCREATE;
            else { kprintf("%s: unknown flag -%c\n", who, *p); return -1; }
        }
        (*ai)++;
    }
    return fl;
}

int cmd_bind(int argc, char **argv) {
    int ai = 1, fl = mflags(argc, argv, &ai, "bind");
    if (fl < 0 || argc - ai != 2) {
        kprintf("usage: bind [-b|-a] [-c] NEW OLD\n"
                "  makes OLD show NEW. -b puts it in front, -a behind, -c takes new files.\n"
                "  devices: bind '#I' /net, bind '#f' /dev, bind '#s' /srv\n");
        return 1;
    }
    if (ns_bind(argv[ai], argv[ai + 1], fl) != 0) { kprintf("bind: %s\n", ns_error()); return 1; }
    return 0;
}

int cmd_mount(int argc, char **argv) {
    int ai = 1, fl = mflags(argc, argv, &ai, "mount");
    int left = argc - ai;
    if (fl < 0 || left < 2 || left > 3) {
        kprintf("usage: mount [-b|-a] [-c] SOURCE OLD [ANAME]\n"
                "  SOURCE is tcp!host!port (9P, port 564 by default) or /srv/NAME\n");
        return 1;
    }
    ns_tree *t = p9_mount(argv[ai], left == 3 ? argv[ai + 2] : "");
    if (!t) { kprintf("mount: %s\n", p9_error()); return 1; }
    int rc = ns_mount_tree(t, argv[ai + 1], fl);
    ns_tree_put(t);                          // the namespace holds it now
    if (rc != 0) { kprintf("mount: %s\n", ns_error()); return 1; }
    return 0;
}

int cmd_unmount(int argc, char **argv) {
    if (argc < 2 || argc > 3) { kprintf("usage: unmount [NEW] OLD\n"); return 1; }
    if (ns_unmount(argc == 3 ? argv[1] : 0, argv[argc - 1]) != 0) {
        kprintf("unmount: %s\n", ns_error()); return 1;
    }
    return 0;
}

int cmd_rfork(int argc, char **argv) {
    const char *f = argc > 1 ? argv[1] : "n";
    int fl = 0;
    for (; *f; f++) {
        if (*f == 'n') fl |= RFNAMEG;
        else if (*f == 'N') fl |= RFCNAMEG;
        else if (*f == 'm') fl |= RFNOMNT;
        else {
            kprintf("usage: rfork [nNm]\n"
                    "  n  copy the namespace, so your binds stay yours\n"
                    "  N  start from an empty one (just the root disk)\n"
                    "  m  no more mounts or devices after this\n");
            return 1;
        }
    }
    if (ns_rfork(fl) != 0) { kprintf("rfork: %s\n", ns_error()); return 1; }
    return 0;
}

int cmd_ns(int argc, char **argv) {
    (void)argc; (void)argv;
    ns_t *ns = ns_current();
    char line[FS_PATH_MAX * 2 + 32];
    int i = 0;
    while (ns_describe(ns, i, line, sizeof line)) { kprintf("%s\n", line); i++; }
    if (!i) kprintf("(nothing bound: just the disk)\n");
    if (ns->nomnt) kprintf("# rfork m: no more mounts\n");
    return 0;
}

int cmd_srv(int argc, char **argv) {
    if (argc != 3) { kprintf("usage: srv tcp!host!port NAME   (then mount /srv/NAME DIR)\n"); return 1; }
    if (p9_post(argv[1], argv[2]) != 0) { kprintf("srv: %s\n", p9_error()); return 1; }
    kprintf("posted /srv/%s\n", argv[2]);
    return 0;
}

int cmd_exportfs(int argc, char **argv) {
    int ro = 0, port = 564, ai = 1;
    for (; ai < argc && argv[ai][0] == '-'; ai++) {
        if (!strcmp(argv[ai], "-r")) ro = 1;
        else if (!strcmp(argv[ai], "-p") && ai + 1 < argc) port = atoi(argv[++ai]);
        else { ai = argc + 1; break; }
    }
    if (ai > argc || argc - ai > 1 || port <= 0 || port > 65535) {
        kprintf("usage: exportfs [-r] [-p PORT] [DIR]\n"
                "  serves DIR (your namespace's view of it) over 9P. -r is read-only.\n");
        return 1;
    }
    if (port < 1024 && !users_is_root()) {
        kprintf("exportfs: port %d needs root (sudo exportfs, or -p 5640)\n", port);
        return 1;
    }
    return p9_serve((uint16_t)port, ai < argc ? argv[ai] : "/", ro) == 0 ? 0 : 1;
}

// \n, \r and \t in the text, so a request line can be typed
static uint32_t unescape(const char *in, char *out, uint32_t cap) {
    uint32_t o = 0;
    for (; *in && o + 1 < cap; in++) {
        if (in[0] == '\\' && in[1]) {
            char c = *++in;
            out[o++] = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
        } else out[o++] = *in;
    }
    out[o] = 0;
    return o;
}

// The long way round on purpose: nothing here calls the TCP stack, it is
// all open/read/write on /net, so it works on whatever /net is bound to.
int cmd_dial(int argc, char **argv) {
    if (argc < 2 || argc > 3) {
        kprintf("usage: dial tcp!HOST!PORT [TEXT]\n"
                "  connects through the files in /net and prints what comes back.\n"
                "  dial tcp!example.com!80 'GET / HTTP/1.0\\r\\n\\r\\n'\n");
        return 1;
    }
    char ans[128], path[FS_PATH_MAX], num[16];
    file *f = vfs_open("/net/cs", O_RDWR);
    if (!f) { kprintf("dial: no /net/cs (bind '#I' /net)\n"); return 1; }
    int64_t n = vfs_write(f, argv[1], strlen(argv[1]));
    vfs_lseek(f, 0, SEEK_SET);
    int64_t r = n > 0 ? vfs_read(f, ans, sizeof ans - 1) : -1;
    vfs_close(f);
    if (r <= 0) { kprintf("dial: can't translate %s\n", argv[1]); return 1; }
    ans[r] = 0;
    char *sp = strchr(ans, ' ');
    if (!sp) { kprintf("dial: odd answer from /net/cs: %s\n", ans); return 1; }
    *sp++ = 0;
    char *nl = strchr(sp, '\n'); if (nl) *nl = 0;

    file *clone = vfs_open(ans, O_RDWR);
    if (!clone) { kprintf("dial: can't open %s\n", ans); return 1; }
    r = vfs_read(clone, num, sizeof num - 1);
    if (r <= 0) { vfs_close(clone); kprintf("dial: no conversation\n"); return 1; }
    num[r] = 0;
    nl = strchr(num, '\n'); if (nl) *nl = 0;
    char msg[160];
    snprintf(msg, sizeof msg, "connect %s", sp);
    if (vfs_write(clone, msg, strlen(msg)) < 0) {
        vfs_close(clone); kprintf("dial: %s: connection refused\n", sp); return 1;
    }
    char dir[FS_PATH_MAX];
    strlcpy(dir, ans, sizeof dir);
    char *sl = strrchr(dir, '/'); if (sl) *sl = 0;
    snprintf(path, sizeof path, "%s/%s/data", dir, num);
    file *d = vfs_open(path, O_RDWR);
    if (!d) { vfs_close(clone); kprintf("dial: can't open %s\n", path); return 1; }
    kprintf("dial: %s is %s/%s\n", argv[1], dir, num);

    if (argc == 3) {
        char text[512];
        uint32_t len = unescape(argv[2], text, sizeof text);
        if (vfs_write(d, text, len) < 0) kprintf("dial: write failed\n");
    }
    static char buf[1024];
    uint64_t total = 0;
    for (;;) {
        if (kbd_trygetc() >= 0) break;
        r = vfs_read(d, buf, sizeof buf - 1);
        if (r <= 0) break;
        buf[r] = 0;
        if (total < 16384) kprintf("%s", buf);
        total += (uint64_t)r;
    }
    if (total >= 16384) kprintf("\n... (%llu bytes in all)\n", (unsigned long long)total);
    vfs_close(d);
    vfs_close(clone);
    return 0;
}
