// PID 1. Mounts are the kernel's job, so this starts a handful of daemons, logs you in and cleans up at the end.
#define _GNU_SOURCE
#include <crypt.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stop;
static char cmd[1024]; static int logfd = -1;
static void say(const char *f, ...) { char b[512]; va_list a; va_start(a, f); int n = vsnprintf(b, sizeof b - 1, f, a); va_end(a); b[n++] = '\n'; if (logfd >= 0) (void)!write(logfd, b, n); if (strstr(cmd, "verbose")) (void)!write(2, b, n); }
static unsigned g32be(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static int slurp(const char *p, char *b, int n) { int f = open(p, O_RDONLY | O_CLOEXEC); if (f < 0) return -1; int r = read(f, b, n - 1); close(f); if (r < 0) return -1; b[r] = 0; b[strcspn(b, "\n")] = 0; return r; }
static const char *opt(const char *k) { static char v[128]; char c[1024]; strcpy(c, cmd); int l = strlen(k); for (char *t = strtok(c, " "); t; t = strtok(0, " ")) if (!strncmp(t, k, l) && (!t[l] || t[l] == '=')) { snprintf(v, sizeof v, "%s", t[l] ? t + l + 1 : ""); return v; } return 0; }

struct svc { const char *name; char *argv[10]; const char *user, *need; pid_t pid; time_t at; int fails; };
static struct svc sv[] = {
    { "dbus", { "/usr/bin/dbus-daemon", "--system", "--nofork", "--nopidfile" } },
    { "seatd", { "/usr/sbin/seatd", "-g", "video", "-l", "error" } },
    { "sshd", { "/usr/sbin/sshd", "-D", "-e" }, .need = "/etc/thunder/ssh" },
    { "veil", { "/usr/sbin/thunder-veil" }, .need = "/etc/thunder/opsec" },
    { "i2p", { "/usr/bin/setpriv", "--reuid=i2pd", "--regid=i2pd", "--clear-groups", "/usr/bin/i2pd", "--conf=/etc/thunder/i2pd.conf", "--datadir=/var/lib/i2pd" }, .need = "/etc/thunder/i2p" },
    { "avahi", { "/usr/sbin/avahi-daemon" }, .need = "/etc/thunder/print" },            // printers: who's on the network, who's on a cable, and who does the talking
    { "ipp-usb", { "/usr/sbin/ipp-usb", "standalone" }, .need = "/etc/thunder/print" },
    { "cups", { "/usr/sbin/cupsd", "-f" }, .need = "/etc/thunder/print" },
};
static void quiet(const char *name) { char p[96]; snprintf(p, 96, "/run/log/%s.log", name); int f = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644), z = open("/dev/null", O_RDONLY); dup2(z, 0); if (f >= 0) { dup2(f, 1); dup2(f, 2); close(f); } close(z); }
static void clean(void) { sigset_t s; sigemptyset(&s); sigprocmask(SIG_SETMASK, &s, 0); for (int i = 1; i < 32; i++) signal(i, SIG_DFL); setsid(); }
static time_t ticks(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec; }       // the clock on the wall jumps when the internet knows better, this one doesn't
static void start(struct svc *s) { if (s->need && access(s->need, F_OK)) return; if (access(s->argv[0], X_OK)) return; s->at = ticks(); s->pid = fork(); if (!s->pid) { clean(); quiet(s->name); execv(s->argv[0], s->argv); _exit(127); } say("[init] %s", s->name); }
static void tell(const char *f, const char *t) { int d = open(f, O_WRONLY | O_CLOEXEC); if (d >= 0) { if (write(d, t, strlen(t)) < 0) say("[init] %s didn't take %s", f, t); close(d); } }
static void doors(void) {      // whatever has to be shut is shut before anybody else gets to run
    char b[80]; int l, u, p; if (slurp("/etc/thunder/opsec", b, 80) > 0 && sscanf(b, "%d %d %d", &l, &u, &p) == 3 && l == 2) { snprintf(b, 80, "%d %d", u, p); tell("/sys/kernel/thunder/veil", b); }
    if (!access("/etc/thunder/vpn/.on", F_OK)) { if (!access("/etc/thunder/vpn/.lock", F_OK)) tell("/sys/kernel/thunder/vpn", "lock"); pid_t v = fork(); if (!v) { clean(); quiet("vpn"); execl("/usr/lib/thunder/vpn", "vpn", "boot", (char *)0); _exit(1); } }
}
// The I2P router asks around for neighbours once. If nobody answers it sits there for good, so it gets to ask again: after 4 minutes, then 8, 16, 32.
// Its own page says how many it knows, counting itself. A child does the asking, PID 1 waits for nobody.
static int asked;
static void lonely(struct svc *s) {
    static pid_t of; static time_t at; time_t t = ticks();
    if (of != s->pid) { of = s->pid; at = t + (240 << asked); if (asked < 3) asked++; return; }
    if (t < at) return;
    at = t + 240;
    pid_t me = fork(); if (me) return;
    clean(); quiet(s->name); int f = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0); struct timeval w = { 5, 0 }; struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(7070), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    setsockopt(f, SOL_SOCKET, SO_RCVTIMEO, &w, sizeof w); static char b[65536]; int g = 0, r; const char *q = "GET / HTTP/1.0\r\nHost: 127.0.0.1:7070\r\n\r\n";
    if (connect(f, (void *)&to, sizeof to) || write(f, q, strlen(q)) < 0) _exit(0);
    while (g < (int)sizeof b - 1 && (r = read(f, b + g, sizeof b - 1 - g)) > 0) g += r;
    char *k = strstr(b, "Routers:"); if (k && (k = strpbrk(k, "0123456789")) && atoi(k) < 3) { printf("nobody out there yet, asking again\n"); fflush(stdout); kill(s->pid, SIGTERM); }
    _exit(0);
}
static void watch(void) { for (unsigned i = 0; i < sizeof sv / sizeof *sv; i++) { struct svc *s = &sv[i]; if (!s->need) continue; int w = !access(s->need, F_OK); if (!w) { s->fails = 0; if (!strcmp(s->name, "i2p")) asked = 0; } if (w && s->pid <= 0 && s->fails < 5 && ticks() - s->at > 1) start(s); else if (!w && s->pid > 0) kill(s->pid, SIGTERM); else if (s->pid > 0 && !strcmp(s->name, "i2p")) lonely(s); } }

