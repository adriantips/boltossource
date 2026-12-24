// /dev/net/tun: an interface with a program at the other end of the wire. VPN programs want one of these.
#include "net.h"
struct tp { struct tp *next; u32 len; u8 d[]; };
struct tun { struct nif *n; struct tp *h, *t; int nq, fl; struct waitq q; };
enum { TUN = 1, NOPI = 0x1000, KNOWN = TUN | NOPI };
static int t_out(struct nif *n, u8 *p, u32 len, u32 via) {
    (void)via; struct tun *t = n->priv; if (t->nq > 1000) return -ENOBUFS; struct tp *k = kmalloc(sizeof *k + len); k->next = 0; k->len = len; memcpy(k->d, p, len);
    if (t->t) t->t->next = k; else t->h = k; t->t = k; t->nq++; n->txb += len; n->txp++; wq_wake(&t->q, POLLIN); return 0;
}
static long t_rd(struct file *f, struct uio *u, u64 *pos) {
    (void)pos; struct tun *t = f->priv; if (!t) return -EBADF; while (!t->h) { if (f->flags & O_NONBLOCK) return -EAGAIN; int r = sleep_on(&t->q, FOREVER); if (r) return r; }
    struct tp *k = t->h; if (!(t->h = k->next)) t->t = 0; t->nq--; long d = 0; static const u8 pi[4] = { 0, 0, 8, 0 }; if (!(t->fl & NOPI)) d = uio_put(u, pi, MIN(u->left, 4ull)); if (d >= 0) { long r = uio_put(u, k->d, MIN(u->left, (u64)k->len)); d = r < 0 ? r : d + r; } kfree(k); return d;
}
static long t_wr(struct file *f, struct uio *u, u64 *pos) {
    (void)pos; struct tun *t = f->priv; if (!t) return -EBADF; u64 n = u->left, sk = t->fl & NOPI ? 0 : 4; if (n < sk + 20 || n > 65535 + sk) return -EINVAL; u8 *b = kmalloc(n);
    if (uio_get(u, b, n) != (long)n) { kfree(b); return -EFAULT; } if (t->n->up && b[sk] >> 4 == 4) tun_in(t->n, b + sk, (u32)(n - sk)); kfree(b); return (long)n;
}
static u32 t_poll(struct file *f, struct waitq **q) { struct tun *t = f->priv; if (!t) return POLLERR; q[0] = &t->q; return (t->h ? POLLIN : 0) | POLLOUT; }
static void t_close(struct file *f) { struct tun *t = f->priv; if (!t) return; nif_del(t->n); while (t->h) { struct tp *k = t->h; t->h = k->next; kfree(k); } kfree(t); }
static long t_ioctl(struct file *f, u32 c, u64 a) {
    struct tun *t = f->priv; u8 q[40] = { 0 };
    if (c == 0x800454CF) return PUT(a, (int){ KNOWN });
    if (c == 0x400454CA) {
        if (t) return -EINVAL; if (cur->p->net ? 1 : cur->p->euid || cur->p->un) return -EPERM; if (copy_in(q, a, 40)) return -EFAULT; u16 fl; memcpy(&fl, q + 16, 2); if (!(fl & TUN) || fl & 2) return -EINVAL; q[15] = 0; char nm[16];
        strlcpy(nm, q[0] ? (char *)q : "tun%d", 16); char *pc = strchr(nm, '%'); if (pc) { char base[16]; *pc = 0; strlcpy(base, nm, 14); for (int i = 0; i < 99; i++) { snprintf(nm, 16, "%s%d", base, i); if (!nif_find(nm)) break; } }
        for (char *k = nm; *k; k++) if (*k == '/' || *k <= ' ') return -EINVAL; if (nif_find(nm)) return -EBUSY; struct nif *n = nif_new(nm, 1500); if (!n) return -ENOSPC;
        t = kzalloc(sizeof *t); t->n = n; t->fl = fl & KNOWN; n->tun = 1; n->priv = t; n->out = t_out; f->priv = t; net_note(16, n, 0); memset(q, 0, 16); strlcpy((char *)q, nm, 16); return copy_out(a, q, 40);
    }
    if (!t) return -77; if (c == 0x800454D2) { u16 fl = (u16)t->fl; strlcpy((char *)q, t->n->name, 16); memcpy(q + 16, &fl, 2); return copy_out(a, q, 40); }
    if (c == 0x400454D0) return a ? -EINVAL : 0; if (c >= 0x400454CB && c <= 0x400454CE) return 0; return -ENOTTY;
}
static const struct fops tun_f = { .read = t_rd, .write = t_wr, .poll = t_poll, .ioctl = t_ioctl, .close = t_close };
void tun_init(void) { dev_add("/dev/net/tun", S_IFCHR | 0666, MKDEV(10, 200), &tun_f, 0); }
