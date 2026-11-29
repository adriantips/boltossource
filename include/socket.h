#pragma once
#include <stdint.h>
#include "netaddr.h"

#define AF_INET      2
#define AF_INET6    10
#define SOCK_STREAM  1

struct file;

struct file *sock_create(int domain, int type);

int  sock_connect(struct file *f, uint32_t ip, uint16_t port, uint32_t timeout_ms);
int  sock_connect_addr(struct file *f, const netaddr *dst, uint16_t port,
                       uint32_t timeout_ms);

int  sock_listen(struct file *f, uint16_t port);
struct file *sock_accept(struct file *f, uint32_t *peer_ip, uint16_t *peer_port,
                         uint32_t timeout_ms);
struct file *sock_accept_addr(struct file *f, netaddr *peer, uint16_t *peer_port,
                              uint32_t timeout_ms);

int  sock_is_socket(const struct file *f);