// ---- the disk had a bad day. The kernel only reads it until somebody took a look
static void news(const char *what, const char *head, const char *text) {      // shows up as a notification
    char p[96], b[600]; mkdir("/run/thunder/news", 0755); snprintf(p, 96, "/run/thunder/news/%ld-%s", (long)time(0), what); int n = snprintf(b, 600, "%s\n%s\n", head, text), f = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644); if (f >= 0) { (void)!write(f, b, n); close(f); }
}
static void stale(void) {                 // ten minutes on, it's not news any more. By our own watch, because the one on the wall gets set
    static struct { char n[64]; time_t at; int here; } had[32]; DIR *d = opendir("/run/thunder/news"); if (!d) return; for (int i = 0; i < 32; i++) had[i].here = 0;
    for (struct dirent *e; (e = readdir(d));) {
        int k = -1; if (e->d_name[0] == '.' || strlen(e->d_name) > 63) continue;
        for (int i = 0; i < 32; i++) { if (had[i].at && !strcmp(had[i].n, e->d_name)) { k = i; break; } if (!had[i].at && k < 0) k = i; } if (k < 0) continue;
        if (!had[k].at) { strcpy(had[k].n, e->d_name); had[k].at = ticks() + 1; } had[k].here = 1; if (ticks() - had[k].at > 600) unlinkat(dirfd(d), e->d_name, 0);
    }
    for (int i = 0; i < 32; i++) if (!had[i].here) had[i].at = 0;
    closedir(d);
}
static void full(void) {                  // the kernel had to close something, and whoever sits here should know why
    static long had; char b[320], t[200], *c, *l; long n; int f = open("/sys/kernel/thunder/memory", O_RDONLY | O_CLOEXEC), r = f < 0 ? -1 : (int)read(f, b, 319); if (f >= 0) close(f);
    if (r <= 0) return; b[r] = 0; if (!(c = strstr(b, "closed=")) || (n = atol(c + 7)) <= had) return;
    had = n; if (!(l = strstr(c, "last="))) return;
    l += 5; l[strcspn(l, "\n")] = 0; static const char *tabs[] = { "Isolated Web", "Web Content", "WebExtensions", "Isolated Serv", "Privileged Con" }; for (unsigned i = 0; i < sizeof tabs / sizeof *tabs; i++) if (!strncmp(l, tabs[i], strlen(tabs[i]))) l = "A Firefox tab";
    if (!strncmp(l, "firefox", 7)) l = "Firefox";
    snprintf(t, 200, "%s used the most, so it had to close.", l); news("memory", "Memory was full", t);
}
static int fsck(const char *dev, const char *how, const char *text) {          // 0 fine, 1 or 2 mended, 4 and up not
    int pp[2]; if (pipe2(pp, O_CLOEXEC)) return 8; pid_t p = fork();
    if (!p) { clean(); quiet("fsck"); dup2(pp[1], 3); execl("/sbin/e2fsck", "e2fsck", how, "-C3", dev, (char *)0); _exit(127); }
    close(pp[1]); FILE *f = fdopen(pp[0], "r"); char l[256], t[96]; int was = -1;
    while (f && fgets(l, 256, f)) { static const int at[] = { 0, 70, 90, 92, 95, 100 }; int pass; long k, n; if (!text || sscanf(l, "%d %ld %ld", &pass, &k, &n) != 3 || pass < 1 || pass > 5 || n < 1) continue; int pc = at[pass - 1] + (int)((at[pass] - at[pass - 1]) * k / n); if (pc != was) { was = pc; snprintf(t, 96, "%s, %d%%", text, pc); tell("/sys/kernel/thunder/splash", t); } }
    if (f) fclose(f); int st = 0; while (waitpid(p, &st, 0) < 0 && errno == EINTR) ; return WIFEXITED(st) ? WEXITSTATUS(st) : 8;
}
static void checkup(void) {
    char b[96], nm[40], st[16], dev[48]; if (slurp("/sys/kernel/thunder/root", b, 96) <= 0 || sscanf(b, "%39s %15s", nm, st) != 2 || strcmp(st, "check")) return;
    snprintf(dev, 48, "/dev/%s", nm); tell("/sys/kernel/thunder/splash", "Checking your files"); int r = fsck(dev, "-p", "Checking your files"), bad = r & ~3;
    say("[init] looked at %s: %d", dev, r); if (bad) { r = fsck(dev, "-y", "Repairing your files"); say("[init] repaired %s: %d", dev, r); }
    if (mount(dev, "/", "ext2", MS_REMOUNT, r & ~3 ? "force" : "")) say("[init] / stays read-only: %s", strerror(errno));
    if (r & ~3) news("disk", "This disk has a problem", "ThunderOS couldn't repair all of it. Copy your files somewhere safe soon."); else if (bad) news("disk", "Your disk got repaired", "It was damaged. Files that lost their name are in /lost+found.");
}

// Somebody picked Rescue in the start menu. That comes before everything else, with the disk only open for reading. Whatever it says afterwards: carry on, start over, or off.
static void down(int how);
static void rescue(void) {
    char b[96], nm[40], dev[48]; int st = 0; pid_t p = fork(); if (!p) { clean(); quiet("rescue"); execl("/usr/lib/thunder/rescue", "rescue", (char *)0); _exit(0); }
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) ;
    if (WIFEXITED(st) && WEXITSTATUS(st)) down(WEXITSTATUS(st) == 2 ? SIGUSR2 : SIGTERM);
    if (slurp("/sys/kernel/thunder/root", b, 96) > 0 && sscanf(b, "%39s", nm) == 1 && !strstr(b, " check")) { snprintf(dev, 48, "/dev/%s", nm); if (mount(dev, "/", "ext2", MS_REMOUNT, "")) say("[init] / stays read-only: %s", strerror(errno)); }
}

// What the kernel said before it went down last time. If it only stopped talking, a frozen PC say, that's worth keeping too, just not worth a notification.
static void crashed(void) {
    static char b[140000]; int f = open("/sys/kernel/thunder/crash", O_RDONLY | O_CLOEXEC), n = 0, r; if (f < 0) return;
    while ((r = read(f, b + n, sizeof b - n)) > 0) n += r;
    close(f); if (!n) return;
    char p[96], t[32]; time_t c = time(0); strftime(t, 32, "%Y-%m-%d %H.%M.%S", localtime(&c)); mkdir("/var/log/thunder", 0755);
    struct dirent **l; int k = scandir("/var/log/thunder", &l, 0, alphasort), old = 0; for (int i = k; i--;) if (!strncmp(l[i]->d_name, "crash", 5) && ++old > 4) { snprintf(p, 96, "/var/log/thunder/%.60s", l[i]->d_name); unlink(p); }
    snprintf(p, 96, "/var/log/thunder/crash %s.txt", t); f = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); if (f < 0) return;
    int ok = write(f, b, n) == n && !fsync(f); close(f); if (ok) tell("/sys/kernel/thunder/crash", "clear");
    if (memmem(b, n, "*** ThunderOS stopped", 21)) news("crash", "ThunderOS had to start again", "Something in it broke. What happened is written down, so it can get fixed.");
    say("[init] last time's log is in %s", p);
}

