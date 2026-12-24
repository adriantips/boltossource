// The doorman. "veil 1" answers name lookups and forgets about the ones that only lead to trackers.
// "veil 2" does that too, and the kernel hands it every connection anybody makes: they all leave through I2P, by name, or not at all.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define DOOR 9040
static int level = 1, ep; static long now;
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static struct sockaddr_in at(unsigned ip, int port) { struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = ip }; return a; }

// ---- the ones we don't talk to: trackers.txt, one ending per line
static char **bad; static int nbad; static unsigned *badh; static int hcap;
static unsigned hash(const char *s) { unsigned h = 2166136261u; while (*s) h = (h ^ (unsigned char)*s++) * 16777619u; return h; }
static void load(const char *p) {
    FILE *f = fopen(p, "r"); char l[256]; if (!f) return;
    while (fgets(l, sizeof l, f)) { l[strcspn(l, "# \t\r\n")] = 0; if (!*l) continue; bad = realloc(bad, (nbad + 1) * sizeof *bad); bad[nbad++] = strdup(l); }
    fclose(f); free(badh); for (hcap = 64; hcap < nbad * 3; hcap *= 2); badh = calloc(hcap, sizeof *badh); for (int i = 0; i < nbad; i++) { unsigned h = hash(bad[i]) & (hcap - 1); while (badh[h]) h = (h + 1) & (hcap - 1); badh[h] = i + 1; }
}
static int tracker(const char *n) { if (!nbad) return 0; for (const char *p = n; p; p = strchr(p, '.')) { if (*p == '.') p++; for (unsigned h = hash(p) & (hcap - 1); badh[h]; h = (h + 1) & (hcap - 1)) if (!strcmp(bad[badh[h] - 1], p)) return 1; } return 0; }

// ---- stand-ins: every name gets an address in 198.18.0.0/15, which belongs to nobody
#define SPARE 16384
static struct { char name[254]; long used; } st[SPARE]; static int nst;
static unsigned stand(const char *n) {
    static int hx[SPARE * 2]; static int full; unsigned h = hash(n) & (SPARE * 2 - 1); int i, t;
    for (t = 0; t < 64 && (i = hx[(h + t) & (SPARE * 2 - 1)]); t++) if (!strcmp(st[i - 1].name, n)) { st[i - 1].used = now; return htonl(0xC6120000u + i); }
    if (nst < SPARE) i = ++nst; else { if (!full++) fprintf(stderr, "every stand-in is taken, reusing old ones\n"); i = 1; for (int k = 1; k < SPARE; k += 1 + rand() % 7) if (st[k].used < st[i - 1].used) i = k + 1; }
    snprintf(st[i - 1].name, 254, "%s", n); st[i - 1].used = now; hx[(h + (t < 64 ? t : 0)) & (SPARE * 2 - 1)] = i; return htonl(0xC6120000u + i);
}
static const char *whois(unsigned ip) { unsigned i = ntohl(ip) - 0xC6120000u; return i >= 1 && i <= (unsigned)nst ? st[i - 1].name : 0; }

