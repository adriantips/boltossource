// For when it won't start the normal way. Everything else might be what's broken, so this draws for itself and needs nothing but the kernel.
// Init runs it before anything else, with the disk only open for reading. 0 means carry on starting, 1 start over, 2 switch off.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../kernel/letters.h"

// ---- a picture. The same dark and the same bolt as the start menu
enum { BACK = 0x15171C, ROW = 0x262A31, GREY = 0x9CA1AC, WHITE = 0xECEDEF, AMBER = 0xF2B63C };
static int card = -1, W, H, Z = 1, pitch; static uint32_t *px, fb;
static uint32_t mix(uint32_t a, uint32_t b, int k, int of) { uint32_t r = 0; for (int i = 0; i < 24; i += 8) { int x = a >> i & 255, y = b >> i & 255; r |= (uint32_t)(x + (y - x) * k / of) << i; } return r; }
static void box(int x, int y, int w, int h, uint32_t c) { if (x < 0) w += x, x = 0; if (y < 0) h += y, y = 0; if (x + w > W) w = W - x; if (y + h > H) h = H - y; for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) px[j * pitch + i] = c; }
static int wide(const char *s) { int w = 0; for (; *s; s++) if (*s >= 32 && *s < 127) w += let_w[*s - 32]; return w * Z; }
static void text(int x, int y, const char *s, uint32_t fg) {
    for (; *s; s++) {
        if (*s < 32 || *s > 126) continue;
        int c = *s - 32, cw = let_w[c], row = (cw + 1) / 2;
        for (int j = 0; j < LET_H * Z; j++) for (int i = 0; i < cw * Z; i++) { int X = x + i, Y = y + j; if (X < 0 || Y < 0 || X >= W || Y >= H) continue; unsigned char b = let_px[let_at[c] + j / Z * row + i / Z / 2]; int a = i / Z & 1 ? b & 15 : b >> 4; if (a) px[Y * pitch + X] = mix(px[Y * pitch + X], fg, a, 15); }
        x += cw * Z;
    }
}
static void bolt(int cy, int k) {
    static const signed char p[6][2] = { { 10, -46 }, { -32, 6 }, { -4, 6 }, { -12, 46 }, { 32, -10 }, { 3, -10 } };
    for (int y = -k; y < k; y++) for (int x = -k; x < k; x++) {
        int hit = 0; for (int s = 0; s < 16; s++) {
            int in = 0, X = (x * 8 + s % 4 * 2 + 1) * 100, Y = (y * 8 + s / 4 * 2 + 1) * 50;
            for (int i = 0, j = 5; i < 6; j = i++) if ((p[i][1] * k * 8 > Y) != (p[j][1] * k * 8 > Y) && X / 2 < (p[j][0] - p[i][0]) * ((Y - p[i][1] * k * 8) / (p[j][1] - p[i][1])) + p[i][0] * k * 8) in = !in;
            hit += in;
        }
        if (hit) px[(cy + y) * pitch + W / 2 + x] = mix(BACK, AMBER, hit, 16);
    }
}
static void flush(void) { struct { uint32_t fb, fl, co, n; uint64_t p; } d = { fb, 0, 0, 0, 0 }; ioctl(card, _IOWR('d', 0xB1, d), &d); }
static int screen(void) {
    struct { uint64_t p[4]; uint32_t n[4], lim[4]; } r; struct { uint64_t set; uint32_t n, crtc, fb, x, y, gamma, ok; char mode[68]; } c; struct { uint32_t h, w, bpp, fl, hd, pt; uint64_t sz; } b; struct { uint32_t h, p; uint64_t at; } m;
    struct { uint64_t en, mo, pr, pv; uint32_t cm, cp, ce, e, id, ty, ti, con, mw, mh, sub, pad; } k; static char modes[64][68]; uint32_t crtc = 0, conn = 0; uint32_t f[7];
    card = open("/dev/dri/card0", O_RDWR | O_CLOEXEC); if (card < 0) return 0;
    memset(&r, 0, sizeof r); r.p[1] = (uintptr_t)&crtc; r.p[2] = (uintptr_t)&conn; r.n[1] = r.n[2] = 1; if (ioctl(card, _IOWR('d', 0xA0, r), &r) || !crtc || !conn) return 0;
    memset(&k, 0, sizeof k); k.id = conn; k.mo = (uintptr_t)modes; k.cm = 64; if (ioctl(card, _IOWR('d', 0xA7, k), &k) || !k.cm) return 0;
    W = *(uint16_t *)(modes[0] + 4); H = *(uint16_t *)(modes[0] + 14); memset(&b, 0, sizeof b); b.w = (uint32_t)W; b.h = (uint32_t)H; b.bpp = 32; if (ioctl(card, _IOWR('d', 0xB2, b), &b)) return 0;
    m.h = b.hd; m.p = 0; if (ioctl(card, _IOWR('d', 0xB3, m), &m)) return 0;
    px = mmap(0, b.sz, PROT_READ | PROT_WRITE, MAP_SHARED, card, (off_t)m.at); if (px == MAP_FAILED) return 0;
    pitch = (int)b.pt / 4; memset(f, 0, sizeof f); f[1] = (uint32_t)W; f[2] = (uint32_t)H; f[3] = b.pt; f[4] = 32; f[5] = 24; f[6] = b.hd; if (ioctl(card, _IOC(_IOC_READ | _IOC_WRITE, 'd', 0xAE, 28), f)) return 0;
    fb = f[0]; box(0, 0, W, H, BACK); memset(&c, 0, sizeof c); c.set = (uintptr_t)&conn; c.n = 1; c.crtc = crtc; c.fb = fb; c.ok = 1; memcpy(c.mode, modes[0], 68); Z = H >= 1800 ? 2 : 1; return !ioctl(card, _IOWR('d', 0xA2, c), &c);
}