// ---- what time it is. The clock on the board is only a start, the internet knows better. Whoever sets it by hand gets left alone.
static void board(void) { char b[64] = ""; int f = open("/etc/thunder/clock", O_RDONLY | O_CLOEXEC); if (f < 0) return; int n = (int)read(f, b, 63); close(f); if (n > 0 && strstr(b, "rtc=local")) { time_t t = time(0); struct tm m; localtime_r(&t, &m); struct timezone z = { (int)(-m.tm_gmtoff / 60), 0 }; settimeofday(0, &z); } }
static void speed(void) { char b[24], m[32]; if (slurp("/etc/thunder/power", b, 24) > 0) { b[strcspn(b, "\n")] = 0; snprintf(m, 32, "mode=%s", b); tell("/sys/kernel/thunder/power", m); } }         // quiet, balanced or fast, as it was left
static double secs(const unsigned char *p) { return (double)g32be(p) - 2208988800.0 + (double)g32be(p + 4) / 4294967296.0 + (g32be(p) < 2208988800u ? 4294967296.0 : 0); }
static double real(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static int ask(const char *host, double *off) {       // the quickest of four answers is the most honest one
    struct addrinfo h = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM }, *a; if (getaddrinfo(host, "123", &h, &a)) return 0;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), got = 0; double best = 9; struct timeval w = { 2, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &w, sizeof w);
    for (int i = 0; i < 4 && !connect(s, a->ai_addr, a->ai_addrlen); i++) {
        unsigned char q[48] = { 0x23 }, r[68]; if (getrandom(q + 40, 8, 0) != 8) break;                       // what we'd put here is our own clock, and that's nobody's business
        double t1 = real(); if (send(s, q, 48, 0) != 48) break; int n; do n = (int)recv(s, r, sizeof r, 0); while (n >= 48 && memcmp(r + 24, q + 40, 8)); double t4 = real(); if (n < 48) break;
        if ((r[0] & 7) != 4 || r[0] >> 6 == 3 || !r[1] || r[1] > 15 || !g32be(r + 40)) continue;
        double t2 = secs(r + 32), t3 = secs(r + 40), d = t4 - t1 - (t3 - t2); if (d < best) { best = d; *off = (t2 - t1 + t3 - t4) / 2; got = 1; } usleep(200000);
    }
    close(s); freeaddrinfo(a); return got;
}
static void clockwork(void) {
    if (fork()) return;
    clean(); quiet("clock"); for (int wait = 4;; sleep((unsigned)wait)) {
        char b[64]; double o; if ((slurp("/etc/thunder/clock", b, 64) > 0 && !strncmp(b, "manual", 6)) || !access("/etc/thunder/opsec", F_OK)) { wait = 60; continue; }
        if (!ask("time.cloudflare.com", &o) && !ask("pool.ntp.org", &o)) { wait = wait < 300 ? wait * 2 : 600; continue; }
        if (o > .1 || o < -.1) { double t = real() + o; struct timespec n = { (time_t)t, (long)((t - (double)(time_t)t) * 1e9) }; if (clock_settime(CLOCK_REALTIME, &n)) perror("clock"); else printf("it was off by %.3f s\n", -o); }
        else for (int k = 0; k < 200 && (o > .002 || o < -.002); k++) { double d = o > .0005 ? .0005 : o < -.0005 ? -.0005 : o, t = real() + d; struct timespec n = { (time_t)t, (long)((t - (double)(time_t)t) * 1e9) }; clock_settime(CLOCK_REALTIME, &n); o -= d; sleep(1); }      // a little at a time, nobody notices
        fflush(stdout); wait = 3600;
    }
}

