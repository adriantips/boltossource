#pragma once
#include <stdint.h>

#define VAULT_DIR_DEFAULT  "vault"
#define VAULT_ARCHIVE      ".vault.bv"
#define VAULT_CONF         "/etc/vault.conf"
#define VAULT_SALT_LEN     16
#define VAULT_KEY_LEN      32
#define VAULT_KDF_ROUNDS   16384
#define VAULT_MAX_BYTES    (8u << 20)

typedef struct {
    int      exists;
    int      unlocked;
    int      files;
    uint64_t bytes;
    uint64_t archive_bytes;
    char     dir[64];
} vault_status;

int  vault_create(const char *password);
int  vault_unlock(const char *password);
int  vault_lock(void);
int  vault_destroy(const char *password);
void vault_get_status(vault_status *out);
const char *vault_error(void);

void vault_lock_all(void);
