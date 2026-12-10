#pragma once
// 9P2000 over TCP (net/9p.c)
#include <stdint.h>
#include "ns.h"

ns_tree    *p9_mount(const char *src, const char *aname);   // tcp!host[!port] or /srv/name
int         p9_post(const char *addr, const char *name);    // dial and post in /srv
int         p9_serve(uint16_t port, const char *root, int readonly);
const char *p9_error(void);