// ---- the person at the keyboard
static pid_t ses, sh; static time_t sesat; static int sesfail, fell; static char who[64]; static int greet;      // fell: the last session didn't end, it fell over
static int usb; static const char *nokeep;        // the USB edition: this stick is somebody's computer. Or why it can't be
static int become(struct passwd *p) { char d[64]; snprintf(d, 64, "/run/user/%d", p->pw_uid); mkdir("/run/user", 0755); mkdir(d, 0700); (void)!chown(d, p->pw_uid, p->pw_gid); if (initgroups(p->pw_name, p->pw_gid) || setgid(p->pw_gid) || setuid(p->pw_uid)) return -1; clearenv(); setenv("HOME", p->pw_dir, 1); setenv("USER", p->pw_name, 1); setenv("LOGNAME", p->pw_name, 1); setenv("SHELL", p->pw_shell, 1); setenv("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/local/games:/usr/games:/usr/local/sbin:/usr/sbin:/sbin", 1); setenv("XDG_RUNTIME_DIR", d, 1); setenv("LANG", "C.UTF-8", 1); setenv("XDG_SESSION_TYPE", "wayland", 1); setenv("XDG_SEAT", "seat0", 1); return chdir(p->pw_dir) ? chdir("/") : 0; }
static int rp = -1; static char pass[256];
// The saved sign-ins open with the same password. It gets three seconds, a session shouldn't wait for that.
static void secrets(void) {
    int pp[2]; if (!pass[0] || access("/usr/bin/thunder-secrets", X_OK) || pipe(pp)) return;
    signal(SIGPIPE, SIG_IGN); pid_t p = fork(); if (!p) { dup2(pp[0], 0); close(pp[0]); close(pp[1]); signal(SIGPIPE, SIG_DFL); execl("/usr/bin/thunder-secrets", "thunder-secrets", "open", (char *)0); _exit(127); }
    close(pp[0]); (void)!write(pp[1], pass, strlen(pass) + 1); close(pp[1]); explicit_bzero(pass, sizeof pass); for (int i = 0; i < 60 && waitpid(p, 0, WNOHANG) == 0; i++) usleep(50000);
    signal(SIGPIPE, SIG_DFL);
}
static int person(struct passwd *p) { return p->pw_uid >= 1000 && p->pw_uid < 60000; }
// Who comes in without a password. The sign-in screen can't look that up itself.
static void open_doors(char *o, int n) { *o = 0; setpwent(); for (struct passwd *p; (p = getpwent());) { struct spwd *s = person(p) ? getspnam(p->pw_name) : 0; int k = strlen(o); if (s && !s->sp_pwdp[0]) snprintf(o + k, n - k, "%s%s", k ? " " : "", p->pw_name); } endpwent(); }
static void session(void) {
    static char was[64]; char u[64] = "", a[64] = "", all[256]; greet = 0; sesat = ticks();
    // Signing in by itself is for switching the PC on, and for when the desktop fell over. Who signs out wants to be out, except on a live stick, where there's nobody else.
    if (slurp("/etc/thunder/autologin", a, 64) <= 0) a[0] = 0;
    if (who[0]) strcpy(u, who); else if (a[0] && (!was[0] || (fell && !strcmp(was, a)) || (opt("live") && !usb))) strcpy(u, a); else { greet = 1; strcpy(u, "greeter"); }
    strcpy(was, u); if (greet) open_doors(all, sizeof all);
    struct passwd *p = getpwnam(u); if (!p) { say("[init] no such user: %s", u); return; }
    int pp[2] = { -1, -1 }; if (greet && pipe2(pp, O_CLOEXEC)) return;
    ses = fork();
    if (!ses) { clean(); quiet("session"); if (greet) dup2(pp[1], 9); if (become(p)) _exit(1); if (greet) setenv("OPEN", all, 1); else secrets(); const char *x = greet ? "/usr/lib/thunder/greeter" : "/usr/lib/thunder/session"; execl(x, x, (char *)0); _exit(127); }
    if (!greet) explicit_bzero(pass, sizeof pass);
    if (rp >= 0) close(rp);
    rp = -1;
    if (greet) { close(pp[1]); rp = pp[0]; fcntl(rp, F_SETFL, O_NONBLOCK); } say("[init] session for %s", u);
}
// The greeter sends "name\0password\0"; it never sees whether that was right, it just gets replaced or restarted.
static void try_login(void) {
    char b[512] = ""; int n = read(rp, b, sizeof b - 1); if (n <= 0) return; char *pw = memchr(b, 0, n); if (!pw) return;
    pw++; struct spwd *s = getspnam(b); struct passwd *p = getpwnam(b); int ok = 0; if (s && p && person(p)) { char *h = s->sp_pwdp[0] ? crypt(pw, s->sp_pwdp) : 0; ok = s->sp_pwdp[0] ? h && !strcmp(h, s->sp_pwdp) : !*pw; } if (ok) snprintf(pass, sizeof pass, "%s", pw); explicit_bzero(pw, sizeof b - (pw - b));
    if (ok) { snprintf(who, 64, "%s", b); if (ses > 0) kill(-ses, SIGTERM); } else { int f = open("/run/thunder/badlogin", O_CREAT | O_WRONLY | O_TRUNC, 0644); if (f >= 0) { (void)!write(f, "1", 1); close(f); } }
    explicit_bzero(b, sizeof b);
}
static void shell(void) { const char *t = opt("shell"); if (!t) return; char d[64]; snprintf(d, 64, "/dev/%s", *t ? t : "ttyS0"); sh = fork(); if (!sh) { clean(); int f = open(d, O_RDWR); ioctl(f, TIOCSCTTY, 1); for (int i = 0; i < 3; i++) dup2(f, i); setenv("HOME", "/root", 1); setenv("TERM", "linux", 1); setenv("USER", "root", 1); (void)!chdir("/root"); execl("/bin/bash", "-bash", "-i", (char *)0); _exit(1); } }

