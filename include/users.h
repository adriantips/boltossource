#pragma once
#include <stdint.h>

#define USER_MAX      16
#define USER_NAME_MAX 24
#define USER_SALT_LEN 16
#define USER_HASH_LEN 32
#define USER_HOME_MAX 40

#define USER_KDF_ROUNDS 4096

#define GID_ADMIN 0
#define GID_USER  100

typedef struct {
    char     name[USER_NAME_MAX];
    uint8_t  salt[USER_SALT_LEN];
    uint8_t  hash[USER_HASH_LEN];
    int      uid;
    int      gid;
    char     home[USER_HOME_MAX];
} user_t;

void        users_init(void);
int         users_auth(const char *name, const char *pw);
int         users_add(const char *name, const char *pw, int uid);
int         users_add_full(const char *name, const char *pw, int uid, int gid);
int         users_del(const char *name);
int         users_set_password(const char *name, const char *pw);
int         users_count(void);
const user_t *users_get(int i);
const user_t *users_find(const char *name);
const user_t *users_find_uid(int uid);
int         users_next_uid(void);

void        users_login(int uid);
void        users_logout(void);
const char *users_current(void);
int         users_current_uid(void);
int         users_current_gid(void);
int         users_is_root(void);
int         users_is_admin(void);
const char *users_home(void);

int         users_sudo_begin(void);
void        users_sudo_end(void);
int         users_sudo_active(void);
void        users_sudo_authenticated(void);
int         users_sudo_fresh(void);

void        users_note_failure(void);
void        users_note_success(void);
int         users_fail_count(void);
uint64_t    users_lockout_ms(void);