// ---- keys, from every keyboard there is, also the one plugged in a moment ago
struct heard { uint64_t when[2]; uint16_t type, code; int32_t down; }; enum { ESC = 1, TAB = 15, ENTER = 28, SPACE = 57, PADENTER = 96, UP = 103, DOWN = 108 };
static struct pollfd kb[32];
static void boards(void) { for (int i = 0; i < 32; i++) if (kb[i].fd <= 0) { char p[40]; snprintf(p, 40, "/dev/input/event%d", i); kb[i].fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC); kb[i].events = POLLIN; } }
static int key(int ms) {
    boards(); if (poll(kb, 32, ms) <= 0) return 0;
    for (int i = 0; i < 32; i++) { struct heard e; if (kb[i].fd <= 0) continue; ssize_t n; while ((n = read(kb[i].fd, &e, sizeof e)) == sizeof e) if (e.type == 1 && e.down) return e.code; if (n < 0 && errno == ENODEV) { close(kb[i].fd); kb[i].fd = 0; } }
    return 0;
}

// ---- one list, one line of text above it, and what just happened below
static void words(int *y, const char *s, uint32_t c) {               // wraps, and centres every line
    while (*s) { char l[200]; int n = 0, at = 0; while (s[n] && s[n] != '\n' && n < 199) { l[n] = s[n]; l[n + 1] = 0; if (wide(l) > W - 80 * Z) break; if (s[n] == ' ') at = n; n++; } if (s[n] && s[n] != '\n' && at) n = at; memcpy(l, s, (size_t)n); l[n] = 0; text((W - wide(l)) / 2, *y, l, c); *y += LET_H * Z + 4 * Z; s += n; while (*s == ' ' || *s == '\n') s++; }
}
static int choose(const char *head, const char *under, const char **name, int n, int at) {
    int was = -1, w = 420 * Z, h = 44 * Z, y0 = 0; for (int i = 0; i < n; i++) if (wide(name[i]) + 48 * Z > w) w = wide(name[i]) + 48 * Z;
    for (;;) {
        if (at != was) {
            box(0, 0, W, H, BACK); bolt(H / 7, H / 14); y0 = H / 4; words(&y0, head, WHITE); y0 += 12 * Z; if (h * n > H - y0 - 4 * LET_H * Z) h = (H - y0 - 4 * LET_H * Z) / n;
            for (int i = 0; i < n; i++) { if (i == at) box((W - w) / 2, y0 + i * h, w, h - 2 * Z, ROW); text((W - w) / 2 + 24 * Z, y0 + i * h + (h - 2 * Z - LET_H * Z) / 2, name[i], i == at ? WHITE : GREY); }
            int y = y0 + n * h + 18 * Z; if (under) words(&y, under, GREY); flush(); was = at;
        }
        switch (key(1000)) { case UP: at = (at + n - 1) % n; break; case DOWN: case TAB: at = (at + 1) % n; break; case ENTER: case PADENTER: case SPACE: return at; case ESC: return -1; }
    }
}
static void busy(const char *head, const char *line) { box(0, 0, W, H, BACK); bolt(H / 7, H / 14); int y = H / 4; words(&y, head, WHITE); y += 12 * Z; if (line) words(&y, line, GREY); flush(); }
static void tell(const char *head, const char *line) { const char *ok[] = { "Back" }; choose(head, line, ok, 1, 0); }