// ---- sticks: anything new under usb* gets mounted in /media, named after its label
static struct { char dev[24], at[80]; pid_t fsck; } med[16];
static long num(const char *p) { char b[32]; return slurp(p, b, 32) > 0 ? atol(b) : 0; }
// exFAT keeps its label in the root folder, in UTF-16
static void exname(int f, unsigned char *s, char *o) {
    unsigned heap, root; memcpy(&heap, s + 88, 4); memcpy(&root, s + 96, 4); unsigned char e[4096]; int k = 0; if (s[108] < 9 || s[108] > 12 || s[109] > 16 || root < 2) return;
    int n = pread(f, e, sizeof e, ((off_t)heap + ((off_t)(root - 2) << s[109])) << s[108]);
    for (int i = 0; i + 32 <= n && e[i]; i += 32) if (e[i] == 0x83) for (int j = 0; j < e[i + 1] && j < 11 && k < 20; j++) {
        unsigned c = e[i + 2 + j * 2] | e[i + 3 + j * 2] << 8;
        if (c < 0x80) o[k++] = c; else if (c < 0x800) { o[k++] = 0xC0 | c >> 6; o[k++] = 0x80 | (c & 63); } else { o[k++] = 0xE0 | c >> 12; o[k++] = 0x80 | (c >> 6 & 63); o[k++] = 0x80 | (c & 63); }
    }
    o[k] = 0;
}
static void tryon(const char *dev, int looked) {
    char d[96], p[64], bk[32] = "", lb[24] = ""; unsigned char s[1536] = { 0 }; int k = -1, own = slurp("/sys/block/live0/backing", bk, 32) > 0 && !strncmp(bk, dev, 4);
    snprintf(d, 96, "/sys/class/block/%s/hidden", dev); if (num(d)) return;          // Tails, boot partitions and the like asked to be left alone
    for (int i = 0; i < 16; i++) { if (!strcmp(med[i].dev, dev)) { if (!looked) return; k = i; break; } if (!med[i].dev[0]) k = i; } if (k < 0) return;
    snprintf(d, 48, "/dev/%s", dev); int f = open(d, O_RDONLY | O_CLOEXEC); med[k].dev[0] = 0; if (f < 0) return; int n = pread(f, s, sizeof s, 0); if (n == 1536 && !memcmp(s + 3, "EXFAT", 5)) exname(f, s, lb); close(f); if (n < 1536) return;
    const char *ty = !memcmp(s + 3, "EXFAT", 5) ? "exfat" : !memcmp(s + 82, "FAT32", 5) || !memcmp(s + 54, "FAT", 3) ? "vfat" : s[1080] == 0x53 && s[1081] == 0xEF ? "ext2" : 0; if (!ty || (own && ty[0] != 'v')) return;
    if (ty[1] == 'x' && ty[2] == 't' && !looked) { snprintf(med[k].dev, 24, "%s", dev); med[k].at[0] = 0; med[k].fsck = fork(); if (!med[k].fsck) { clean(); quiet("fsck"); execl("/sbin/e2fsck", "e2fsck", "-p", d, (char *)0); _exit(8); } return; }      // a minute if it was pulled out, nothing otherwise
    if (ty[0] == 'v') memcpy(lb, s + (s[82] == 'F' ? 71 : 43), 11); else if (ty[1] == 'x' && ty[2] == 't') memcpy(lb, s + 1144, 16);
    for (int i = strlen(lb); i-- && lb[i] == ' ';) lb[i] = 0; for (char *q = lb; *q; q++) if (*q == '/' || (unsigned char)*q < 32) *q = '_'; if (own && strcmp(lb, "THUNDEROS")) return; if (!lb[0] || lb[0] == '.' || !strcmp(lb, "NO NAME")) strcpy(lb, "USB stick");
    mkdir("/media", 0755); snprintf(p, 64, "/media/%s", lb); for (int i = 2; mkdir(p, 0755) && i < 9; i++) { if (errno == EEXIST && !rmdir(p)) { i--; continue; } snprintf(p, 64, "/media/%s %d", lb, i); }
    if (mount(d, p, ty, MS_NOSUID, "uid=1000,gid=46,umask=002")) { say("[init] %s won't mount: %s", dev, strerror(errno)); rmdir(p); return; }
    snprintf(med[k].dev, 24, "%s", dev); snprintf(med[k].at, 80, "%s", p); say("[init] %s is at %s", dev, p);
    if (!strcmp(p, "/media/THUNDEROS") && !fork()) { clean(); quiet("stick"); execl("/bin/sh", "sh", "-c", "cd /var/log/thunder 2>/dev/null && for f in crash*; do [ ! -e \"$f\" ] || [ -e \"/media/THUNDEROS/Reports/$f\" ] || { mkdir -p /media/THUNDEROS/Reports; cp \"$f\" /media/THUNDEROS/Reports/; sync; }; done", (char *)0); _exit(1); }
}
// A stick with our ISO on it has lots of room left. That becomes a drive called THUNDEROS, for anybody's files, which any computer can open.
// Put a newer thunderos.iso on it and the stick starts that one next time. It begins at 2 GB, so writing a new ISO over the old one leaves it be.
static void p16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void p32(unsigned char *p, unsigned v) { p16(p, v); p16(p + 2, v >> 16); }
static unsigned g32(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24; }
static int put(int f, off_t sec, const void *b, int n) { return pwrite(f, b, n, sec * 512) == n ? 0 : -1; }
static int format(int f, unsigned at, unsigned n) {                  // FAT32, 32 KB clusters unless it's tiny, files start on a whole megabyte
    static unsigned char z[1 << 20]; unsigned sc = n < 8u << 20 ? 8 : n < 32u << 20 ? 16 : 64, fz = (n / sc + 2) / 128 + 8, data = (at + 32 + 2 * fz + 2047) / 2048 * 2048, res = data - at - 2 * fz, ncl = (n - (data - at)) / sc; if (ncl < 65525) return -1;
    for (unsigned o = at; o < data + sc; o += 2048) if (put(f, o, z, (data + sc - o < 2048 ? data + sc - o : 2048) * 512)) return -1;
    unsigned char b[512] = { 0xEB, 0x58, 0x90 }, i[512] = "RRaA", t[512] = { 0 }, l[512] = "THUNDEROS  \x08"; memcpy(b + 3, "MSWIN4.1", 8); p16(b + 11, 512); b[13] = (unsigned char)sc; p16(b + 14, res); b[16] = 2; b[21] = 0xF8; p16(b + 24, 63); p16(b + 26, 255); p32(b + 28, at); p32(b + 32, n); p32(b + 36, fz); p32(b + 44, 2); p16(b + 48, 1); p16(b + 50, 6);
    b[64] = 0x80; b[66] = 0x29; p32(b + 67, (unsigned)time(0)); memcpy(b + 71, "THUNDEROS  FAT32   ", 19); p16(b + 510, 0xAA55); memcpy(i + 484, "rrAa", 4); p32(i + 488, ncl - 1); p32(i + 492, 3); p16(i + 510, 0xAA55); p32(t, 0x0FFFFFF8); p32(t + 4, 0x0FFFFFFF); p32(t + 8, 0x0FFFFFFF);
    return put(f, at + res, t, 512) || put(f, at + res + fz, t, 512) || put(f, data, l, 512) || put(f, at + 6, b, 512) || put(f, at + 7, i, 512) || put(f, at + 1, i, 512) || put(f, at, b, 512) || fsync(f);
}
static void spare(void) {
    char bk[32], d[48]; if (!opt("live") || slurp("/sys/block/live0/backing", bk, 32) <= 0 || strncmp(bk, "usb", 3) || strcmp(bk + 4, "p1")) return;
    if (usb || nokeep) return; pid_t p = fork(); if (p) return;
    clean(); quiet("stick"); (void)!nice(10); bk[4] = 0; snprintf(d, 48, "/dev/%s", bk); int f = open(d, O_RDWR | O_CLOEXEC); unsigned char m[1024], v[512]; const unsigned at = 4u << 20; if (f < 0 || pread(f, m, 1024, 0) != 1024) _exit(0);
    for (int i = 478; i < 510; i++) if (m[i]) _exit(0);              // only our own table, with nothing else in it
    if (g32(m + 440) != 0x54484E44 || m[510] != 0x55 || !memcmp(m + 512, "EFI PART", 8) || g32(m + 454 + 16) + g32(m + 458 + 16) > at || g32(m + 454) + g32(m + 458) > at) _exit(0);
    snprintf(d, 48, "/sys/class/block/%s/size", bk); long all = num(d), n = (all - at) / 2048 * 2048; if (n > 0xFFFFF000L - at) n = 0xFFFFF000L - at; if (n < 2 << 20) _exit(0);
    if (pread(f, v, 512, (off_t)at * 512) == 512 && !memcmp(v + 71, "THUNDEROS  FAT32", 16) && g32(v + 28) == at && g32(v + 32) <= n) { n = g32(v + 32); puts("the drive from last time is still there"); }
    else if (format(f, at, (unsigned)n)) { perror("format"); _exit(1); }
    unsigned char *e = m + 478; e[1] = e[5] = 0xFE; e[2] = e[3] = e[6] = e[7] = 0xFF; e[4] = 0x0C; p32(e + 8, at); p32(e + 12, (unsigned)n); if (put(f, 0, m, 512) || fsync(f)) { perror("table"); _exit(1); }
    ioctl(f, 0x1269, 0); printf("THUNDEROS, %ld MB\n", n >> 11); fflush(stdout); _exit(0);
}

