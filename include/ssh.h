#pragma once
#include <stdint.h>

#define SSH_PORT          22
#define SSH_HOSTKEY_PATH  "/etc/ssh/host_ecdsa_key"

int  ssh_hostkey_load(void);

void ssh_hostkey_fingerprint(char *out, uint32_t cap);

int  ssh_server_run(uint16_t port);

#define SSH_KNOWN_HOSTS_PATH "/etc/ssh/known_hosts"
int  ssh_client_connect(const char *host, uint16_t port, const char *user,
                        const char *password, const char *command,
                        int *status_out);

int  ssh_known_hosts_list(int idx, char *host, uint32_t hcap, char *fp, uint32_t fcap);
int  ssh_known_hosts_forget(const char *host);
