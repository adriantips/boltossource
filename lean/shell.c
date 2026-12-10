// A small shell for the lean kernel: enough to look around, run a ring-3
// program and play with namespaces. The full BoltShell lives in BoltOS.
#include <stdint.h>
#include <stdio.h>
#include "kprintf.h"
#include "keyboard.h"
#include "fs.h"
#include "vfs.h"
#include "ns.h"
#include "proc.h"
#include "sched.h"
#include "pmm.h"
#include "kheap.h"
#include "pit.h"
#include "io.h"
#include "string.h"

#define MAXARG 16

static void readline(char *buf, int cap) {
    int n = 0;
    for (;;) {
        char c = kbd_getc();
        if (c == '\n' || c == '\r') { kputc('\n'); break; }
        if (c == '\b' || c == 127) { if (n) { n--; kprintf("\b \b"); } continue; }
        if ((unsigned char)c < 32 || n >= cap - 1) continue;
        buf[n++] = c;
        kputc(c);
    }
    buf[n] = 0;
}

static int split(char *s, char **argv) {
    int n = 0;
    while (*s && n < MAXARG) {
        while (*s == ' ') s++;
        if (!*s || *s == '#') break;
        char q = (*s == '\'' || *s == '"') ? *s++ : 0;
        argv[n++] = s;
        while (*s && (q ? *s != q : *s != ' ')) s++;
        if (*s) *s++ = 0;
    }
    return n;
}

static void ls_row(fs_node *c, void *arg) {
    (void)arg;
    if (c->is_dir) kprintf("  %s/\n", c->name);
    else kprintf("  %-20s %u\n", c->name, c->size);
}

static int cat(const char *path) {
    file *f = vfs_open(path, O_RDONLY);
    if (!f) { kprintf("cat: %s: not found\n", path); return 1; }
    char b[256]; int64_t r;
    while ((r = vfs_read(f, b, sizeof b)) > 0)
        for (int64_t i = 0; i < r; i++) kputc(b[i]);
    vfs_close(f);
    return 0;
}

static int flags(const char *a, int *fl) {
    if (a[0] != '-') return 0;
    for (const char *p = a + 1; *p; p++) {
        if (*p == 'a') *fl = (*fl & ~MORDER) | MAFTER;
        else if (*p == 'b') *fl = (*fl & ~MORDER) | MBEFORE;
        else if (*p == 'c') *fl |= MCREATE;
    }
    return 1;
}