// ---- The USB edition: this stick is somebody's computer. The packed system on it stays the way it came, and whatever changes goes into a log on the rest of
// the stick (kernel/keep.c). The very first start sets that up and then moves in. So does the first one after somebody put a newer system on the stick.
static const char *const KEEP = "/sys/kernel/thunder/keep";
static int kept(const char *k, char *o, int n) {
    char b[400]; int l = strlen(k), f = open(KEEP, O_RDONLY | O_CLOEXEC), r = f < 0 ? -1 : (int)read(f, b, 399); if (f >= 0) close(f);
    *o = 0; if (r <= 0) return -1;
    b[r] = 0; for (char *p = b; p; p = strchr(p, '\n'), p = p ? p + 1 : 0) if (!strncmp(p, k, l) && p[l] == '=') { snprintf(o, n, "%.*s", (int)strcspn(p + l + 1, "\n"), p + l + 1); return 0; }
    return -1;
}
static int job(char *const *a) { pid_t p = fork(); if (!p) { clean(); quiet("keep"); execv(a[0], a); _exit(127); } int st = 0; while (waitpid(p, &st, 0) < 0 && errno == EINTR) ; int r = WIFEXITED(st) ? WEXITSTATUS(st) : 128; if (r) say("[keep] %s said %d", a[0], r); return r; }
#define JOB(...) job((char *[]){ __VA_ARGS__, 0 })
static void busy(const char *t) { tell("/sys/kernel/thunder/splash", t); }
static void row(unsigned char *e, int kind, unsigned at, unsigned n) { e[0] = 0; e[1] = e[5] = 0xFE; e[2] = e[3] = e[6] = e[7] = 0xFF; e[4] = kind; p32(e + 8, at); p32(e + 12, n); }
static int table(int f, unsigned char *m) { if (put(f, 0, m, 512) || fsync(f)) return -1; ioctl(f, 0x1269, 0); return 0; }
static int used(const char *bk) {          // anything on there that somebody would miss?
    static const char *ours[] = { "Reports", "System Volume Information", "$RECYCLE.BIN" }; char p[40]; int n = 0; snprintf(p, 40, "/dev/%sp3", bk); if (mount(p, "/mnt", "vfat", MS_RDONLY, "")) return 1;
    DIR *d = opendir("/mnt"); if (!d) n = 1; for (struct dirent *e; d && (e = readdir(d));) { int o = e->d_name[0] == '.' || !strncasecmp(e->d_name, "thunderos", 9); for (int i = 0; i < 3; i++) o |= !strcasecmp(e->d_name, ours[i]); n += !o; }
    if (d) closedir(d); umount("/mnt"); return n;
}
// Our ISO has the first 2 GB of the stick. Then comes the drive for anybody's files, and then everything ThunderOS remembers.
static const char *layout(char *part, int *old) {
    char bk[32], d[80]; if (slurp("/sys/block/live0/backing", bk, 32) <= 0 || strncmp(bk, "usb", 3)) return "other";
    bk[4] = 0; snprintf(d, 80, "/dev/%s", bk); int f = open(d, O_RDWR | O_CLOEXEC); unsigned char m[1024], v[512]; const unsigned at = 4u << 20; if (f < 0 || pread(f, m, 1024, 0) != 1024) { if (f >= 0) close(f); return "other"; }
    const char *no = "other"; unsigned char *e3 = m + 478, *e4 = m + 494; snprintf(d, 80, "/sys/class/block/%s/size", bk); long all = num(d); if (all > 0xFFFFE000L) all = 0xFFFFE000L;
    long n = (all - at) / 8192 * 8192, drive = n / 8 / 8192 * 8192, log, have = 0; if (drive < 1 << 20) drive = 1 << 20; if (drive > 16 << 20) drive = 16 << 20;
    if (g32(m + 440) != 0x54484E44 || m[510] != 0x55 || !memcmp(m + 512, "EFI PART", 8) || g32(m + 454 + 16) + g32(m + 458 + 16) > at || g32(m + 454) + g32(m + 458) > at) goto out;        // somebody else's idea of a stick
    no = "small"; if (n - drive < 2 << 20) goto out;
    log = at + drive; if (e4[4] && g32(e4 + 8) >= at) log = g32(e4 + 8);
    no = "broken"; if (pread(f, v, 512, (off_t)log * 512) != 512) goto out;
    *old = !memcmp(v, "THUNKEEP", 8); if (e4[4] && e4[4] != 0xDA) { no = "other"; goto out; }
    if (pread(f, v, 512, (off_t)at * 512) == 512 && !memcmp(v + 71, "THUNDEROS  FAT32", 16) && g32(v + 28) == at) have = g32(v + 32);
    if (have > log - at && !*old) {                                  // the other edition gave all of it to that drive, and maybe somebody's files are on it
        static const char *q[] = { "/usr/lib/thunder/rescue", "ask", "ThunderOS would like to remember things on this stick.", "It needs most of the drive called THUNDEROS for that, and the files on it would be gone.", "Delete those files, and use the room", "Leave them there, and remember nothing", 0 };
        row(e3, 0x0C, at, (unsigned)have); no = "said"; if (table(f, m) || (used(bk) && job((char *const *)q) != 10)) goto out;
        have = 0; e3[4] = 0; if (table(f, m)) goto out;
    }
    no = "broken"; if (have <= 0 || have > log - at) { if (format(f, at, (unsigned)drive)) goto out; have = drive; }
    row(e3, 0x0C, at, (unsigned)have); if (!e4[4] || g32(e4 + 8) != log) row(e4, 0xDA, (unsigned)log, (unsigned)(all / 8192 * 8192 - log));
    if (table(f, m)) goto out;
    snprintf(part, 24, "%sp4", bk); snprintf(d, 80, "/sys/class/block/%s/size", part); if (num(d) > 0) no = 0;
out: close(f); return no;
}
static int moved(const char *a) { struct stat r, h; return !stat("/", &r) && !stat(a, &h) && r.st_dev != h.st_dev; }
static void movein(void) {
    char st[16], b[64], part[24]; int old = 0, ok; if (!opt("keep") || !opt("live") || kept("state", st, 16) || !strcmp(st, "off")) return;
    if (!strcmp(st, "broken")) { nokeep = "broken"; return; }
    if (slurp("/sys/kernel/thunder/root", b, 64) > 0 && !strncmp(b, "keep0", 5)) { usb = 1; return; }          // the way it usually goes
    if (opt("rescue")) return;
    if (strcmp(st, "on")) {
        busy("Setting up your stick"); if ((nokeep = layout(part, &old))) return;
        snprintf(b, 64, "%s %s", old ? "open" : "make", part); tell(KEEP, b); if (kept("state", st, 16) || strcmp(st, "on")) { nokeep = "broken"; return; }
    }
    kept("ok", b, 64); ok = atoi(b); nokeep = "broken"; busy(ok & 2 ? "Moving into the new version" : "Setting up your stick");
    if (!(ok & 1) && JOB("/sbin/resize2fs", "-f", "/dev/keep0")) return;
    if (!(ok & 2) && JOB("/sbin/mke2fs", "-q", "-F", "-E", "nodiscard", "-t", "ext3", "-b", "4096", "-i", "32768", "-m", "0", "-O", "^resize_inode,^dir_index", "-L", "home", "/dev/keep1")) return;
    mkdir("/new", 0755); if (mount("/dev/keep0", "/new", "ext2", 0, "")) { say("[keep] the system won't mount: %s", strerror(errno)); return; }
    if (mount("/dev/keep1", "/new/mnt", "ext2", MS_NODEV | MS_NOSUID, "")) { say("[keep] home won't mount: %s", strerror(errno)); return; }
    if (!(ok & 2)) { if (JOB("/bin/cp", "-a", "/new/home/.", "/new/mnt/")) return; }
    if (umount("/new/mnt") || mount("/dev/keep1", "/new/home", "ext2", MS_NODEV | MS_NOSUID, "")) { say("[keep] home won't move: %s", strerror(errno)); return; }
    if (ok & 2) {
        JOB("/usr/sbin/chroot", "/new", "/usr/lib/thunder/keep", "restore"); char l[400] = "", t[500]; int f = open("/new/var/lib/thunder/missing", O_RDONLY | O_CLOEXEC), r = f < 0 ? 0 : (int)read(f, l, 200); if (f >= 0) close(f);
        for (int i = 0; i < r; i++) if (l[i] == '\n') l[i] = i + 1 < r ? ' ' : 0;
        snprintf(t, 500, r > 0 ? "Your files and settings are where they were. These have to be installed again: %s" : "Your files and settings are where they were.", l); news("stick", "This stick has a new ThunderOS", t);
    }
    sync(); tell(KEEP, "ready"); kept("ok", b, 64); if (atoi(b) != 3) return;
    static const char *mv[] = { "/dev", "/proc", "/sys", "/tmp", "/run" }; for (unsigned i = 0; i < sizeof mv / sizeof *mv; i++) { snprintf(b, 64, "/new%s", mv[i]); mkdir(b, 0755); if (mount(mv[i], b, 0, MS_MOVE, 0)) say("[keep] %s stays behind: %s", mv[i], strerror(errno)); }
    if (chdir("/new") || syscall(SYS_pivot_root, ".", "mnt") || chdir("/")) { say("[keep] can't move: %s", strerror(errno)); return; }
    umount2("/mnt", MNT_DETACH); say("[init] moved in"); execl("/sbin/thunder-init", "/sbin/thunder-init", (char *)0); say("[keep] nobody there: %s", strerror(errno));
}
static void athome(void) {                 // the other half of it: what's yours is a disk of its own, so a new system can come and go
    struct statvfs v; if (!usb) return;
    if (!moved("/home")) {
        int bad = mount("/dev/keep1", "/home", "ext2", MS_NODEV | MS_NOSUID, ""); if (!bad && !statvfs("/home", &v) && v.f_flag & ST_RDONLY) { umount("/home"); bad = 1; }
        if (bad) { busy("Checking your files"); int r = fsck("/dev/keep1", "-p", "Checking your files"); if (r & ~3) r = fsck("/dev/keep1", "-y", "Repairing your files"); say("[keep] looked at home: %d", r); if (mount("/dev/keep1", "/home", "ext2", MS_NODEV | MS_NOSUID, "force") || r & ~3) news("home", "Something is wrong with your files", "ThunderOS couldn't repair all of it. Copy what matters somewhere safe soon."); }
    }
    if (!moved("/home")) return;
    // Apps are big, and nobody wants to get them all again because the system is a new one.
    static const char *big[][2] = { { "/var/lib/flatpak", "/home/.thunder/flatpak" }, { "/opt/thunder", "/home/.thunder/apps" } }; mkdir("/home/.thunder", 0755);
    for (int i = 0; i < 2; i++) { const char *a = big[i][0], *b = big[i][1]; char t[60]; if (moved(a)) continue; mkdir(a, 0755); snprintf(t, 60, "%s.new", b); if (access(b, F_OK) && (JOB("/bin/rm", "-rf", t) || JOB("/bin/cp", "-a", a, t) || rename(t, b))) continue; if (mount(b, a, 0, MS_BIND, 0)) say("[keep] %s: %s", a, strerror(errno)); }
    // What browsers put aside to be quicker isn't worth wearing the stick out for. With enough memory it stays in there.
    long mem = sysconf(_SC_PHYS_PAGES) / 256; DIR *d = mem < 2800 ? 0 : opendir("/home"); if (!d) return;
    for (struct dirent *e; (e = readdir(d));) { char p[300], o[60]; struct stat s; if (e->d_name[0] == '.') continue; snprintf(p, 300, "/home/%.200s", e->d_name); if (lstat(p, &s) || !S_ISDIR(s.st_mode) || s.st_uid < 1000) continue;
        strcat(p, "/.cache"); if (!mkdir(p, 0700)) (void)!lchown(p, s.st_uid, s.st_gid); strcat(p, "/mozilla"); struct stat c, h; if (lstat(p, &c) ? mkdir(p, 0700) : !S_ISDIR(c.st_mode)) continue; if (!stat(p, &c) && !stat("/home", &h) && c.st_dev != h.st_dev) continue;
        snprintf(o, 60, "mode=0700,uid=%u,gid=%u", s.st_uid, s.st_gid); if (mount("tmpfs", p, "tmpfs", MS_NOSUID | MS_NODEV, o)) say("[keep] %s: %s", p, strerror(errno)); }
    closedir(d);
}
// The settings get copied to where the files are when it switches off, and now and then before that: some people just pull the stick.
static void keeping(void) { if (!usb || !moved("/home")) return; pid_t p = fork(); if (p) return; clean(); quiet("keep"); (void)!nice(15); for (unsigned s = 90;; s = 3 * 3600) { sleep(s); JOB("/usr/lib/thunder/keep", "save"); } }
static void sorry(void) {
    if (!nokeep || !strcmp(nokeep, "said")) return;
    if (!strcmp(nokeep, "broken")) news("stick", "Nothing is kept this time", "What this stick remembers can't be read. Your files may still be on it, so nothing was changed.");
    else news("stick", "Nothing is kept on this stick", !strcmp(nokeep, "small") ? "It's too small for that. What you do is gone after a restart." : "It's laid out in a way ThunderOS doesn't know. What you do is gone after a restart.");
}
static void sticks(void) {
    for (int i = 0; i < 16; i++) if (med[i].dev[0]) { char p[96]; snprintf(p, 96, "/sys/class/block/%s/size", med[i].dev); if (!num(p)) { if (med[i].at[0]) { umount2(med[i].at, MNT_DETACH); rmdir(med[i].at); } med[i].dev[0] = 0; med[i].fsck = 0; } }
    for (char c = '0'; c < '8'; c++) { char p[96], d[24]; int any = 0; snprintf(p, 96, "/sys/class/block/usb%c/size", c); if (!num(p)) continue; for (int k = 1; k < 9; k++) { snprintf(d, 24, "usb%cp%d", c, k); snprintf(p, 96, "/sys/class/block/%s/size", d); if (num(p)) { any = 1; tryon(d, 0); } } if (!any) { snprintf(d, 24, "usb%c", c); tryon(d, 0); } }
}