// ---- names. What I2P's own router has to look up to find its first neighbours goes to the real name server, nothing else does
static char seeds[24][80]; static int nseeds;
static int seed(const char *n) { for (int i = 0; i < nseeds; i++) if (!strcmp(seeds[i], n)) return 1; return 0; }
static void loadseeds(const char *p) { FILE *f = fopen(p, "r"); char l[128]; if (!f) return; while (nseeds < 24 && fgets(l, sizeof l, f)) { l[strcspn(l, "#: \t\r\n")] = 0; if (*l) snprintf(seeds[nseeds++], 80, "%s", l); } fclose(f); }
static unsigned upstream(int k) { FILE *f = fopen("/run/resolv.conf", "r"); char l[128], a[64]; unsigned r[4]; int n = 0; while (f && n < 4 && fgets(l, sizeof l, f)) if (sscanf(l, "nameserver %63s", a) == 1 && inet_addr(a) != htonl(INADDR_LOOPBACK)) r[n++] = inet_addr(a); if (f) fclose(f); return n ? r[k % n] : inet_addr("9.9.9.9"); }
static int qname(const unsigned char *q, int n, char *o, int *type) {      // the question in there, in small letters. How long it is, or 0
    int i = 12, k = 0; if (n < 17 || q[4] || q[5] != 1 || q[2] & 0x80) return 0;
    while (i < n && q[i]) { int l = q[i++]; if (l > 63 || i + l >= n || k + l > 250) return 0; if (k) o[k++] = '.'; for (int j = 0; j < l; j++) { char c = q[i++]; if (c == '.' || c <= ' ') return 0; o[k++] = c >= 'A' && c <= 'Z' ? c + 32 : c; } }
    o[k] = 0; if (i + 5 > n) return 0; *type = q[i + 1] << 8 | q[i + 2]; return i + 5;
}
static int answer(unsigned char *q, int n, int cap) {      // turn the question into an answer, or 0 to ask somebody who knows
    char nm[256]; int ty, e = qname(q, n, nm, &ty); if (!e || cap < e + 16) return -1; int bl = tracker(nm), lo = !strcmp(nm, "localhost"); if (!bl && !lo && (level == 1 || seed(nm))) { if (level == 2 || !strstr(nm, ".i2p") || strcmp(nm + strlen(nm) - 4, ".i2p")) return 0; }
    unsigned ip = bl ? 0 : lo ? htonl(INADDR_LOOPBACK) : 0; int nx = level == 1 && !bl && !lo; if (level == 2 && !bl && !lo && ty == 1) ip = stand(nm);
    q[2] = 0x81 | (q[2] & 1); q[3] = nx ? 0x83 : 0x80; memset(q + 6, 0, 6); if (ty != 1 || nx) return e; q[7] = 1; unsigned char a[16] = { 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4 }; memcpy(a + 12, &ip, 4); memcpy(q + e, a, 16); return e + 16;
}

// ---- everything with a file descriptor is one of these
enum { DNSU, DNST, DOORL, ASK, TIN, CL, SV };
struct pipe2 { unsigned char *b; int n, cap; };
struct end { int kind, fd, ev; struct conn *c; };
struct conn { struct conn *next, *prev; struct end cl, sv; struct pipe2 up, dn; char host[256]; int port, step, eofc, eofs, dead; long at; };      // step: 0 connecting, 1 waiting to hear it's through, 2 just carrying
static struct conn conns = { .next = &conns, .prev = &conns }; static int nconn;
struct ask { struct end e; struct sockaddr_in who; unsigned char q[520]; int n, tries, tcp; long at; }; static struct ask *asks[256];
static int spare = -1;
static void want(struct end *e, int ev) { if (e->fd < 0 || e->ev == ev) return; struct epoll_event v = { .events = ev, .data.ptr = e }; epoll_ctl(ep, e->ev < 0 ? EPOLL_CTL_ADD : EPOLL_CTL_MOD, e->fd, &v); e->ev = ev; }
static void drop(struct conn *c) { if (c->dead) return; c->dead = 1; if (c->cl.fd >= 0) close(c->cl.fd); if (c->sv.fd >= 0) close(c->sv.fd); c->cl.fd = c->sv.fd = -1; nconn--; }
static void put(struct pipe2 *p, const void *b, int n) { if (p->n + n > p->cap) { p->cap = (p->n + n) * 2 + 1024; p->b = realloc(p->b, p->cap); } memcpy(p->b + p->n, b, n); p->n += n; }
static void eat(struct pipe2 *p, int n) { p->n -= n; memmove(p->b, p->b + n, p->n); }

static struct end udp = { .kind = DNSU }, tdns = { .kind = DNST }, door = { .kind = DOORL };
static void send_ask(struct ask *a) { struct sockaddr_in u = at(upstream(a->tries), 53); a->at = now; (void)!sendto(a->e.fd, a->q, a->n, 0, (void *)&u, sizeof u); }
static void on_udp(void) {
    for (;;) {
        unsigned char q[1500]; struct sockaddr_in who; socklen_t l = sizeof who; int n = recvfrom(udp.fd, q, 1200, 0, (void *)&who, &l); if (n < 0) return; int r = answer(q, n, sizeof q); if (r < 0) continue;
        if (r) { (void)!sendto(udp.fd, q, r, 0, (void *)&who, l); continue; } if (n > 512) continue;
        int k = 0; while (k < 256 && asks[k]) k++; if (k == 256) continue; struct ask *a = calloc(1, sizeof *a); a->e.kind = ASK; a->e.ev = -1; a->e.fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); if (a->e.fd < 0) { free(a); continue; } a->who = who; memcpy(a->q, q, n); a->n = n; asks[k] = a; want(&a->e, EPOLLIN); send_ask(a);
    }
}
static void ask_done(struct ask *a) { for (int i = 0; i < 256; i++) if (asks[i] == a) asks[i] = 0; close(a->e.fd); free(a); }
static void on_ask(struct ask *a) { unsigned char b[1500]; struct sockaddr_in f; socklen_t l = sizeof f; int n = recvfrom(a->e.fd, b, sizeof b, 0, (void *)&f, &l); if (n < 12 || memcmp(b, a->q, 2) || f.sin_port != htons(53)) return; (void)!sendto(udp.fd, b, n, 0, (void *)&a->who, sizeof a->who); ask_done(a); }

