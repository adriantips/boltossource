#pragma once
#include <stdint.h>
#include "blk.h"
#include "users.h"

#define INSTALL_STEP_LEN  64
#define INSTALL_ERR_LEN   96

typedef struct {
    char disk[16];
    char username[USER_NAME_MAX];
    char password[40];
    uint32_t esp_mb;

    int  percent;
    char step[INSTALL_STEP_LEN];
    int  done;
    int  failed;
    char error[INSTALL_ERR_LEN];
} install_req;

int        install_target_count(void);
blkdev_t  *install_target_get(int i);

uint64_t   install_kernel_available(void);

int        install_run(install_req *req);

int        install_describe(const char *disk, char *out, int cap);
