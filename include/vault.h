#pragma once
#include <stdint.h>

/* BoltVault: an encrypted folder (~/vault by default).
 *
 *   unlocked  ordinary files in the folder
 *   locked    the folder is empty; everything is in ~/.vault.bv, AES-256-GCM
 *
 * The key is PBKDF2 over the vault password and a salt in /etc/vault.conf, and is wiped on
 * lock. Lock, logout and shutdown all seal it. An unlocked vault is plain files, though,
 * and copies that leak out (shell history, the kernel log) aren't its job. */

#define VAULT_DIR_DEFAULT  "vault"        /* relative to the owner's home */
#define VAULT_ARCHIVE      ".vault.bv"
#define VAULT_CONF         "/etc/vault.conf"
#define VAULT_SALT_LEN     16
#define VAULT_KEY_LEN      32
#define VAULT_KDF_ROUNDS   16384          /* a vault is unlocked far less often
                                           * than a login happens, so it can
                                           * afford four times the work */
#define VAULT_MAX_BYTES    (8u << 20)     /* plaintext the archive may hold */

typedef struct {
    int      exists;                      /* a vault is configured for this user */
    int      unlocked;
    int      files;                       /* entries inside, when unlocked      */
    uint64_t bytes;                       /* plaintext bytes, when unlocked     */
    uint64_t archive_bytes;               /* sealed size, when locked           */
    char     dir[64];                     /* absolute path of the directory     */
} vault_status;

/* All of these act for the current user. 0 on success. */
int  vault_create(const char *password);  /* make a vault, left unlocked  */
int  vault_unlock(const char *password);  /* open the archive into the directory */
int  vault_lock(void);                    /* seal it; needs the key from unlock  */
int  vault_destroy(const char *password);  /* unlock, then forget it is a vault  */
void vault_get_status(vault_status *out);
const char *vault_error(void);            /* why the last call failed */

/* Seal every unlocked vault because the session is going away: the screen
 * locked, the user logged out, or the machine is shutting down. Silent, and
 * safe to call when there is nothing to do. */
void vault_lock_all(void);