// ---- the jobs
static char dev[64]; static int usb;           // usb: 1 it's the USB edition, 2 it is, but what it remembers is damaged
static int slurp(const char *p, char *b, int n) { int f = open(p, O_RDONLY | O_CLOEXEC); if (f < 0) return -1; int r = (int)read(f, b, (size_t)n - 1); close(f); if (r < 0) return -1; b[r] = 0; b[strcspn(b, "\n")] = 0; return r; }
static int run(char *const *a, void (*line)(char *), int out) {      // out: which of its ends to listen to
    int pp[2]; if (pipe2(pp, O_CLOEXEC)) return 127;
    pid_t p = fork(); if (!p) { int z = open("/dev/null", O_RDWR); dup2(z, 0); dup2(z, 1); dup2(z, 2); dup2(pp[1], out); execv(a[0], a); _exit(127); }
    close(pp[1]); FILE *f = fdopen(pp[0], "r"); char l[400]; while (f && fgets(l, 400, f)) { l[strcspn(l, "\n")] = 0; if (line) line(l); }
    if (f) fclose(f);
    int st = 0; while (waitpid(p, &st, 0) < 0 && errno == EINTR) {} return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}
static int writing(int on) { return mount(dev, "/", "ext2", MS_REMOUNT | (on ? 0 : MS_RDONLY), "") == 0; }
static const char *hold = "It can't write to the disk. Check it first.";
static void percent(char *l) { static int was = -1; static const int at[] = { 0, 70, 90, 92, 95, 100 }; int pass; long k, n; if (sscanf(l, "%d %ld %ld", &pass, &k, &n) != 3 || pass < 1 || pass > 5 || n < 1) return; int pc = at[pass - 1] + (int)((at[pass] - at[pass - 1]) * k / n); if (pc == was) return; was = pc; char t[40]; snprintf(t, 40, "%d%%", pc); busy("Checking the disk", t); }
static void disk(void) {
    busy("Checking the disk", "0%"); writing(0); char *a[] = { "/sbin/e2fsck", "-f", "-y", "-C3", dev, 0 }; int r = run(a, percent, 3); if (r & ~3) r = run(a, percent, 3);
    if (usb == 1) { a[4] = "/dev/keep1"; if (!access("/var/lib/flatpak", F_OK)) umount("/var/lib/flatpak"); umount2("/home", MNT_DETACH); int q = run(a, percent, 3); if (q & ~3) q = run(a, percent, 3); mount("/dev/keep1", "/home", "ext2", MS_NODEV | MS_NOSUID, q & ~3 ? "force" : ""); r = (r | q) & ~3 ? 4 : r | q; }
    tell(r == 0 ? "The disk is fine." : r < 4 ? "The disk had a problem, and it's repaired." : "The disk has a problem that couldn't be repaired.", r == 0 ? 0 : r < 4 ? "Files that lost their name are in /lost+found." : "Copy your files somewhere safe before anything else. It may be wearing out.");
}
// On a stick the system can always start over, because it's still on there the way it came.
static int say(const char *f, const char *t) { int d = open(f, O_WRONLY | O_CLOEXEC); if (d < 0) return 0; int ok = write(d, t, strlen(t)) > 0; close(d); return ok; }
static int anew(void) {
    const char *q[] = { "Make it new", "Leave it" };
    if (usb == 1) { if (choose("Make ThunderOS new again?", "Your files, your password and your settings stay. Apps you added with apt have to be installed again.", q, 2, 0)) return 0; busy("One moment", 0); char *a[] = { "/usr/lib/thunder/keep", "save", 0 }; run(a, 0, 1); if (say("/sys/kernel/thunder/keep", "reset")) return 1; tell("That didn't work.", 0); return 0; }
    q[0] = "Start over"; if (choose("Start over on this stick?", "What it remembers can't be read any more. Starting over makes it work again, but everything that was kept on it is gone, files too.", q, 2, 1)) return 0;
    char b[40], p[60]; static char z[8192]; if (slurp("/sys/block/live0/backing", b, 40) <= 0 || strncmp(b, "usb", 3)) return 0;
    b[4] = 0; snprintf(p, 60, "/dev/%sp4", b); int f = open(p, O_RDWR | O_CLOEXEC); if (f < 0 || read(f, z, 8) != 8 || memcmp(z, "THUNKEEP", 8)) { tell("That didn't work.", 0); return 0; }
    memset(z, 0, 8); int ok = pwrite(f, z, sizeof z, 0) == sizeof z && !fsync(f); close(f); if (!ok) tell("That didn't work.", 0); return ok;
}
static char last[400]; static void keep(char *l) { char *p = strchr(l, ' '); snprintf(last, 400, "%s", p ? p + 1 : l); busy("One moment", last); }
static int before(void) {
    char v[40]; if (slurp("/var/lib/thunder/previous/version", v, 40) <= 0) { tell("There's no version to go back to.", "ThunderOS keeps the last one whenever it updates."); return 0; }
    char t[90]; snprintf(t, 90, "Go back to ThunderOS %s?", v); const char *q[] = { "Go back", "Leave it" }; if (choose(t, "Your files stay as they are.", q, 2, 0)) return 0;
    if (!writing(1)) { tell(hold, 0); return 0; } char *a[] = { "/usr/lib/thunder/update", "undo", 0 }; int r = run(a, keep, 1); writing(0); if (r) { tell("That didn't work.", last); return 0; } return 1;
}
static int people(struct passwd *p, int n) { int k = 0; setpwent(); for (struct passwd *w; k < n && (w = getpwent());) if (w->pw_uid >= 1000 && w->pw_uid < 60000) { p[k] = *w; p[k].pw_name = strdup(w->pw_name); p[k].pw_dir = strdup(w->pw_dir); p[k++].pw_gecos = strdup(w->pw_gecos); } endpwent(); return k; }
static int someone(const char *head, struct passwd *p, int n, int all) { const char *nm[17]; if (n < 2) return n - 1; for (int i = 0; i < n; i++) nm[i] = p[i].pw_gecos[0] && p[i].pw_gecos[0] != ',' ? strndup(p[i].pw_gecos, strcspn(p[i].pw_gecos, ",")) : p[i].pw_name; nm[n] = "Everybody"; return choose(head, 0, nm, n + all, 0); }
static int aside(struct passwd *p) {        // nothing gets thrown away
    static const char *const what[] = { "thunder", "labwc", "gtk-3.0", "gtk-4.0", "dconf", "autostart", "Thunar", "xfce4", "fcitx5", "fontconfig", "foot", "mimeapps.list", "user-dirs.dirs", "user-dirs.locale" }; char to[300], a[400], b[600]; time_t t = time(0); struct tm *m = localtime(&t); int any = 0;
    snprintf(to, 300, "%s/.config/before-rescue-%04d-%02d-%02d-%02d%02d", p->pw_dir, m->tm_year + 1900, m->tm_mon + 1, m->tm_mday, m->tm_hour, m->tm_min); mkdir(to, 0700); (void)!chown(to, p->pw_uid, p->pw_gid);
    for (unsigned k = 0; k < sizeof what / sizeof *what; k++) { snprintf(a, 400, "%s/.config/%s", p->pw_dir, what[k]); snprintf(b, 600, "%s/%s", to, what[k]); if (!rename(a, b)) any = 1; }
    if (!any) rmdir(to);
    return any;
}
static void look(void) {
    struct passwd p[16]; int n = people(p, 16), i = someone("Whose settings?", p, n, 1); if (i < 0) return;
    const char *q[] = { "Reset", "Leave them" }; if (choose("Reset the desktop's settings?", "Files, passwords and programs stay. How the desktop looks and behaves goes back to the way it was on the first day.", q, 2, 0)) return;
    if (!writing(1)) { tell(hold, 0); return; }
    int any = 0; for (int k = i < n ? i : 0; k < (i < n ? i + 1 : n); k++) any |= aside(&p[k]);
    unlink("/etc/thunder/display"); unlink("/etc/thunder/screen"); char *a[] = { "/usr/lib/thunder/install", "mode", "auto", 0 }; run(a, 0, 1); sync(); writing(0); tell("Done.", any ? "The old settings are kept in a folder called before-rescue, inside .config." : "There was nothing to reset.");
}
static void code(void) {
    struct passwd p[16]; int n = people(p, 16), i = someone("A new password for whom?", p, n, 0); if (i < 0) return;
    char t[200], c[12]; unsigned r[2]; snprintf(t, 200, "A new password for %s?", p[i].pw_name); const char *q[] = { "Make one", "Leave it" }; if (choose(t, "The old one stops working. Saved sign-ins of programs stay locked until you remember it.", q, 2, 0)) return;
    if (!writing(1)) { tell(hold, 0); return; }
    if (getrandom(r, sizeof r, 0) != sizeof r) return;
    snprintf(c, 12, "%04u%04u", r[0] % 10000, r[1] % 10000); int pp[2]; if (pipe(pp)) return;
    pid_t k = fork(); if (!k) { dup2(pp[0], 0); close(pp[0]); close(pp[1]); execl("/usr/sbin/chpasswd", "chpasswd", (char *)0); _exit(127); }
    close(pp[0]); dprintf(pp[1], "%s:%s\n", p[i].pw_name, c); close(pp[1]); int st = 1; waitpid(k, &st, 0); sync(); writing(0); if (st) { tell("That didn't work.", 0); return; }
    snprintf(t, 200, "The password for %s is now\n%.4s %.4s", p[i].pw_name, c, c + 4); tell(t, "Type it without the space. Change it in Settings, Users, once you're in.");
}
// A stick called THUNDEROS is where reports like to go, but any stick will do. Nobody has mounted one for us yet.
static int stick(void) {
    mkdir("/media", 0755); mkdir("/media/THUNDEROS", 0755);
    for (int any = 0; any < 2; any++) {
        DIR *d = opendir("/sys/class/block"); if (!d) return 0;
        for (struct dirent *e; (e = readdir(d));) {
            char p[300]; unsigned char s[512]; if (strncmp(e->d_name, "usb", 3)) continue; snprintf(p, 300, "/sys/class/block/%s/hidden", e->d_name); if (slurp(p, (char *)s, 4) > 0 && *s == '1') continue;
            snprintf(p, 300, "/dev/%s", e->d_name); int f = open(p, O_RDONLY | O_CLOEXEC); if (f < 0) continue; int n = (int)read(f, s, 512); close(f);
            if (n == 512 && (any || !memcmp(s + 71, "THUNDEROS  FAT32", 16)) && (!mount(p, "/media/THUNDEROS", "vfat", 0, "uid=1000,gid=1000") || (any && !mount(p, "/media/THUNDEROS", "exfat", 0, "uid=1000,gid=1000")))) { closedir(d); return 1; }
        }
        closedir(d);
    }
    rmdir("/media/THUNDEROS"); return 0;      // an empty folder looks too much like a stick
}
static void report(void) {
    if (!writing(1)) { tell(hold, 0); return; } busy("Looking at this PC", "About half a minute"); last[0] = 0; int on = stick(); char *a[] = { "/usr/lib/thunder/check", "quiet", 0 }; int r = run(a, keep, 1); sync(); int away = on && !access("/media/THUNDEROS/Reports", F_OK); umount("/media/THUNDEROS"); rmdir("/media/THUNDEROS"); writing(0);
    tell(r ? "The report didn't work." : "The report is saved.", r ? last : away ? "It's on the stick, in the folder Reports. No names or serial numbers in it." : "It's in /var/log/thunder. With a stick plugged in, it goes on there.");
}
static void console(void) {
    for (int i = 0; i < 32; i++) if (kb[i].fd > 0) { close(kb[i].fd); kb[i].fd = 0; }
    close(card); munmap(px, (size_t)pitch * 4 * (size_t)H); pid_t p = fork();
    if (!p) { setsid(); int f = open("/dev/tty0", O_RDWR); ioctl(f, TIOCSCTTY, 1); for (int i = 0; i < 3; i++) dup2(f, i); if (chdir("/root")) {} setenv("HOME", "/root", 1); setenv("TERM", "linux", 1); printf("\033[2J\033[HType exit to go back. The disk is only open for reading: mount -o remount,rw / changes that.\n"); fflush(stdout); execl("/bin/bash", "bash", "-i", (char *)0); _exit(1); }
    waitpid(p, 0, 0); if (!screen()) _exit(1);
}

