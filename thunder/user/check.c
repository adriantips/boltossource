// Check this PC: what's in it, how fast it really is, and a few things only a person can tell. Ends in one text file for whoever fixes ThunderOS.
//   check              with somebody in front of it
//   check quiet        all by itself, as root. Init does that when the word "report" is on the command line
//   check data, check wait WHAT      the parts that need root, it calls itself for those
// Names, addresses and networks are blacked out before anything is saved, and nobody writes down what was typed.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#define ME "/usr/lib/thunder/check"
static char *txt; static size_t len, cap; static int loud;
static void add(const char *b, size_t n) { if (len + n + 1 > cap) { cap = (len + n + 1) * 2; txt = realloc(txt, cap); } memcpy(txt + len, b, n); len += n; txt[len] = 0; }
static void out(const char *f, ...) { char b[4096]; va_list a; va_start(a, f); int n = vsnprintf(b, sizeof b, f, a); va_end(a); add(b, n < (int)sizeof b ? (size_t)n : sizeof b - 1); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static char *slurp(const char *p, size_t *k) { int f = open(p, O_RDONLY | O_CLOEXEC); if (f < 0) return 0; size_t n = 0, c = 65536; char *b = malloc(c + 1); ssize_t r; while ((r = read(f, b + n, c - n)) > 0) { n += (size_t)r; if (n == c) b = realloc(b, (c *= 2) + 1); } close(f); b[n] = 0; if (k) *k = n; return b; }
static char *line(const char *p) { char *b = slurp(p, 0); if (!b) return strdup(""); b[strcspn(b, "\n")] = 0; return b; }

// A line for the screen and the top of the file. "data" sends them with a = in front.
static void tell(const char *what, const char *f, ...) {
    char b[600]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a);
    out("%-16s%s\n", what, b); if (loud) { printf("=%s|%s\n", what, b); fflush(stdout); }
}

