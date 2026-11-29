#pragma once
#include <stdint.h>
#include "ui.h"

#define PKG_ABI 1

typedef struct {
    uint32_t     abi;
    const app_t *app;
    int  (*background)(void);
    void (*unload)(void);
    int  (*dev)(const char *cmd, char *out, int cap);
} pkg_info_t;

typedef const pkg_info_t *(*pkg_entry_t)(void);

#define BPK_MAGIC "BPK1"
typedef struct {
    char     magic[4];
    uint32_t head_size;
    uint32_t abi;
    uint32_t flags;
    uint32_t image_size;
    uint32_t mem_size;
    uint32_t entry;
    uint32_t n_rel;
    uint32_t n_imp;
    uint32_t imp_bytes;
    char     id[32], name[48], version[16];
    uint8_t  pad[256 - 136];
} bpk_head_t;

typedef struct {
    char     id[32], name[48], version[16];
    char     summary[160], about[600], needs[120];
    char     url[256];
    uint8_t  sha256[32];
    uint32_t size;
} pkg_offer_t;

enum { PK_NONE, PK_FETCHING, PK_INSTALLING, PK_FAILED };
typedef struct {
    int      state;
    char     id[32];
    uint64_t got, total;
    char     msg[128];
} pkg_job_t;

void pkg_init(void);
int  pkg_poll(void);
void pkg_refresh(void);
int  pkg_catalog(const pkg_offer_t **out);
const char *pkg_catalog_error(void);
int  pkg_install(const pkg_offer_t *o);
const pkg_job_t *pkg_job(void);
int  pkg_remove(const char *id);
int  pkg_installed(const char *id, const app_t **app, char *version, int vcap);
const char *pkg_load_error(const char *id);
int  pkg_debug(char *out, int cap);
int  pkg_dev(const char *id, const char *cmd, char *out, int cap);

int  pkg_install_file(const uint8_t *file, uint32_t len, char *msg, int cap);

typedef struct { const char *name; const void *addr; } kexport_t;
extern const kexport_t mini_exports[];
extern const int mini_nexports;

void *bigmem_claim(int high, const char *who, void (*release)(void));
void  bigmem_free(int high);
const char *bigmem_owner(int high);
int   bigmem_take_for_video(void);
void  bigmem_video_done(void);
int   bigmem_evict(int high);
void  bigmem_keep(void);