static void onsig(int s) { stop = s; }
static void nop(int s) { (void)s; }
static void nap(int ms) { struct timespec t = { ms / 1000, ms % 1000 * 1000000L }; nanosleep(&t, 0); }     // a dying child cuts it short, on purpose
static void rest(int s) { for (time_t t = ticks() + s; ticks() < t && !stop;) nap(200); }
static void down(int how) {
    say("[init] going down"); kill(-1, SIGTERM); kill(-1, SIGCONT);
    for (int i = 0; i < 40; i++) { int left = 0, r; while ((r = waitpid(-1, 0, WNOHANG)) > 0) ; left = r == 0; if (!left) break; nap(50); }
    kill(-1, SIGKILL); nap(50); while (waitpid(-1, 0, WNOHANG) > 0) ;
    if (usb && moved("/home")) JOB("/usr/lib/thunder/keep", "save");
    sync(); reboot(how == SIGUSR2 ? RB_POWER_OFF : RB_AUTOBOOT); for (;;) pause();
}
static void md(const char *p, int m) { mkdir(p, m); chmod(p, m); }

int main(int c, char **v) {
    const char *n = strrchr(v[0], '/'); n = n ? n + 1 : v[0]; (void)c;
    // The same file is poweroff and reboot. It's setuid root, so anyone sitting at the machine may use it.
    if (getpid() != 1) { int s = strstr(n, "reboot") ? SIGTERM : strstr(n, "poweroff") || strstr(n, "halt") || strstr(n, "shutdown") ? SIGUSR2 : 0; if (!s) return 1; if (kill(1, s)) { perror(n); return 1; } return 0; }
    slurp("/proc/cmdline", cmd, sizeof cmd); umask(022); setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
    struct sigaction a = { .sa_handler = onsig }; sigaction(SIGTERM, &a, 0); sigaction(SIGUSR2, &a, 0); sigaction(SIGINT, &a, 0); a.sa_handler = nop; sigaction(SIGCHLD, &a, 0);
    md("/run/log", 0755); md("/run/dbus", 0755); md("/run/lock", 01777); md("/run/thunder", 0755); md("/run/sshd", 0755); md("/tmp/.X11-unix", 01777); md("/tmp/.ICE-unix", 01777); logfd = open("/run/log/init.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    movein(); if (usb && opt("rescue")) athome();
    if (opt("rescue") && mkdir("/run/thunder/rescued", 0700) == 0) rescue();         // once is enough, even when an update makes us start over
    board(); speed(); checkup(); athome(); crashed(); sorry();
    mkdir("/etc/thunder", 0755); if (usb) { int f = open("/etc/thunder/usb", O_WRONLY | O_CREAT, 0644); if (f >= 0) close(f); unlink("/etc/thunder/live"); } else if (opt("live")) { int f = open("/etc/thunder/live", O_WRONLY | O_CREAT, 0644); if (f >= 0) close(f); }
    char h[65]; if (slurp("/etc/hostname", h, 65) > 0) sethostname(h, strlen(h));
    if (slurp("/etc/machine-id", h, 40) < 32) { char id[40] = ""; slurp("/proc/sys/kernel/random/uuid", id, 40); int f = open("/etc/machine-id", O_WRONLY | O_CREAT | O_TRUNC, 0444), k = 0; for (char *q = id; *q; q++) if (*q != '-') id[k++] = *q; id[k++] = '\n'; if (f >= 0) { (void)!write(f, id, k); close(f); } }
    if (!access("/etc/thunder/boot", X_OK)) { pid_t p = fork(); if (!p) { clean(); quiet("boot"); execl("/bin/sh", "sh", "/etc/thunder/boot", (char *)0); _exit(1); } int st = 0; while (waitpid(p, &st, 0) < 0 && errno == EINTR) ; if (WIFEXITED(st) && WEXITSTATUS(st) == 3) execl("/usr/sbin/thunder-init", "thunder-init", (char *)0); }          // 3: an update just replaced this very file
    setenv("SEATD_VTBOUND", "0", 1);       // one screen, no virtual terminals
    doors(); shell(); for (unsigned i = 0; i < sizeof sv / sizeof *sv; i++) start(&sv[i]); spare(); keeping(); clockwork();
    int desk = !opt("nodesktop"); for (int i = 0; i < 100 && desk && access("/run/seatd.sock", F_OK); i++) nap(10);
    if (desk) session();
    for (;;) {
        if (stop) down(stop);
        pid_t p; int st;
        while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
            if (p == sh) shell();
            else if (p == ses) { say("[init] session ended (%x)", st); ses = 0; fell = st != 0; if (ticks() - sesat < 5) sesfail++; else sesfail = 0; if (!greet) who[0] = 0; if (sesfail >= 3) { say("[init] the desktop keeps dying; see /run/log/session.log"); rest(5); sesfail = 0; } if (desk && !stop) session(); }
            else for (int i = 0; i < 16; i++) if (med[i].dev[0] && med[i].fsck == p) { char d[24]; strcpy(d, med[i].dev); med[i].fsck = 0; tryon(d, 1); }
            for (unsigned i = 0; i < sizeof sv / sizeof *sv; i++) if (sv[i].pid == p) { say("[init] %s stopped (%x)", sv[i].name, st); sv[i].pid = 0; if (ticks() - sv[i].at < 3 && ++sv[i].fails > 4) continue; start(&sv[i]); }
        }
        if (rp >= 0) try_login();
        static time_t last, old; if (ticks() - last > 1) { last = ticks(); sticks(); watch(); full(); } if (ticks() - old > 60) { old = ticks(); stale(); }
        static int told; if (!told && opt("report") && ticks() > (access("/media/THUNDEROS", F_OK) ? 90 : 45)) { told = 1; if (!fork()) { clean(); quiet("report"); execl("/usr/lib/thunder/check", "check", "quiet", (char *)0); _exit(1); } }
        nap(ses ? rp >= 0 ? 100 : 1000 : 200);
    }
}