// ---- how fast
static double mhz(void) { double best = 0; for (int go = 0; go < 3; go++) { unsigned long n = 400000; unsigned x = 3; double t = now(); __asm__ volatile("1: .rept 16; imul %1, %1; .endr; dec %0; jnz 1b" : "+r"(n), "+r"(x) :: "cc"); t = now() - t; double m = 400000 * 48 / t / 1e6; if (m > best) best = m; } return best; }      // 16 multiplications in a row take 48 ticks, whatever the box says
static void pin(int c) { cpu_set_t s; CPU_ZERO(&s); if (c < 0) for (int i = 0; i < 64; i++) CPU_SET(i, &s); else CPU_SET(c, &s); sched_setaffinity(0, sizeof s, &s); }
static double all[64]; static volatile int go, ncpu;
static void *busy(void *p) { int c = (int)(long)p; pin(c); while (!go) sched_yield(); double e = now() + 1.5, m = 0; while (now() < e) m = mhz(); all[c] = m; return 0; }
static void cpu(void) {
    char *i = slurp("/proc/cpuinfo", 0), *n = i ? strstr(i, "model name") : 0; char nm[80] = "?"; if (n && (n = strchr(n, ':'))) { snprintf(nm, 80, "%s", n + 2); nm[strcspn(nm, "\n")] = 0; } free(i);
    ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN); if (ncpu > 64) ncpu = 64; tell("Processor", "%s, %d cores", nm, ncpu);
    double lo = 1e9, hi = 0; char b[400]; int k = 0; for (int c = 0; c < ncpu; c++) { pin(c); double m = mhz(); m = mhz(); if (m < lo) lo = m; if (m > hi) hi = m; k += snprintf(b + k, sizeof b - (size_t)k, " %.0f", m); } pin(-1);
    pthread_t t[64]; go = 0; for (int c = 0; c < ncpu; c++) pthread_create(&t[c], 0, busy, (void *)(long)c); go = 1; for (int c = 0; c < ncpu; c++) pthread_join(t[c], 0);
    double al = 1e9; for (int c = 0; c < ncpu; c++) if (all[c] < al) al = all[c];
    tell("", "%.0f MHz alone, %.0f MHz when all of them work", hi, al); out("each core alone:%s\nslowest %.0f\n", b, lo);
    double w = now(); for (int c = 0; c < 200000; c++) syscall(110); w = (now() - w) / 200000 * 1e9; int p[2], q[2]; double sw = 0; char x = 0; if (!pipe(p) && !pipe(q)) { pid_t f = fork(); if (!f) { for (int c = 0; c < 20000; c++) if (read(p[0], &x, 1) != 1 || write(q[1], &x, 1) != 1) break; _exit(0); } sw = now(); for (int c = 0; c < 20000; c++) if (write(p[1], &x, 1) != 1 || read(q[0], &x, 1) != 1) break; sw = (now() - sw) / 40000 * 1e6; waitpid(f, 0, 0); }
    double worst = 0, sum = 0; for (int c = 0; c < 200; c++) { struct timespec z = { 0, 1000000 }; double s = now(); nanosleep(&z, 0); s = (now() - s) * 1e6 - 1000; sum += s; if (s > worst) worst = s; }
    out("a system call takes %.0f ns, a switch %.1f us, waking up %.0f us late, %.0f at worst\n", w, sw, sum / 200, worst);
}
static void mem(void) {
    char *m = slurp("/proc/meminfo", 0); unsigned long tot = 0, fr = 0; if (m) { sscanf(m, "MemTotal: %lu", &tot); char *a = strstr(m, "MemAvailable:"); if (a) sscanf(a, "MemAvailable: %lu", &fr); } free(m);
    size_t n = fr > 700000 ? 256u << 20 : 32u << 20; char *a = malloc(n), *b = malloc(n); if (!a || !b) return; memset(a, 1, n); memset(b, 2, n); double best = 0; for (int i = 0; i < 4; i++) { double t = now(); memcpy(a, b, n); t = (double)n / (now() - t) / 1e9; if (t > best) best = t; }
    size_t k = n / 64; uint32_t *l = (uint32_t *)a; for (size_t i = 0; i < k; i++) l[i * 16] = (uint32_t)i; srand(1); for (size_t i = k - 1; i; i--) { size_t j = ((size_t)rand() << 15 ^ (size_t)rand()) % i; uint32_t s = l[i * 16]; l[i * 16] = l[j * 16]; l[j * 16] = s; }
    uint32_t at = 0; double t = now(); for (int i = 0; i < 3000000; i++) at = l[at * 16]; t = (now() - t) / 3000000 * 1e9; tell("Memory", "%.1f GB, %.1f GB free, copies %.1f GB a second", (double)tot / 1048576, (double)fr / 1048576, best); out("finding something in it takes %.0f ns (%u)\n", t, at & 1); free(a); free(b);
}
static void *seek(void *p) { long *a = p; char *b = 0; if (posix_memalign((void **)&b, 4096, 4096)) return 0; unsigned s = (unsigned)a[2] * 7919 + (unsigned)time(0); long n = 0; double e = now() + 1; while (now() < e) { off_t o = (off_t)(((unsigned long)rand_r(&s) << 31 ^ (unsigned long)rand_r(&s)) % (unsigned long)a[1]) * 4096; if (pread((int)a[0], b, 4096, o) != 4096) break; n++; } a[3] = n; free(b); return 0; }
static void disks(void) {
    struct dirent **d; int n = scandir("/sys/class/block", &d, 0, alphasort);
    for (int i = 0; i < n; i++) {
        char p[400], *nm = d[i]->d_name; snprintf(p, 400, "/sys/class/block/%s/partition", nm); if (nm[0] == '.' || !access(p, F_OK) || !strncmp(nm, "live", 4) || !strncmp(nm, "ram", 3) || !strncmp(nm, "loop", 4) || !strncmp(nm, "sr", 2)) continue;
        snprintf(p, 400, "/sys/class/block/%s/size", nm); char *s = line(p); long sec = atol(s); free(s); snprintf(p, 400, "/sys/class/block/%s/device/model", nm); s = line(p); for (int k = (int)strlen(s); k-- && s[k] == ' ';) s[k] = 0; if (sec < 2 << 11) { free(s); continue; }
        snprintf(p, 400, "/dev/%s", nm); int f = open(p, O_RDONLY | O_CLOEXEC); if (f < 0) { free(s); continue; }
        char *b = malloc(1 << 20); double t = now(), e = t + 1.5; long got = 0; off_t o = (off_t)(sec / 8 * 3) * 512 / 4096 * 4096; while (now() < e && got < 4l << 30) { ssize_t r = pread(f, b, 1 << 20, o + got); if (r <= 0) break; got += r; } double sq = (double)got / (now() - t) / 1e6;
        long a[8][4]; pthread_t th[8]; long one, eight = 0; a[0][0] = f; a[0][1] = sec / 8 - 1; a[0][2] = 1; a[0][3] = 0; seek(a[0]); one = a[0][3]; for (int k = 0; k < 8; k++) { a[k][0] = f; a[k][1] = sec / 8 - 1; a[k][2] = k + 2; a[k][3] = 0; pthread_create(&th[k], 0, seek, a[k]); } for (int k = 0; k < 8; k++) { pthread_join(th[k], 0); eight += a[k][3]; }
        tell(strncmp(nm, "usb", 3) ? "Disk" : "Stick", "%s, %.0f GB, reads %.0f MB a second", s[0] ? s : nm, (double)sec * 512 / 1e9, sq); out("%s: %ld small reads a second, %ld with eight asking at once\n", nm, one, eight); free(b); free(s); close(f);
    }
}
static int sh(const char *c, char *b, int n) { FILE *f = popen(c, "r"); int k = f ? (int)fread(b, 1, (size_t)n - 1, f) : 0; b[k] = 0; return f ? pclose(f) : -1; }
static void net(int far) {
    struct dirent **d; int n = scandir("/sys/class/net", &d, 0, alphasort), any = 0; char b[4096];
    for (int i = 0; i < n; i++) { char p[400], *nm = d[i]->d_name; if (nm[0] == '.' || !strcmp(nm, "lo")) continue; snprintf(p, 400, "/sys/class/net/%s/operstate", nm); char *s = line(p); snprintf(p, 400, "/sys/class/net/%s/speed", nm); char *v = line(p); int w = !strncmp(nm, "wl", 2), up = !strcmp(s, "up"); any |= up; tell(w ? "Wi-Fi" : "Cable", up ? atoi(v) > 0 ? "connected, %s Mbit" : "connected" : w ? "not connected" : "nothing plugged in", v); free(s); free(v); }
    char *w = slurp("/sys/kernel/thunder/wifi", 0); if (w && w[0]) { int k = 0; for (char *p = w; (p = strstr(p, "net=")); p += 4) k++; char c[80] = "?"; char *q = strstr(w, "card="); if (q) { snprintf(c, 80, "%s", q + 5); c[strcspn(c, "\n")] = 0; } tell("Wi-Fi card", "%s, %d networks in reach", c, k); for (char *l = strtok(w, "\n"); l; l = strtok(0, "\n")) if (strncmp(l, "net=", 4) && strncmp(l, "ssid=", 5) && strncmp(l, "air=", 4) && strncmp(l, "saved=", 6)) out("  %s\n", l); } free(w);
    if (!any) return;
    char gw[40] = ""; sh("ip -4 route show default 2>/dev/null | awk '{print $3; exit}'", gw, 40); gw[strcspn(gw, "\n")] = 0; if (!gw[0]) { tell("Internet", "no answer from the router yet"); return; }
    snprintf(b, 200, "ping -n -q -c 5 -i 0.2 -W 1 %.39s 2>&1 | tail -2", gw); char r[600]; sh(b, r, 600); out("router: %s", r);
    double t = now(); struct addrinfo h = { .ai_socktype = SOCK_STREAM }, *a = 0; h.ai_family = AF_INET; int e = getaddrinfo("deb.debian.org", "80", &h, &a); t = now() - t; if (e || !a) { tell("Internet", "the router answers, but names don't resolve (%s)", gai_strerror(e)); return; }
    int f = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0); struct timeval lim = { 4, 0 }; setsockopt(f, SOL_SOCKET, SO_RCVTIMEO, &lim, sizeof lim); setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &lim, sizeof lim); double c = now(); if (connect(f, a->ai_addr, a->ai_addrlen)) { tell("Internet", "names work, but nothing answers (%s)", strerror(errno)); close(f); return; } c = now() - c;
    const char *q = "GET /debian/dists/stable/main/Contents-amd64.gz HTTP/1.0\r\nHost: deb.debian.org\r\n\r\n"; long got = 0; double s = now(), l = s + (far ? 5 : 1.5); static char big[1 << 18]; if (write(f, q, strlen(q)) > 0) for (ssize_t k; now() < l && (k = read(f, big, sizeof big)) > 0;) got += k; s = now() - s; close(f); freeaddrinfo(a);
    tell("Internet", "works, %.0f Mbit a second", (double)got * 8 / s / 1e6); out("a name took %.0f ms, a connection %.0f ms, %ld KB in %.1f s\n", t * 1000, c * 1000, got >> 10, s);
}
static void people(void) {        // who's running, who's big, and when they got started
    out("\n## Running\n"); DIR *d = opendir("/proc"); for (struct dirent *e; d && (e = readdir(d));) { if (!isdigit((unsigned char)e->d_name[0])) continue; char p[300]; snprintf(p, 300, "/proc/%s/stat", e->d_name); char *s = line(p), *n = strchr(s, '('), *z = strrchr(s, ')'); if (n && z) { unsigned long ut, st; long rss; unsigned long long at; *z = 0; if (sscanf(z + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %*d %*d %*d %*d %*d %*d %llu %*u %ld", &ut, &st, &at, &rss) == 4 && rss) out("%6s %-16s %6ld KB  %.1f s of work, started at %.1f s\n", e->d_name, n + 1, rss * 4, (double)(ut + st) / 100, (double)at / 100); } free(s); } if (d) closedir(d);
}
static void put(const char *head, const char *p, size_t most) { size_t n = 0; char *b = slurp(p, &n); if (!b || !n) { free(b); return; } size_t s = n > most ? n - most : 0; out("\n## %s\n", head); add(b + s, n - s); free(b); }

// ---- the black marker
static int wordy(int c) { return isalnum((unsigned char)c) || c == '_'; }
static void hide(const char *w, const char *by) { size_t k = strlen(w), m = strlen(by); if (k < 3 || !strcmp(w, "thunder") || !strcmp(w, "user") || !strcmp(w, "root") || !strcmp(w, "localhost")) return; for (char *p = txt; (p = strcasestr(p, w));) { size_t at = (size_t)(p - txt); if ((at && wordy(p[-1])) || wordy(p[k])) { p += k; continue; } char *n = malloc(len + m + 1); memcpy(n, txt, at); memcpy(n + at, by, m); memcpy(n + at + m, p + k, len - at - k + 1); free(txt); txt = n; len = len - k + m; cap = len + 1; p = txt + at + m; } }
static void mask(void) {
    if (!txt) return;
    for (char *p = txt; *p; p++) {          // 52:54:00:12:34:56 becomes 52:54:00:xx:xx:xx, and 192.168.1.20 becomes 192.x.x.x
        if ((p > txt && (wordy(p[-1]) || p[-1] == ':' || p[-1] == '.')) || !isxdigit((unsigned char)*p)) continue;
        char *q = p; int g = 0; while (g < 6) { int k = 0; while (k < 2 && isxdigit((unsigned char)q[k])) k++; if (!k) break; q += k; g++; if (g < 6) { if (*q != ':') break; q++; } }
        if (g == 6 && *q != ':' && !wordy(*q)) { int c = 0; for (char *s = p; s < q; s++) if (*s == ':') c++; else if (c >= 3) *s = 'x'; p = q - 1; continue; }
        if (!isdigit((unsigned char)*p)) continue;
        for (q = p, g = 0; g < 4;) { int k = 0; while (k < 3 && isdigit((unsigned char)q[k])) k++; if (!k) break; q += k; g++; if (g < 4) { if (*q != '.') break; q++; } }
        if (g == 4 && *q != '.' && !wordy(*q) && strncmp(p, "127.", 4) && strncmp(p, "0.", 2)) { int c = 0; for (char *s = p; s < q; s++) if (*s == '.') c++; else if (c) *s = 'x'; p = q - 1; }
    }
    struct passwd *u; setpwent(); while ((u = getpwent())) if (u->pw_uid >= 1000 && u->pw_uid < 60000) { char full[128]; snprintf(full, 128, "%s", u->pw_gecos ? u->pw_gecos : ""); full[strcspn(full, ",")] = 0; hide(u->pw_name, "somebody"); hide(full, "Somebody"); } endpwent();
    char h[65] = ""; gethostname(h, 64); hide(h, "this-pc");
    DIR *d = opendir("/etc/thunder/wifi"); for (struct dirent *e; d && (e = readdir(d));) { char p[300]; snprintf(p, 300, "/etc/thunder/wifi/%s", e->d_name); char *b = slurp(p, 0); if (!b) continue; for (char *l = strtok(b, "\n"); l; l = strtok(0, "\n")) if (!strncmp(l, "ssid=", 5)) hide(l + 5, "NETWORK"); else if (!strncmp(l, "key=", 4)) hide(l + 4, "KEY"); free(b); } if (d) closedir(d);
}

static void data(int far) {
    char b[200]; time_t t = time(0); strftime(b, 200, "%Y-%m-%d %H:%M", localtime(&t)); char *v = slurp("/usr/lib/os-release", 0), *q = v ? strstr(v, "PRETTY_NAME=\"") : 0, *z = v ? strstr(v, "BUILD_ID=") : 0; char ver[60] = "ThunderOS", bld[24] = ""; if (q) { snprintf(ver, 60, "%s", q + 13); ver[strcspn(ver, "\"")] = 0; } if (z) { snprintf(bld, 24, "%s", z + 9); bld[strcspn(bld, "\n")] = 0; } free(v); out("%s, built %s, checked on %s\n\n", ver, bld, b);
    char *root = line("/sys/kernel/thunder/root"), *up = line("/proc/uptime"); out("started from %s, up %.0f s\n", root, atof(up)); free(root); free(up);
    cpu(); mem(); disks(); net(far); people();
    put("What the kernel sees", "/sys/kernel/thunder/report", 1 << 20); int n = klogctl(10, 0, 0); if (n > 0) { char *k = malloc((size_t)n + 1); n = klogctl(3, k, n); if (n > 0) { out("\n## Kernel log\n"); add(k, (size_t)n); } free(k); }
    DIR *d = opendir("/run/log"); for (struct dirent *e; d && (e = readdir(d));) if (strstr(e->d_name, ".log")) { char p[300]; snprintf(p, 300, "/run/log/%s", e->d_name); put(e->d_name, p, 12000); } if (d) closedir(d);
    if (!access("/sys/module/nvidia/version", F_OK) || !access("/var/lib/thunder/nvidia.log", F_OK)) {      // how is the graphics card doing?
        char b[4000]; sh("cat /sys/module/nvidia/version; timeout 30 /usr/lib/thunder/present/spin card 2>&1; timeout 20 /usr/local/bin/nvidia-smi -q 2>&1 | grep -viE 'serial|uuid' | head -60", b, sizeof b); out("\n## Graphics card\n%s", b); put("The driver's last start", "/var/lib/thunder/nvidia.log", 30000);
    }
    put("Mounted", "/proc/mounts", 8000); put("Memory in detail", "/proc/meminfo", 4000);
    struct dirent **l; int k = scandir("/var/log/thunder", &l, 0, alphasort); for (int i = k > 3 ? k - 3 : 0; i < k; i++) if (!strncmp(l[i]->d_name, "crash", 5)) { char p[300]; snprintf(p, 300, "/var/log/thunder/%s", l[i]->d_name); put(l[i]->d_name, p, 40000); }
}
// FAT doesn't like colons in names
static int save(const char *how, char *where, size_t n) {
    char d[256], t[40]; time_t c = time(0); strftime(t, 40, "%Y-%m-%d %H.%M", localtime(&c)); const char *h = getenv("HOME"); struct stat sa, sb; int stick = !stat("/media", &sa) && !stat("/media/THUNDEROS", &sb) && sa.st_dev != sb.st_dev && !access("/media/THUNDEROS", W_OK);
    if (stick) strcpy(d, "/media/THUNDEROS/Reports"); else if (getuid()) snprintf(d, 256, "%s/Reports", h ? h : "/tmp"); else strcpy(d, "/var/log/thunder"); mkdir(d, 0755);
    snprintf(where, n, "%s/%s %s.txt", d, t, how); int f = open(where, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (f < 0) return -1; size_t o = 0; for (ssize_t r; o < len && (r = write(f, txt + o, len - o)) > 0;) o += (size_t)r; int bad = o < len || fsync(f); close(f); return bad ? -1 : stick;
}

// ---- the parts with a person in them
struct ev { struct timeval t; unsigned short type, code; int v; };
static int waitfor(const char *what) {          // looks at the keyboard and mouse themselves. Says if it was the right one, never which other one it was
    struct pollfd f[32]; int n = 0, wheel = !strcmp(what, "wheel"), code = atoi(what), other = 0; for (int i = 0; i < 32; i++) { char p[40]; snprintf(p, 40, "/dev/input/event%d", i); int d = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC); if (d >= 0) f[n++] = (struct pollfd){ d, POLLIN, 0 }; }
    for (double e = now() + 12; now() < e;) { if (poll(f, (nfds_t)n, 200) <= 0) continue; for (int i = 0; i < n; i++) if (f[i].revents) { struct ev v[64]; ssize_t r = read(f[i].fd, v, sizeof v); for (int k = 0; k < (int)(r / (ssize_t)sizeof *v); k++) { if (wheel && v[k].type == 2 && v[k].code == 8 && v[k].v) { puts(v[k].v < 0 ? "down" : "up"); return 0; } if (!wheel && v[k].type == 1 && v[k].v == 1) { if (v[k].code == code) { puts("yes"); return 0; } if (code < 0x100 && v[k].code < 0x100 && !other) { other = 1; if (v[k].code == 28) { puts("skip"); return 0; } } } } } }
    puts(other ? "another" : "nothing"); return 0;
}
static int ask(const char *what, char *b) { char c[128]; snprintf(c, 128, "sudo -n " ME " wait %s 2>/dev/null", what); b[0] = 0; sh(c, b, 32); b[strcspn(b, "\n")] = 0; tcflush(0, TCIFLUSH); return b[0]; }
static void tune(void) {
    FILE *f = popen("pacat --rate=48000 --format=s16le --channels=2 --latency-msec=100 2>/dev/null", "w"); if (!f) return; signal(SIGPIPE, SIG_IGN);
    for (int i = 0; i < 48000 * 2; i++) { int r = i >= 48000, k = i % 48000; double a = 9000 * fmin(1, fmin(k, 40000 - k) / 3000.0), w = k < 40000 ? a * sin(k * 2 * M_PI * (r ? 659 : 440) / 48000) : 0; short s[2] = { r ? 0 : (short)w, r ? (short)w : 0 }; fwrite(s, 4, 1, f); }
    pclose(f);
}
static void row(const char *a, const char *b) { printf("  \033[2m%-15s\033[0m%s\n", a, b); fflush(stdout); }
static char *input(char *b, int n) { fflush(stdout); if (!fgets(b, n, stdin)) b[0] = 0; b[strcspn(b, "\n")] = 0; return b; }
static int person(void) {
    char b[600], a[32], l[8192]; printf("\n  \033[1mCheck this PC\033[0m\n\n  This takes about two minutes: it measures how fast everything is, then asks\n  you a few things. It ends in one text file, without names, passwords,\n  addresses or anything you type. Nothing gets sent anywhere.\n\n  Press Enter to start. "); input(b, 600); puts("");
    FILE *f = popen("sudo -n " ME " data", "r"); if (!f) return 1;
    int any = 0; while (fgets(l, sizeof l, f)) if (l[0] == '=') { any = 1; char *p = strchr(l, '|'); if (p) { *p = 0; p[1 + strcspn(p + 1, "\n")] = 0; row(l + 1, p + 1); } } else add(l + 1, strlen(l + 1)); if (pclose(f) || !any) { puts("  That didn't work: this account can't look at the hardware. An account that may install things can."); return 1; }
    char *sys = txt; size_t sl = len; txt = 0; len = cap = 0; out("## What you said\n"); puts("\n  Now you.\n");
    printf("  Scroll the wheel towards you, two or three clicks.  "); fflush(stdout); ask("wheel", a); const char *w = !strcmp(a, "down") ? "works" : !strcmp(a, "up") ? "arrives, but the wrong way around" : "nothing arrived"; puts(w); out("wheel towards you: %s\n", w);
    printf("  Press the right mouse button.  "); fflush(stdout); ask("273", a); puts(!strcmp(a, "yes") ? "works" : "nothing arrived"); out("right button: %s\n", a);
    printf("  Press the key for louder. No such key? Then Enter.  "); fflush(stdout); ask("115", a); puts(!strcmp(a, "yes") ? "works" : !strcmp(a, "skip") ? "skipped" : !strcmp(a, "another") ? "some other key arrived" : "nothing arrived"); out("louder key: %s\n", a);
    printf("\n  Two notes now, the first one left, the second one right. "); fflush(stdout); tune(); printf("\n  Where did you hear them?  1 front headphones  2 speakers or the back\n                            3 both  4 nowhere  5 left and right were swapped\n  "); input(b, 40); out("sound: %s of 1 front, 2 back, 3 both, 4 nowhere, 5 swapped\n", b);
    printf("\n  Is the picture sharp, and does it fill the whole screen? y or n  "); input(b, 200); out("picture: %s\n", b);
    printf("\n  Did anything feel slow, odd or broken so far? Write it down, or just press Enter.\n  "); input(b, 600); if (b[0]) out("note: %s\n", b); out("\n"); add(sys, sl); mask();
    char where[400]; int r = save("check", where, 400); if (r < 0) printf("\n  The report could not be saved: %s\n", strerror(errno)); else if (r) printf("\n  \033[1mDone.\033[0m It's on the stick THUNDEROS, in the folder Reports.\n"); else printf("\n  \033[1mDone.\033[0m It's in %s\n", where);
    puts("  You can close this window.\n"); return r < 0;
}
int main(int c, char **v) {
    const char *a = c > 1 ? v[1] : ""; if (!*a) return person();
    if (getuid()) { fprintf(stderr, "this part needs root\n"); return 1; }
    if (!strcmp(a, "wait") && c > 2) return waitfor(v[2]);
    if (!strcmp(a, "data")) { loud = 1; data(1); mask(); for (char *p = txt; p && *p;) { char *e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p); putchar(' '); fwrite(p, 1, n, stdout); putchar('\n'); p += n + (e != 0); } return 0; }
    if (!strcmp(a, "quiet")) { (void)!nice(5); data(0); mask(); char w[400]; int r = save("start", w, 400); printf("%s %s\n", r < 0 ? "could not save" : "saved", w); return r < 0; }
    return 1;
}
