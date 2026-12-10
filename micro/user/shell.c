// The shell: an ordinary ring-3 task with no ports, no IRQs and no special
// rights. Everything it does is a Request to some other task.
#include "lib.h"

typedef struct { uint64_t n, avg_ns, worst_ns, best_ns, late, period_ms; } rtstat_t;

static int scr, kbd;

static void print(const char *s) {
    size_t n = strlen(s);
    while (n) {
        uint32_t c = n > RQ_DATA ? RQ_DATA : (uint32_t)n;
        Call(scr, 0, s, c, 0, 0, 0);
        s += c; n -= c;
    }
}

static void printf(const char *f, ...) {
    char b[RQ_DATA];
    __builtin_va_list ap;
    __builtin_va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    __builtin_va_end(ap);
    print(b);
}

static int readline(char *buf, int cap) {
    int n = 0;
    for (;;) {
        char c;
        uint32_t got = 0;
        if (Call(kbd, 0, 0, 0, &c, 1, &got) < 0 || !got) { Sleep(50); kbd = GetSvcWait("KEYBOARD"); continue; }
        if (c == '\n') { print("\n"); buf[n] = 0; return n; }
        if (c == '\b') { if (n) { n--; print("\b \b"); } continue; }
        if (c < 32 || n >= cap - 1) continue;
        buf[n++] = c;
        char e[2] = { c, 0 };
        print(e);
    }
}

static const char *const states[] = { "free", "ready", "running", "waiting", "dead" };

static void ps(void) {
    printf("  id  name      prio  ring  state     ms      runs  restarts\n");
    for (int i = 0; i < 64; i++) {
        taskinfo_t t;
        int r = TaskInfo(i, &t);
        if (r < 0) break;
        if (r) continue;
        printf("  %2u  %8s  %3u    %u   %8s %6lu  %8lu  %u\n", t.id, t.name,
               t.prio, t.ring, states[t.state], t.ms, t.runs, t.restarts);
    }
}

static void rt(void) {
    int h = GetSvc("RT");
    rtstat_t s;
    if (h < 0) { print("rt: no RT service\n"); return; }
    Call(h, 1, 0, 0, 0, 0, 0);
    Sleep(1000);
    Call(h, 0, 0, 0, &s, sizeof s, 0);
    printf("rt: %lu wakeups, one every %lu ms; latency avg %lu.%lu us, best %lu.%lu us, worst %lu.%lu us; %lu late\n",
           s.n, s.period_ms, s.avg_ns / 1000, s.avg_ns / 100 % 10, s.best_ns / 1000, s.best_ns / 100 % 10,
           s.worst_ns / 1000, s.worst_ns / 100 % 10, s.late);
    uint64_t t0 = rdtsc();
    for (int i = 0; i < 1000; i++) Call(h, 2, 0, 0, 0, 0, 0);
    sysinfo_t si;
    Info(&si);
    uint64_t ns = (rdtsc() - t0) * 1000 / (si.tsc_hz / 1000000 ? si.tsc_hz / 1000000 : 1) / 1000;
    printf("rt: a Request and its Respond, there and back: %lu ns\n", ns);
}

static void hog(const char *arg) {
    int h = GetSvc("HOG");
    uint64_t spins = 0;
    if (h < 0) { print("hog: no HOG service\n"); return; }
    int64_t on = Call(h, arg && !strcmp(arg, "on") ? 1 : arg && !strcmp(arg, "off") ? 0 : 2, 0, 0, &spins, sizeof spins, 0);
    printf("hog: %s (priority 30), %lu M spins so far\n", on ? "spinning" : "idle", spins >> 20);
}

static void oops(const char *arg) {
    static const char *const how[] = { "", "null", "port", "cli", "kernel" };
    int code = 0;
    for (int i = 1; i < 5; i++) if (arg && !strcmp(arg, how[i])) code = i;
    if (!code) { print("oops null|port|cli|kernel\n"); return; }
    int h = GetSvcWait("OOPS");
    int64_t r = Call(h, (uint32_t)code, 0, 0, 0, 0, 0);
    if (r == E_DIED) printf("oops: the service died doing '%s'; the kernel answered for it\n", arg);
    else printf("oops: '%s' went through (%ld)\n", arg, r);
}

static int split(char *s, char **argv) {
    int n = 0;
    while (*s && n < 8) {
        while (*s == ' ') s++;
        if (!*s) break;
        argv[n++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = 0;
    }
    return n;
}

int main(void) {
    scr = GetSvcWait("SCREEN");
    kbd = GetSvcWait("KEYBOARD");
    print("boltmicro shell. The kernel only passes messages; this shell, the screen,\n"
          "the keyboard driver and the timing task are all ring-3 tasks. Type help.\n");
    char line[128], *argv[8];
    for (;;) {
        print("micro> ");
        readline(line, sizeof line);
        int argc = split(line, argv);
        if (!argc) continue;
        const char *c = argv[0], *a = argc > 1 ? argv[1] : 0;
        if (!strcmp(c, "help"))
            print("ps            tasks, priorities, rings\n"
                  "rt            real-time wakeup latency, and a message round trip\n"
                  "hog on|off    a priority-30 task that spins forever\n"
                  "oops null|port|cli|kernel   make a service crash in ring 3\n"
                  "uptime  echo TEXT  clear\n");
        else if (!strcmp(c, "ps")) ps();
        else if (!strcmp(c, "rt")) rt();
        else if (!strcmp(c, "hog")) hog(a);
        else if (!strcmp(c, "oops")) oops(a);
        else if (!strcmp(c, "clear")) Call(scr, 1, 0, 0, 0, 0, 0);
        else if (!strcmp(c, "echo")) {
            for (int i = 1; i < argc; i++) { print(argv[i]); print(i + 1 < argc ? " " : ""); }
            print("\n");
        } else if (!strcmp(c, "uptime")) {
            sysinfo_t si;
            Info(&si);
            printf("up %lu.%03lu s, %u tasks, %lu task switches\n", si.ticks / 1000, si.ticks % 1000, si.ntasks, si.switches);
        } else printf("%s: no such command\n", c);
    }
}