static struct conn *conn(int fd, int kind) { struct conn *c = calloc(1, sizeof *c); c->cl = (struct end){ kind, fd, -1, c }; c->sv = (struct end){ SV, -1, -1, c }; c->at = now; c->next = conns.next; c->prev = &conns; conns.next->prev = c; conns.next = c; nconn++; return c; }
static int dial(struct conn *c, unsigned ip, int port) { int f = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); if (f < 0) return -1; struct sockaddr_in a = at(ip, port); if (connect(f, (void *)&a, sizeof a) && errno != EINPROGRESS) { close(f); return -1; } int on = 1; setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on); c->sv.fd = f; return 0; }
static int is_i2p(const char *h) { int l = strlen(h); return l > 4 && !strcmp(h + l - 4, ".i2p"); }
static void accept_all(struct end *l) {
    for (;;) {
        int f = accept4(l->fd, 0, 0, SOCK_NONBLOCK | SOCK_CLOEXEC); if (f < 0) { if (errno == EMFILE && spare >= 0) { close(spare); f = accept(l->fd, 0, 0); if (f >= 0) close(f); spare = open("/dev/null", O_RDONLY | O_CLOEXEC); continue; } return; }
        if (l->kind == DNST) { struct conn *c = conn(f, TIN); want(&c->cl, EPOLLIN); continue; }
        struct sockaddr_in o; socklen_t n = sizeof o; if (getsockopt(f, IPPROTO_IP, 80, &o, &n)) { close(f); continue; } int on = 1; setsockopt(f, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
        struct conn *c = conn(f, CL); const char *h = whois(o.sin_addr.s_addr); c->port = ntohs(o.sin_port); snprintf(c->host, 256, "%s", h ? h : inet_ntoa(o.sin_addr)); if (!h && (ntohl(o.sin_addr.s_addr) & 0xFFFE0000u) == 0xC6120000u) { drop(c); continue; }
        // Sites inside I2P speak whatever they like, over SOCKS. Port 80 is a plain request with the whole address in it, the rest is CONNECT
        int sk = is_i2p(c->host) && c->port != 80; if (dial(c, htonl(INADDR_LOOPBACK), sk ? 4447 : 4444)) { drop(c); continue; }
        if (sk) { unsigned char q[300] = { 5, 1, 0, 5, 1, 0, 3 }; int l2 = strlen(c->host); q[7] = l2; memcpy(q + 8, c->host, l2); q[8 + l2] = c->port >> 8; q[9 + l2] = c->port; put(&c->up, q, 10 + l2); c->step = 11; }
        else if (c->port != 80) { char q[700]; put(&c->up, q, snprintf(q, sizeof q, "CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n", c->host, c->port, c->host, c->port)); c->step = 1; } else c->step = 20;
        want(&c->cl, c->step == 20 ? EPOLLIN : 0); want(&c->sv, EPOLLIN | EPOLLOUT);
    }
}

// Port 80: read their request's head, put the full address in its first line and ask for the connection to close after it
static int rewrite(struct conn *c, struct pipe2 *in) {
    unsigned char *e = memmem(in->b, in->n, "\r\n\r\n", 4); if (!e) return in->n > 65536 ? -1 : 0; int hl = e - in->b + 4; char *h = (char *)in->b; char *sp = memchr(h, ' ', hl), *nl = memmem(h, hl, "\r\n", 2); if (!sp || sp > nl || sp - h > 20) return -1;
    struct pipe2 o = { 0 }; put(&o, h, sp - h + 1); if (sp[1] == '/') { put(&o, "http://", 7); char *hh = 0; for (char *l = nl + 2; l < (char *)e; ) { char *x = memmem(l, h + hl - l, "\r\n", 2); if (!strncasecmp(l, "host:", 5)) { hh = l + 5; while (*hh == ' ') hh++; if (strspn(c->host, "0123456789.") == strlen(c->host)) put(&o, hh, x - hh); else hh = 0; break; } l = x + 2; } if (!hh) put(&o, c->host, strlen(c->host)); }
    put(&o, sp + 1, nl - sp + 1);
    for (char *l = nl + 2; l < (char *)e + 2; ) { char *x = memmem(l, h + hl - l, "\r\n", 2); int n = x + 2 - l; if (strncasecmp(l, "connection:", 11) && strncasecmp(l, "proxy-", 6)) put(&o, l, n); else if (!strncasecmp(l, "connection:", 11) && memmem(l, n, "pgrade", 6)) { free(o.b); return -1; } l = x + 2; }
    put(&o, "Connection: close\r\n\r\n", 21); eat(in, hl); put(&c->up, o.b, o.n); free(o.b); if (in->n) { put(&c->up, in->b, in->n); in->n = 0; } return 1;
}
static int pull(int fd, struct pipe2 *p) { unsigned char b[32768]; int n = read(fd, b, sizeof b); if (n > 0) { put(p, b, n); return n; } return n == 0 ? 0 : errno == EAGAIN || errno == EINTR ? -1 : -2; }
static int push(int fd, struct pipe2 *p) { while (p->n) { int n = send(fd, p->b, p->n, MSG_NOSIGNAL); if (n <= 0) return errno == EAGAIN || errno == EINTR ? 0 : -1; eat(p, n); } return 0; }
static void carry(struct conn *c, struct end *e, int ev) {
    c->at = now;
    if (e == &c->cl && ev & (EPOLLIN | EPOLLHUP | EPOLLERR) && !c->eofc) {
        if (c->step == 20) { struct pipe2 *in = &c->dn; int r = pull(e->fd, in); if (r == 0 || r == -2) { drop(c); return; } r = rewrite(c, in); if (r < 0) { drop(c); return; } if (r) c->step = 2; }
        else if (c->step == 2) { int r = pull(e->fd, &c->up); if (r == -2) { drop(c); return; } if (r == 0) c->eofc = 1; } else if (ev & (EPOLLHUP | EPOLLERR)) { drop(c); return; }
    }
    if (e == &c->sv && ev & (EPOLLIN | EPOLLHUP | EPOLLERR) && !c->eofs) {
        int r = pull(e->fd, &c->dn); if (r == -2 || (r == 0 && c->step != 2)) { drop(c); return; } if (r == 0) c->eofs = 1;
        if (c->step == 1) { unsigned char *x = memmem(c->dn.b, c->dn.n, "\r\n\r\n", 4); if (x) { if (c->dn.n < 12 || memcmp(c->dn.b + 9, "200", 3)) { fprintf(stderr, "refused: %.*s\n", (int)MIN(40, c->dn.n - 4), c->dn.b); drop(c); return; } eat(&c->dn, x + 4 - c->dn.b); c->step = 2; } else if (c->dn.n > 16384) { drop(c); return; } }
        if (c->step == 11 && c->dn.n >= 2) { if (c->dn.b[0] != 5 || c->dn.b[1]) { drop(c); return; } eat(&c->dn, 2); c->step = 12; }
        if (c->step == 12 && c->dn.n >= 5) { int l = 4 + (c->dn.b[3] == 1 ? 4 : c->dn.b[3] == 4 ? 16 : 1 + c->dn.b[4]) + 2; if (c->dn.b[1]) { drop(c); return; } if (c->dn.n >= l) { eat(&c->dn, l); c->step = 2; } }
    }
    if (c->step != 20 && c->up.n && push(c->sv.fd, &c->up)) { if (errno != ENOTCONN) { drop(c); return; } }
    if (c->step == 2 && push(c->cl.fd, &c->dn)) { drop(c); return; }
    if (c->eofc == 1 && !c->up.n) { shutdown(c->sv.fd, SHUT_WR); c->eofc = 2; } if (c->eofs == 1 && !c->dn.n) { shutdown(c->cl.fd, SHUT_WR); c->eofs = 2; } if (c->eofc == 2 && c->eofs == 2) { drop(c); return; }
    want(&c->cl, (c->step == 20 || (c->step == 2 && !c->eofc && c->up.n < 262144) ? EPOLLIN : 0) | (c->step == 2 && c->dn.n ? EPOLLOUT : 0)); want(&c->sv, (!c->eofs && c->dn.n < 262144 ? EPOLLIN : 0) | (c->up.n && c->step != 20 ? EPOLLOUT : 0));
}
static void on_tdns(struct conn *c) {      // the same over TCP, for the ones that insist. Level 1 passes it on, one question at a time
    int r = pull(c->cl.fd, &c->up); if (r == 0 || r == -2) { drop(c); return; } c->at = now;
    while (c->up.n >= 2) {
        int l = c->up.b[0] << 8 | c->up.b[1]; if (c->up.n < l + 2) return; unsigned char q[4096]; if (l < 17 || l > 1200) { drop(c); return; } memcpy(q + 2, c->up.b + 2, l); eat(&c->up, l + 2); int n = answer(q + 2, l, sizeof q - 2); if (n < 0) { drop(c); return; }
        if (!n) { int f = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0); struct timeval t = { 2, 0 }; setsockopt(f, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t); setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t); struct sockaddr_in u = at(upstream(0), 53); q[0] = l >> 8; q[1] = l; static unsigned char a[65540]; int g = 0;
            if (!connect(f, (void *)&u, sizeof u) && write(f, q, l + 2) == l + 2) while (g < 2 || g < (a[0] << 8 | a[1]) + 2) { int k = read(f, a + g, sizeof a - g); if (k <= 0) { g = 0; break; } g += k; } close(f); if (!g || send(c->cl.fd, a, g, MSG_NOSIGNAL) != g) { drop(c); return; } continue; }
        q[0] = n >> 8; q[1] = n; if (send(c->cl.fd, q, n + 2, MSG_NOSIGNAL) != n + 2) { drop(c); return; }
    }
}
static int listener(int type, int port, unsigned ip) { int f = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), on = 1; struct sockaddr_in a = at(ip, port); setsockopt(f, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on); if (bind(f, (void *)&a, sizeof a) || (type == SOCK_STREAM && listen(f, 512))) { fprintf(stderr, "port %d: %s\n", port, strerror(errno)); exit(1); } return f; }
int main(int argc, char **argv) {
    FILE *o = fopen("/etc/thunder/opsec", "r"); if (o) { (void)!fscanf(o, "%d", &level); fclose(o); } if (argc > 1) level = atoi(argv[1]); if (level < 1 || level > 2) return 0; signal(SIGPIPE, SIG_IGN); struct rlimit rl = { 8192, 8192 }; setrlimit(RLIMIT_NOFILE, &rl); ep = epoll_create1(EPOLL_CLOEXEC); now = ms();
    load("/usr/share/thunder/trackers.txt"); load("/etc/thunder/trackers.txt"); loadseeds("/usr/share/thunder/reseed.txt"); udp.ev = tdns.ev = door.ev = -1; unsigned lo = htonl(INADDR_LOOPBACK); udp.fd = listener(SOCK_DGRAM, 53, lo); tdns.fd = listener(SOCK_STREAM, 53, lo); if (level == 2) door.fd = listener(SOCK_STREAM, DOOR, lo); else door.fd = -1;
    struct passwd *p = getpwnam(level == 2 ? "i2pd" : "nobody"); if (!p || setgroups(0, 0) || setgid(p->pw_gid) || setuid(p->pw_uid)) { fprintf(stderr, "can't step down\n"); return 1; }
    spare = open("/dev/null", O_RDONLY | O_CLOEXEC); want(&udp, EPOLLIN); want(&tdns, EPOLLIN); want(&door, EPOLLIN); fprintf(stderr, "level %d, %d trackers\n", level, nbad); long tidy = 0;
    for (;;) {
        struct epoll_event ev[64]; int n = epoll_wait(ep, ev, 64, 500); now = ms();
        for (int i = 0; i < n; i++) { struct end *e = ev[i].data.ptr; switch (e->kind) { case DNSU: on_udp(); break; case DNST: case DOORL: accept_all(e); break; case ASK: on_ask((struct ask *)e); break; case TIN: if (!e->c->dead) on_tdns(e->c); break; default: if (!e->c->dead) carry(e->c, e, ev[i].events); } }
        for (struct conn *c = conns.next, *x; c != &conns; c = x) { x = c->next; if (c->dead) { c->prev->next = x; x->prev = c->prev; free(c->up.b); free(c->dn.b); free(c); } }
        if (now - tidy > 500) { tidy = now; for (int i = 0; i < 256; i++) if (asks[i] && now - asks[i]->at > 1500) { if (++asks[i]->tries > 4) ask_done(asks[i]); else send_ask(asks[i]); } for (struct conn *c = conns.next; c != &conns; c = c->next) if (now - c->at > (c->step == 2 ? 3600000 : 180000)) drop(c); }
    }
}