static int run(int argc, char **argv) {
    const char *c = argv[0];
    if (!strcmp(c, "help")) {
        kprintf("ls [dir]  cat FILE  write FILE TEXT  mkdir DIR  rm PATH  cd DIR  pwd\n"
                "run PROG [ARG]  ps  mem  uptime  echo TEXT  clear  reboot\n"
                "bind [-abc] NEW OLD  unmount [NEW] OLD  rfork [nNm]  ns\n");
    } else if (!strcmp(c, "echo")) {
        for (int i = 1; i < argc; i++) kprintf("%s%s", argv[i], i + 1 < argc ? " " : "\n");
        if (argc == 1) kputc('\n');
    } else if (!strcmp(c, "ls")) {
        const char *p = argc > 1 ? argv[1] : fs_cwd_path();
        fs_node *d = fs_lookup(p);
        if (!d) { kprintf("ls: %s: not found\n", p); return 1; }
        if (!d->is_dir) { ls_row(d, 0); return 0; }
        if (!ns_readdir(p, ls_row, 0)) kprintf("  (empty)\n");
    } else if (!strcmp(c, "cat") && argc > 1) {
        return cat(argv[1]);
    } else if (!strcmp(c, "write") && argc > 2) {
        fs_node *n = fs_lookup(argv[1]);
        if (!n) n = fs_create(argv[1], 0);
        if (!n || fs_write(n, argv[2], (uint32_t)strlen(argv[2])) != 0) { kprintf("write failed\n"); return 1; }
    } else if (!strcmp(c, "mkdir") && argc > 1) {
        if (!fs_create(argv[1], 1)) { kprintf("mkdir failed\n"); return 1; }
    } else if (!strcmp(c, "rm") && argc > 1) {
        if (fs_remove(argv[1]) != 0) { kprintf("rm failed\n"); return 1; }
    } else if (!strcmp(c, "cd")) {
        if (fs_chdir(argc > 1 ? argv[1] : "/") != 0) { kprintf("cd: no such directory\n"); return 1; }
    } else if (!strcmp(c, "pwd")) {
        kprintf("%s\n", fs_cwd_path());
    } else if (!strcmp(c, "run") && argc > 1) {
        int pid = proc_exec_argv(argv[1], argc > 2 ? argv[2] : 0);
        if (pid < 0) { kprintf("run: can't start %s\n", argv[1]); return 1; }
        int code = 0;
        proc_wait(pid, &code, 30000);
        // the dying thread still prints its "[exit]" line; let it finish
        for (uint64_t t = pit_ticks(); pit_ticks() - t < 20; ) hlt();
    } else if (!strcmp(c, "ps")) {
        for (int i = 0; i < 64; i++) {
            const char *n = sched_name(i);
            if (n[0]) kprintf("  %2d  %-12s %s\n", i, n, sched_is_user(i) ? "ring 3" : "kernel");
        }
    } else if (!strcmp(c, "mem")) {
        uint64_t used, total;
        kheap_usage(&used, &total);
        kprintf("pages: %lu free of %lu   heap: %lu KiB used of %lu KiB\n",
                (unsigned long)pmm_free_count(), (unsigned long)pmm_total_count(),
                (unsigned long)(used >> 10), (unsigned long)(total >> 10));
    } else if (!strcmp(c, "uptime")) {
        uint64_t ms = pit_ticks();
        kprintf("up %lu.%03lu s, %lu context switches\n", (unsigned long)(ms / 1000),
                (unsigned long)(ms % 1000), (unsigned long)sched_switches());
    } else if (!strcmp(c, "clear")) {
        kprintf("\033[2J\033[H");
    } else if (!strcmp(c, "reboot")) {
        outb(0x64, 0xFE);
    } else if (!strcmp(c, "bind") && argc >= 3) {
        int fl = MREPL, i = 1;
        while (i < argc && flags(argv[i], &fl)) i++;
        if (argc - i != 2 || ns_bind(argv[i], argv[i + 1], fl) != 0) { kprintf("bind: %s\n", ns_error()); return 1; }
    } else if (!strcmp(c, "unmount") && argc >= 2) {
        if (ns_unmount(argc == 3 ? argv[1] : 0, argv[argc - 1]) != 0) { kprintf("unmount: %s\n", ns_error()); return 1; }
    } else if (!strcmp(c, "rfork")) {
        int fl = 0;
        for (const char *p = argc > 1 ? argv[1] : "n"; *p; p++)
            fl |= *p == 'n' ? RFNAMEG : *p == 'N' ? RFCNAMEG : *p == 'm' ? RFNOMNT : 0;
        if (ns_rfork(fl) != 0) { kprintf("rfork: %s\n", ns_error()); return 1; }
    } else if (!strcmp(c, "ns")) {
        char line[FS_PATH_MAX * 2 + 32];
        int i = 0;
        while (ns_describe(ns_current(), i, line, sizeof line)) { kprintf("%s\n", line); i++; }
        if (!i) kprintf("(nothing bound)\n");
    } else {
        kprintf("%s: unknown command (try help)\n", c);
        return 1;
    }
    return 0;
}

void kshell_run(void) {
    char line[256], *argv[MAXARG];
    kprintf("type 'help' for commands\n");
    for (;;) {
        kprintf("bolt:%s> ", fs_cwd_path());
        readline(line, sizeof line);
        int argc = split(line, argv);
        if (argc) run(argc, argv);
    }
}