int main(int c, char **v) {
    if (c > 4 && !strcmp(v[1], "ask")) { signal(SIGPIPE, SIG_IGN); if (!screen()) return 1; int r = choose(v[2], v[3], (const char **)v + 4, c - 4, c - 5); busy("One moment", 0); return r < 0 ? 1 : 10 + r; }      // init has a question. The last answer is the harmless one
    char b[96], nm[40]; if (slurp("/sys/kernel/thunder/root", b, 96) > 0 && sscanf(b, "%39s", nm) == 1) snprintf(dev, 64, "/dev/%s", nm);
    signal(SIGPIPE, SIG_IGN); if (!screen()) return 0;
    char k[40]; if (slurp("/sys/kernel/thunder/keep", k, 40) > 0) usb = !strcmp(k, "state=on") ? 1 : !strcmp(k, "state=broken") ? 2 : 0;
    static const char *what[] = { "Start ThunderOS", "Check the disk", "Go back to the version before", "Reset the desktop's settings", "Make a new password", "Save a report", "Terminal", "Restart", "Switch off" }; int at = 0;
    if (usb) what[2] = usb == 1 ? "Make the system new again" : "Start over on this stick";
    for (;;) {
        at = choose("What seems to be the trouble?", 0, what, 9, at < 0 ? 0 : at);
        switch (at) { case 0: busy("Starting ThunderOS", 0); return 0; case 1: disk(); break; case 2: if (usb ? anew() : before()) return 1; break; case 3: look(); break; case 4: code(); break; case 5: report(); break; case 6: console(); break; case 7: return 1; case 8: return 2; }
    }
}
