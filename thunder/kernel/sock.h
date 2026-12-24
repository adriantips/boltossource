#pragma once
#include "k.h"
struct msg { struct uio u; void *name; int nlen, ncap; struct file *fds[64]; int nfds; int flags, oflags; int pid; u32 uid, gid; int hascred, wantcred; };
struct sockops {
    long (*bind)(struct file *f, u8 *a, int n);
    long (*connect)(struct file *f, u8 *a, int n);
    long (*listen)(struct file *f, int backlog);
    long (*accept)(struct file *f, struct file **out);
    long (*send)(struct file *f, struct msg *m);
    long (*recv)(struct file *f, struct msg *m);
    long (*shutdown)(struct file *f, int how);
    int  (*name)(struct file *f, u8 *a, int peer);
    long (*setopt)(struct file *f, int lvl, int opt, const u8 *v, int n);
    long (*getopt)(struct file *f, int lvl, int opt, u8 *v, int *n);
};
struct sock { const struct sockops *op; int dom, type, proto, passcred; };
extern const struct fops sock_fops;
long inet_create(int dom, int type, int proto, struct file **out);
long netlink_create(int type, int proto, struct file **out);
struct file *anon_file(const char *name, const struct fops *op, void *priv, u32 fl);
struct file *sock_file(struct sock *s);
