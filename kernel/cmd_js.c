#include <stdint.h>
#include "commands.h"
#include "js.h"
#include "kprintf.h"
#include "string.h"
#include "kheap.h"
#include "fs.h"
#include "http.h"
#include "proc.h"

static void cli_log(void *ud, const char *m) { (void)ud; kprintf("%s\n", m); }
static js_dom_node cli_byid(void *ud, const char *id) { (void)ud; (void)id; return 0; }
static js_dom_node cli_bytag(void *ud, const char *t, int i) { (void)ud; (void)t; (void)i; return 0; }
static void cli_setinner(void *ud, js_dom_node n, const char *h) { (void)ud; (void)n; (void)h; }
static int  cli_getinner(void *ud, js_dom_node n, char *o, uint32_t c) { (void)ud; (void)n; if(c)o[0]=0; return 0; }
static void cli_settext(void *ud, js_dom_node n, const char *t) { (void)ud; (void)n; (void)t; }
static void cli_write(void *ud, const char *h) { (void)ud; kprintf("%s", h); }
static void cli_title(void *ud, const char *t) { (void)ud; (void)t; }
static int cli_fetch(void *ud, const char *url, char *out, uint32_t cap, int *status) {
    (void)ud; if(cap)out[0]=0; int code=0; char loc[256];
    int n = http_get(url, out, cap, &code, loc, sizeof loc);
    if(status)*status=code;
    return n;
}

static js_host cli_host = {
    0, cli_byid, cli_bytag, cli_setinner, cli_getinner, cli_settext, cli_write, cli_title, cli_log,
    0, 0, 0, 0, 0,
    0, 0, 0,
    0, 0,
    cli_fetch
};

static int run_src(const char *src, uint32_t len) {
    char err[160];
    int rc = js_run(src, len, &cli_host, err, sizeof err);
    if (rc) kprintf("js: %s\n", err);
    return rc ? 1 : 0;
}

int cmd_js(int argc, char **argv) {
    if (argc < 2) {
        kprintf("usage: js -c \"code\"   |   js FILE.js\n");
        return 1;
    }
    if (strcmp(argv[1], "-c") == 0) {
        if (argc < 3) { kprintf("js: -c needs code\n"); return 1; }
        char code[4096]; int n = 0;
        for (int i = 2; i < argc && n < (int)sizeof(code) - 2; i++) {
            if (i > 2) code[n++] = ' ';
            for (int j = 0; argv[i][j] && n < (int)sizeof(code) - 2; j++) code[n++] = argv[i][j];
        }
        code[n] = 0;
        return run_src(code, (uint32_t)n);
    }
    fs_node *f = fs_lookup(argv[1]);
    if (!f)        { kprintf("js: can't open '%s'\n", argv[1]); return 1; }
    if (f->is_dir) { kprintf("js: '%s' is a directory\n", argv[1]); return 1; }
    if (proc_exec_argv("/bin/js", argv[1]) < 0) {
        kprintf("js: could not start ring-3 interpreter\n");
        return 1;
    }
    return 0;
}

int cmd_webx(int argc, char **argv) {
    const char *url = (argc > 1) ? argv[1] : "/web/index.html";
    if (proc_exec_argv("/bin/browser", url) < 0) {
        kprintf("webx: could not start ring-3 browser\n");
        return 1;
    }
    kprintf("webx: ring-3 browser launched (%s); press q to quit\n", url);
    return 0;
}
